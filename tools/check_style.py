#!/usr/bin/env python3
"""Enforce and optionally auto-fix the LoRa C11 coding standard on App/ sources."""

import argparse
from pathlib import Path
import re
import sys

MAX_LINE_LENGTH = 120
EXCLUDED_REL: set[str] = set()

LEGACY_FORBIDDEN = re.compile(r"\b(board_io|task_io|radio_spi|LORA_HIL)\b")
PASCAL_IDENT_RE = re.compile(r"^[A-Z][A-Za-z0-9]*$")
TASK_STEM_RE = re.compile(r"^Task_[A-Z][A-Za-z0-9]*$")
STATIC_VAR_RE = re.compile(r"^static\s+(?!const\b)(?:volatile\s+)?([A-Za-z_]\w*)\b[^(\n]*;")
TYPEDEF_FN_RE = re.compile(r"^\s*typedef\b.*\(\s*\*\s*([A-Za-z_]\w*)\s*\)\s*\(")
TYPEDEF_SIMPLE_RE = re.compile(r"^\s*typedef\b[^{};]*\b([A-Za-z_]\w*)\s*;")
TYPEDEF_CLOSE_RE = re.compile(r"^\s*\}\s*([A-Za-z_]\w*)\s*;")
FUNC_DEF_START_RE = re.compile(
    r"^(static\s+|__WEAK\s+)*(?:const\s+)?[A-Za-z_]\w*(?:\s*\*+|\s+)([A-Za-z_]\w*)\s*\("
)
CONTROL_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "else"}
SECTION_RE = re.compile(
    r"^\s*\*\s+(Defines & local types|Static variables|Static function declarations|"
    r"Static functions|Extern functions)\b"
)


def stem_to_guard(stem: str) -> str:
    return re.sub(r"(?<=[a-z])(?=[A-Z])|(?<=[a-z])(?=[0-9]+$)", "_", stem).upper() + "_H"


def auto_fix_file(path: Path) -> bool:
    """Apply safe, deterministic style fixes (tabs->spaces, trailing ws, EOF newline, header guards)."""
    raw = path.read_text(encoding="utf-8-sig", errors="replace")
    normalized = raw.replace("\r\n", "\n").replace("\r", "\n")
    lines = normalized.split("\n")

    fixed_lines = []
    blank_run = 0
    for line in lines:
        line = line.replace("\t", "    ").rstrip(" \t")
        if line == "":
            blank_run += 1
            if blank_run <= 1:
                fixed_lines.append(line)
        else:
            blank_run = 0
            fixed_lines.append(line)

    # Strip leading/trailing blank lines
    while fixed_lines and fixed_lines[0] == "":
        fixed_lines.pop(0)
    while fixed_lines and fixed_lines[-1] == "":
        fixed_lines.pop()

    # Auto-add missing include guards on .h files
    if path.suffix.lower() == ".h" and fixed_lines:
        guard = stem_to_guard(path.stem)
        if not fixed_lines[0].startswith("#ifndef "):
            fixed_lines = [f"#ifndef {guard}", f"#define {guard}", ""] + fixed_lines + ["", "#endif"]

    new_text = "\n".join(fixed_lines) + "\n"
    if new_text != raw:
        path.write_text(new_text, encoding="utf-8", newline="\n")
        return True
    return False


def check_header(rel: str, lines: list[str], stem: str) -> list[str]:
    errors = []
    guard = stem_to_guard(stem)
    non_empty = [(i + 1, ln.strip()) for i, ln in enumerate(lines) if ln.strip()]
    if len(non_empty) < 3:
        errors.append(f"{rel}:1: [HEADER_GUARD] header too short or missing include guard {guard}")
        return errors
    if non_empty[0][1] != f"#ifndef {guard}":
        errors.append(f"{rel}:{non_empty[0][0]}: [HEADER_GUARD] expected '#ifndef {guard}'")
    if non_empty[1][1] != f"#define {guard}":
        errors.append(f"{rel}:{non_empty[1][0]}: [HEADER_GUARD] expected '#define {guard}'")
    if non_empty[-1][1] != "#endif":
        errors.append(f"{rel}:{non_empty[-1][0]}: [HEADER_GUARD] expected final '#endif'")
    return errors


def check_source_sections(rel: str, lines: list[str]) -> list[str]:
    found = []
    for idx, line in enumerate(lines, start=1):
        match = SECTION_RE.match(line)
        if match:
            found.append((match.group(1), idx))
    names = [name for name, _ in found]
    valid_orders = (
        [
            "Defines & local types",
            "Static variables",
            "Static function declarations",
            "Static functions",
            "Extern functions",
        ],
        [
            "Defines & local types",
            "Static function declarations",
            "Static variables",
            "Static functions",
            "Extern functions",
        ],
    )
    if names not in valid_orders:
        return [
            f"{rel}:1: [SECTION_ORDER] invalid or missing C file sections {names}; "
            f"expected Defines & local types -> Static variables / Static function declarations "
            f"-> Static functions -> Extern functions"
        ]
    return []


def check_typedef_names(rel: str, lines: list[str]) -> list[str]:
    errors = []
    in_typedef_block = False
    for idx, line in enumerate(lines, start=1):
        stripped = line.strip()
        if stripped.startswith("//") or stripped.startswith("*"):
            continue
        m_fn = TYPEDEF_FN_RE.match(line)
        if m_fn:
            name = m_fn.group(1)
            if not name.endswith("_t"):
                errors.append(f"{rel}:{idx}: [TYPEDEF_SUFFIX] typedef '{name}' must end with '_t'")
            continue
        m_simple = TYPEDEF_SIMPLE_RE.match(line)
        if m_simple:
            name = m_simple.group(1)
            if not name.endswith("_t"):
                errors.append(f"{rel}:{idx}: [TYPEDEF_SUFFIX] typedef '{name}' must end with '_t'")
            continue
        if re.match(r"^\s*typedef\s+(struct|enum|union)\b", line) and "{" in line:
            in_typedef_block = True
        if in_typedef_block:
            m_close = TYPEDEF_CLOSE_RE.match(line)
            if m_close:
                name = m_close.group(1)
                if not name.endswith("_t"):
                    errors.append(
                        f"{rel}:{idx}: [TYPEDEF_SUFFIX] typedef '{name}' must end with '_t'"
                    )
                in_typedef_block = False
    return errors


def check_camel_path(rel: str, stem: str) -> list[str]:
    """Require UpperCamelCase folders/files and Task_<Module> naming for task files."""
    errors = []
    parts = Path(rel).parts
    for folder in parts[1:-1]:
        if not PASCAL_IDENT_RE.match(folder):
            errors.append(f"{rel}:1: [PASCAL_PATH] folder '{folder}' must start with uppercase (UpperCamelCase)")
    if rel.startswith("App/Task/"):
        if not TASK_STEM_RE.match(stem):
            errors.append(f"{rel}:1: [TASK_PATH] task file stem '{stem}' must match 'Task_<UpperCamel>'")
    elif not PASCAL_IDENT_RE.match(stem):
        errors.append(f"{rel}:1: [PASCAL_PATH] file stem '{stem}' must start with uppercase (UpperCamelCase)")
    return errors


def check_function_prefixes(rel: str, lines: list[str], stem: str) -> list[str]:
    """Require functions to start with '<FileStem>_' followed by UpperCamelCase action."""
    errors = []
    prefix_re = re.compile(rf"^{re.escape(stem)}_[A-Z][A-Za-z0-9]*$")
    is_test = rel.startswith("App/Tests/")
    for idx, line in enumerate(lines, start=1):
        if line.startswith(" ") or line.startswith("\t") or line.startswith("#") or line.startswith("typedef"):
            continue
        match = FUNC_DEF_START_RE.match(line)
        if not match:
            continue
        is_static = line.startswith("static ")
        name = match.group(2)
        if name in CONTROL_KEYWORDS:
            continue
        # Only check definitions (not forward prototypes ending in ';')
        is_proto = False
        for look in range(idx - 1, min(idx + 4, len(lines))):
            tail = lines[look].strip()
            if tail.endswith(";"):
                is_proto = True
                break
            if "{" in tail:
                break
        if is_proto:
            continue
        if is_test and not is_static:
            continue
        if not prefix_re.match(name):
            errors.append(
                f"{rel}:{idx}: [FUNC_PREFIX] function '{name}' must match '{stem}_<PascalName>'"
            )
    return errors


def check_static_globals(rel: str, lines: list[str]) -> list[str]:
    """Require mutable top-level static globals to be organized inside typedef struct (*_t)."""
    errors = []
    for idx, line in enumerate(lines, start=1):
        m = STATIC_VAR_RE.match(line)
        if m:
            type_name = m.group(1)
            if not type_name.endswith("_t") or type_name in {
                "uint8_t", "uint16_t", "uint32_t", "int8_t", "int16_t", "int32_t",
                "size_t", "uintptr_t", "osThreadId_t", "osMessageQueueId_t", "osSemaphoreId_t",
            }:
                errors.append(
                    f"{rel}:{idx}: [STATIC_STRUCT] mutable static global of type '{type_name}' "
                    f"should be grouped in a module typedef struct"
                )
    return errors


def check_queue_ownership(rel: str, lines: list[str], stem: str) -> list[str]:
    """Require osMessageQueueNew to only be called inside Task_*_Init of the consuming task."""
    if rel.startswith("App/Tests/"):
        return []
    errors = []
    current_fn = ""
    for idx, line in enumerate(lines, start=1):
        if not line.startswith((" ", "\t", "#", "typedef", "/*", "*")):
            m = FUNC_DEF_START_RE.match(line)
            if m and m.group(2) not in CONTROL_KEYWORDS and not line.strip().endswith(";"):
                current_fn = m.group(2)
        if "osMessageQueueNew(" in line:
            if not rel.startswith("App/Task/") or current_fn != f"{stem}_Init":
                errors.append(
                    f"{rel}:{idx}: [QUEUE_OWNER] osMessageQueueNew must only be called inside "
                    f"'{stem}_Init' of the consuming task (found in '{current_fn or 'global'}')"
                )
    return errors


def check_file(root: Path, path: Path) -> list[str]:
    rel = path.relative_to(root).as_posix()
    if rel in EXCLUDED_REL:
        return []
    text = path.read_text(encoding="utf-8-sig", errors="replace")
    lines = text.splitlines()
    errors = check_camel_path(rel, path.stem)

    for idx, line in enumerate(lines, start=1):
        if "\t" in line:
            errors.append(f"{rel}:{idx}: [NO_TABS] tab character found (use 4 spaces)")
        if line != line.rstrip(" \t"):
            errors.append(f"{rel}:{idx}: [TRAILING_WS] trailing whitespace")
        if len(line) > MAX_LINE_LENGTH:
            errors.append(
                f"{rel}:{idx}: [LINE_LEN] line exceeds {MAX_LINE_LENGTH} chars ({len(line)})"
            )
        legacy = LEGACY_FORBIDDEN.search(line)
        if legacy:
            errors.append(f"{rel}:{idx}: [LEGACY_REF] forbidden symbol '{legacy.group(1)}'")

    if path.suffix.lower() == ".h":
        errors.extend(check_header(rel, lines, path.stem))
    elif path.suffix.lower() == ".c":
        errors.extend(check_source_sections(rel, lines))
        errors.extend(check_function_prefixes(rel, lines, path.stem))
        errors.extend(check_static_globals(rel, lines))
        errors.extend(check_queue_ownership(rel, lines, path.stem))

    errors.extend(check_typedef_names(rel, lines))
    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "root",
        nargs="?",
        type=Path,
        default=Path(__file__).resolve().parents[1],
        help="firmware root directory (default: sw/)",
    )
    parser.add_argument(
        "--fix",
        action="store_true",
        help="automatically fix tabs, trailing whitespace, blank lines, EOL and header guards",
    )
    args = parser.parse_args()
    root = args.root.resolve()
    app_dir = root / "App"
    if not app_dir.is_dir():
        print(f"[STYLE] App directory not found: {app_dir}", file=sys.stderr)
        return 2

    files = sorted(
        p for p in app_dir.rglob("*")
        if p.is_file() and p.suffix.lower() in {".c", ".h"}
    )
    all_errors = []
    checked = 0
    fixed = 0
    for path in files:
        rel = path.relative_to(root).as_posix()
        if rel in EXCLUDED_REL:
            continue
        checked += 1
        if args.fix and auto_fix_file(path):
            fixed += 1
        all_errors.extend(check_file(root, path))

    if fixed:
        print(f"[STYLE] Auto-fixed formatting in {fixed} file(s)")

    if all_errors:
        print(f"[STYLE] LoRa C11 coding standard check FAILED ({len(all_errors)} issue(s)):")
        for err in all_errors:
            print(f"  {err}")
        return 1

    print(f"[STYLE] LoRa C11 coding standard check PASS ({checked} files checked)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
