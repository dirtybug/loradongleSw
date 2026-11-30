#!/usr/bin/env python3
"""Report source files with no detected reference from the LoRa build entry points."""

import argparse
import ast
from functools import lru_cache
import json
import os
from pathlib import Path
import re
import xml.etree.ElementTree as ET

NATIVE = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".s", ".inc"}
SOURCES = NATIVE | {".sct", ".ld", ".py", ".ps1", ".txt"}
CANDIDATES = SOURCES - {".txt"}
PRUNED = {".git", ".build", ".python", "__pycache__", ".venv", "node_modules"}
INCLUDE = re.compile(r'^\s*#\s*include\s*(?:"([^"]+)"|<([^>]+)>|(\w+))', re.M)
STRING_DEFINE = re.compile(r'^\s*#\s*define\s+(\w+)\s+"([^"]+)"', re.M)
PS_QUOTE = re.compile(r'"([^"\r\n]*)"|\x27([^\x27\r\n]*)\x27')
PS_VARIABLE = re.compile(r'\$\{([^}]+)\}|\$([\w:]+)')
PS_JOIN = re.compile(r"""(?m)^\s*(?:\[\w+\]\s*)?\$(\w+)\s*=\s*\(?Join-Path\s+(\$[\w:]+)\s+'([^']+)'""")


def read(path):
    return path.read_text(encoding="utf-8-sig", errors="replace")


@lru_cache(maxsize=16384)
def resolve(base, value):
    return (base / value.strip().replace("\\", "/")).resolve()


def walk(root, excluded=()):
    excluded = set(excluded)
    for current, directories, filenames in os.walk(root):
        base = Path(current)
        directories[:] = [
            name for name in directories
            if name not in PRUNED and base / name not in excluded
            and not (base / name).is_symlink()
        ]
        for name in filenames:
            yield base / name


@lru_cache(maxsize=16384)
def is_file(path):
    return path.is_file()


def unique(items):
    return tuple(dict.fromkeys(items))


def expand(value, variables):
    return PS_VARIABLE.sub(
        lambda match: str(variables.get((match[1] or match[2]).lower(), match[0])),
        value,
    )


class Scan:
    def __init__(self, pack_root):
        self.pack_root = pack_root
        self.used = set()
        self.visited = set()
        self.outputs = set()
        self.missing = set()
        self.entries = set()

    def mark_native(self, path, includes, defines):
        """Follow includes in this target's search order and compile configuration."""
        stack = [path]
        macro_key = tuple(sorted(defines.items()))
        while stack:
            current = stack.pop()
            key = current, includes, macro_key
            if key in self.visited:
                continue
            self.visited.add(key)
            self.used.add(current)
            if current.suffix.lower() not in NATIVE:
                continue
            content = read(current)
            macros = dict(STRING_DEFINE.findall(content))
            macros.update(defines)
            for local, system, macro in INCLUDE.findall(content):
                name = local or system or macros.get(macro)
                if name:
                    directories = includes if system else (current.parent, *includes)
                    for directory in directories:
                        dependency = resolve(directory, name)
                        if is_file(dependency):
                            stack.append(dependency)
                            break

    def keil(self, project):
        self.entries.add(project)
        base = project.parent
        document = ET.parse(project)

        def project_path(value):
            path = resolve(base, value)
            normalized = value.strip().replace("\\", "/")
            pack_relative = re.search(r"(?:^|/)AppData/Local/Arm/Packs/(.+)$", normalized, re.I)
            if pack_relative and not path.exists():
                return resolve(self.pack_root, pack_relative[1])
            return path

        for target in document.findall("./Targets/Target"):
            output = target.findtext("./TargetOption/TargetCommonOption/OutputDirectory", "").strip()
            if output:
                directory = resolve(base, output)
                if directory != base and directory.is_relative_to(base):
                    self.outputs.add(directory)
            includes = unique(
                project_path(part)
                for node in target.iter("IncludePath")
                for part in (node.text or "").split(";")
                if part.strip()
            )
            rte = base / "RTE" / ("_" + target.findtext("TargetName", ""))
            includes = unique((*includes, rte))
            defines = dict(
                (name, value)
                for node in target.iter("Define")
                for name, value in re.findall(r'(\w+)\s*=\s*\\?"([^"\\]+)\\?"', node.text or "")
            )
            for tag in ("FilePath", "ScatterFile", "LinkerInputFile"):
                for node in target.iter(tag):
                    if not (node.text or "").strip():
                        continue
                    path = project_path(node.text)
                    if path.is_file():
                        self.mark_native(path, includes, defines)
                    else:
                        self.missing.add((project, path))

    def script(self, path, firmware):
        if path in self.used:
            return
        self.entries.add(path)
        self.used.add(path)
        content = read(path)
        variables = {
            "psscriptroot": path.parent,
            "firmware": firmware,
            "env:localappdata": os.environ.get("LOCALAPPDATA", ""),
        }
        for name, base, relative in PS_JOIN.findall(content):
            base_path = expand(base, variables)
            if base_path and "$" not in base_path:
                variables.setdefault(name.lower(), resolve(Path(base_path), relative))
        include_args = re.findall(r'-I\s+("[^"]+"|\$[\w:]+)', content)
        includes = unique(
            resolve(path.parent, value)
            for argument in include_args
            if "$" not in (value := expand(argument.strip('"'), variables))
        )
        for double, single in PS_QUOTE.findall(content):
            literal = (double or single).removeprefix("--scatter=")
            value = expand(literal, variables)
            if "$" in value or Path(value).suffix.lower() not in SOURCES:
                continue
            dependency = resolve(path.parent, value)
            if is_file(dependency):
                if dependency.suffix.lower() == ".ps1":
                    self.script(dependency, firmware)
                else:
                    self.mark_native(dependency, includes, {})
            elif double and literal.startswith(("$PSScriptRoot", "$Firmware")):
                self.missing.add((path, dependency))

    def gcc_ci(self, path):
        """Find the extra source and linker paths in the repository's CI build."""
        self.entries.add(path)
        self.used.add(path)
        tree = ast.parse(read(path), filename=str(path))
        variables = {"ROOT": path.parent.parent}

        def path_value(node):
            if isinstance(node, ast.Name):
                return variables.get(node.id)
            if (isinstance(node, ast.BinOp) and isinstance(node.op, ast.Div)
                    and isinstance(node.right, ast.Constant) and isinstance(node.right.value, str)):
                base = path_value(node.left)
                if base is not None:
                    return resolve(base, node.right.value)
            return None

        for assignment in tree.body:
            if isinstance(assignment, ast.Assign) and len(assignment.targets) == 1:
                target = assignment.targets[0]
                value = path_value(assignment.value)
                if isinstance(target, ast.Name) and value is not None:
                    variables[target.id] = value
        for node in ast.walk(tree):
            dependency = path_value(node)
            if dependency is not None and dependency.suffix.lower() in CANDIDATES:
                if is_file(dependency):
                    self.mark_native(dependency, (), {})
                else:
                    self.missing.add((path, dependency))

    def tasks(self, path):
        self.entries.add(path)
        root = path.parent.parent
        config = json.loads(read(path))
        for task in config.get("tasks", []):
            for argument in task.get("args", []):
                if not isinstance(argument, str) or not argument.lower().endswith(".ps1"):
                    continue
                script = resolve(root, argument.replace("${workspaceFolder}", str(root)))
                if script.is_file():
                    self.script(script, root)
                else:
                    self.missing.add((path, script))



# CubeMX owns these files in both firmware copies.
GENERATED_CORE = {
    "Inc/dma.h", "Inc/gpio.h", "Inc/main.h", "Inc/spi.h", "Inc/stm32_assert.h",
    "Inc/stm32g0xx_it.h", "Inc/usart.h", "Src/dma.c", "Src/gpio.c", "Src/main.c",
    "Src/spi.c", "Src/stm32g0xx_it.c", "Src/system_stm32g0xx.c", "Src/usart.c",
}


def check_layout(projects):
    issues = []
    shared_layouts = {}
    for project in projects:
        firmware = project.parent.parent
        core = firmware / "Core"
        if not core.is_dir():
            continue
        if firmware not in shared_layouts:
            disk = {file.relative_to(firmware).as_posix() for file in walk(core)
                    if file.suffix.lower() in {".c", ".h"}}
            app = {file.relative_to(firmware).as_posix() for file in walk(firmware / "App")
                   if file.suffix.lower() in {".c", ".h"}}
            shared_layouts[firmware] = app
            for file in sorted(disk):
                if file.removeprefix("Core/") not in GENERATED_CORE:
                    issues.append(f"{firmware}: non-CubeMX file in Core: {file}")
            c_dirs, h_dirs = {}, {}
            for file in sorted(app):
                relative = Path(file)
                index = c_dirs if relative.suffix.lower() == ".c" else h_dirs
                index.setdefault(relative.stem.lower(), set()).add(relative.parent.as_posix())
                if len(relative.parts) == 4 and relative.parts[:2] == ("App", "Task"):
                    module = relative.parent.name
                    expected_stem = f"Task_{module}"
                    if relative.stem != expected_stem:
                        issues.append(f"{firmware}: {file} must use the task filename '{expected_stem}'")
                    if relative.suffix == ".c":
                        expected_task = re.sub(r"(?<=[a-z])(?=[A-Z])|(?<=[a-z])(?=[0-9]+$)", "_", module).upper()
                        task_names = re.findall(r'\.name\s*=\s*"([^"]+)"', read(firmware / relative))
                        for task_name in task_names:
                            if task_name != expected_task:
                                issues.append(
                                    f"{firmware}: {file} uses RTX name '{task_name}', expected '{expected_task}'"
                                )
            for stem in sorted(c_dirs.keys() & h_dirs.keys()):
                if c_dirs[stem] != h_dirs[stem]:
                    issues.append(f"{firmware}: {stem}.c and {stem}.h are in different folders")
        app = shared_layouts[firmware]
        app_sources = {file for file in app if file.endswith(".c")}
        for target in ET.parse(project).findall("./Targets/Target"):
            label = f"{project} [{target.findtext('TargetName', '')}]"
            seen = set()
            enabled = set()
            for group in target.findall("./Groups/Group"):
                name = group.findtext("GroupName", "").replace("\\", "/")
                for file in group.findall("./Files/File"):
                    value = file.findtext("FilePath", "").strip()
                    if not value:
                        continue
                    absolute = resolve(project.parent, value)
                    if not absolute.is_relative_to(firmware):
                        continue
                    relative = absolute.relative_to(firmware).as_posix()
                    if not relative.startswith("App/") or absolute.suffix.lower() not in {".c", ".h"}:
                        continue
                    if absolute.suffix.lower() == ".h":
                        issues.append(f"{label}: header {relative} must not be added to Keil groups (use IncludePath)")
                        continue
                    expected = Path(relative).parent.as_posix()
                    if name != expected:
                        issues.append(f"{label}: {relative} in group '{name}', expected '{expected}'")
                    if relative in seen:
                        issues.append(f"{label}: duplicate entry for {relative}")
                    if relative not in app_sources:
                        issues.append(f"{label}: {relative} is missing on disk")
                    seen.add(relative)
                    if (group.findtext("GroupOption/CommonProperty/IncludeInBuild") != "0"
                            and file.findtext("FileOption/CommonProperty/IncludeInBuild") != "0"):
                        enabled.add(relative)
            for relative in sorted(app_sources - seen):
                issues.append(f"{label}: {relative} is missing from Keil groups")
            target_name = target.findtext("TargetName", "")
            if target_name == "SIL":
                protocols = {file for file in app if file.startswith("App/Protocol/") and file.endswith(".c")}
                drivers = {file for file in app if file.startswith("App/Drivers/") and file.endswith(".c")}
                for relative in sorted(protocols - enabled):
                    issues.append(f"{label}: protocol source {relative} is excluded from build")
                for relative in sorted(drivers & enabled):
                    issues.append(f"{label}: driver {relative} must be excluded")

    if shared_layouts:
        def application_files(entries):
            return {file for file in entries if not file.startswith("App/Tests/")}

        first, *others = shared_layouts.items()
        for firmware, entries in others:
            difference = application_files(entries) ^ application_files(first[1])
            for relative in sorted(difference):
                present = firmware if relative in entries else first[0]
                absent = first[0] if present == firmware else firmware
                issues.append(f"{relative}: present in {present}, missing in {absent}")
    return issues


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", nargs="?", type=Path, default=Path(__file__).resolve().parents[2],
                        help="folder to scan (default: LoRa root, including both sw copies)")
    parser.add_argument("--app-only", action="store_true", help="omit files under Drivers and RTE")
    parser.add_argument("--pack-root", type=Path, help="override the ARM CMSIS pack directory")
    parser.add_argument("--strict", action="store_true", help="fail on missing explicit references")
    parser.add_argument("--json", action="store_true", help="write a JSON report")
    args = parser.parse_args()
    root = args.root.resolve()
    if not root.is_dir():
        parser.error(f"folder not found: {root}")

    local_packs = Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData" / "Local")) / "Arm" / "Packs"
    user_packs = Path.home() / "AppData" / "Local" / "Arm" / "Packs"
    pack_root = args.pack_root or (local_packs if local_packs.is_dir() else user_packs)
    scan = Scan(pack_root.resolve())
    files = list(walk(root))
    projects = sorted(path for path in files if path.suffix.lower() in {".uvprojx", ".uvproj"})
    tasks = sorted(path for path in files if path.name == "tasks.json" and path.parent.name == ".vscode")
    if not projects and not tasks:
        parser.error("no Keil projects or VS Code tasks found")
    try:
        layout_issues = check_layout(projects)
        for project in projects:
            scan.keil(project)
        ci_scripts = {
            project.parent.parent.parent / "ci" / "firmware.py"
            for project in projects
        }
        for script in sorted(ci_scripts):
            if script.is_file():
                scan.gcc_ci(script)
        for task_file in tasks:
            scan.tasks(task_file)
    except (OSError, ET.ParseError, SyntaxError, ValueError) as exc:
        parser.exit(2, f"Cannot scan project: {exc}\n")

    app_dirs = {project.parent.parent for project in projects} | {task.parent.parent for task in tasks}
    app_dirs = {directory if directory.is_relative_to(root) else root for directory in app_dirs}
    candidates = {
        path.resolve() for directory in app_dirs for path in walk(directory, scan.outputs)
        if path.suffix.lower() in CANDIDATES
        and (not args.app_only or not {"drivers", "rte"}.intersection(
            part.lower() for part in path.relative_to(directory).parts[:-1]))
    }
    candidates.discard(Path(__file__).resolve())
    candidates.discard((Path(__file__).resolve().parent / "check_style.py").resolve())

    def display(path):
        return path.relative_to(root).as_posix() if path.is_relative_to(root) else str(path)

    unused = sorted(display(path) for path in candidates - scan.used)
    missing = [{"from": display(source), "path": display(path)} for source, path in sorted(scan.missing)]
    report = {
        "projects": [display(path) for path in projects],
        "entry_points": sorted(display(path) for path in scan.entries - set(projects)),
        "files_scanned": len(candidates),
        "unreferenced": unused,
        "missing_references": missing,
        "layout_issues": layout_issues,
    }
    if args.json:
        print(json.dumps(report, indent=2, ensure_ascii=False))
    else:
        print(f"{len(projects)} Keil projects, {len(tasks)} VS Code task files, {len(candidates)} source files")
        print(f"Candidates without detected references: {len(unused)}")
        for path in unused:
            print(f"  {path}")
        print(f"Keil/App layout differences: {len(layout_issues)}")
        for issue in layout_issues:
            print(f"  {issue}")
        if missing:
            print(f"Missing explicit references ({len(missing)}); review before acting on the report:")
            for item in missing:
                print(f"  {item['from']} -> {item['path']}")
    return 1 if layout_issues or (args.strict and missing) else 0


if __name__ == "__main__":
    raise SystemExit(main())








