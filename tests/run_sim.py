import argparse
from bisect import bisect_left
from collections import defaultdict
import json
from pathlib import Path
import re
from struct import pack, unpack
import sys

workspace = Path(__file__).resolve().parents[1]
local_packages = Path(__file__).resolve().parent / ".python"
if local_packages.is_dir():
    sys.path.insert(0, str(local_packages))

parser = argparse.ArgumentParser(description="Run the LoRa SIL AXF and report Unity results and line coverage.")
parser.add_argument("image", type=Path)
parser.add_argument("packages", nargs="?", type=Path)
args = parser.parse_args()
if args.packages:
    sys.path.insert(0, str(args.packages))

from elftools.elf.elffile import ELFFile
from unicorn import Uc, UC_ARCH_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE, UC_MODE_MCLASS, UC_MODE_THUMB
from unicorn.arm_const import UC_CPU_ARM_CORTEX_M0, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_ARM_REG_R0, UC_ARM_REG_SP

UNITY_LINE_RE = re.compile(r"^(.+?):(\d+):([^:]+):(PASS|FAIL|IGNORE)(?::(.*))?$")


def find_symbol(elf, name):
    symtab = elf.get_section_by_name(".symtab")
    if symtab is None:
        return None
    for sym in symtab.iter_symbols():
        if sym.name == name:
            return sym["st_value"]
    return None


def read_unity_results(elf, cpu):
    """Extract Unity formatted test output from Unicorn RAM and parse per-test results."""
    buf_addr = find_symbol(elf, "simUnityOutput")
    len_addr = find_symbol(elf, "simUnityOutputLen")
    if not buf_addr or not len_addr:
        return None, ""

    length, = unpack("<I", bytes(cpu.mem_read(len_addr, 4)))
    length = min(length, 2048)
    raw = bytes(cpu.mem_read(buf_addr, length)).decode("utf-8", errors="replace")

    grouped = defaultdict(list)
    total = passed = failed = ignored = 0
    first_failure = None

    for line in raw.splitlines():
        m = UNITY_LINE_RE.match(line.strip())
        if not m:
            continue
        file_raw, line_s, test_name, status, msg = m.groups()
        file_name = Path(file_raw.replace("\\", "/")).name
        line_num = int(line_s)
        total += 1
        if status == "PASS":
            passed += 1
        elif status == "IGNORE":
            ignored += 1
        else:
            failed += 1
            if first_failure is None:
                first_failure = {
                    "file": file_name,
                    "line": line_num,
                    "test": test_name,
                    "message": (msg or "").strip(),
                }
        grouped[file_name].append({
            "name": test_name,
            "file": file_name,
            "line": line_num,
            "status": status,
            "passed": status == "PASS",
            "message": (msg or "").strip(),
        })

    suites = [{"name": fname, "tests": tests} for fname, tests in grouped.items()]
    summary = {
        "framework": "Unity",
        "tests_run": total,
        "tests_passed": passed,
        "tests_failed": failed,
        "tests_ignored": ignored,
        "first_failure": first_failure,
        "suites": suites,
    }
    return summary, raw


def print_unity_results(results, raw_output, json_path):
    if raw_output:
        for line in raw_output.splitlines():
            print(line)
    if results:
        json_path.write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")


def source_paths(program, unit):
    version = program.header.version
    directories = program.header.include_directory
    comp_dir = unit.get_top_DIE().attributes.get("DW_AT_comp_dir")
    base = Path(comp_dir.value.decode("utf-8") if comp_dir else ".")
    paths = {}
    for index, entry in enumerate(program.header.file_entry, start=int(version < 5)):
        directory = entry.dir_index
        if version >= 5 or directory:
            relative = directories[directory - int(version < 5)].decode("utf-8")
            parent = base / relative
        else:
            parent = base
        path = (parent / entry.name.decode("utf-8")).resolve()
        if (path.is_relative_to(workspace / "App")
                and not path.is_relative_to(workspace / "App" / "Tests")
                and path.suffix.lower() == ".c" and path.is_file()):
            paths[index] = path
    return paths


def collect_coverage(elf, executed):
    """Map exercised ARM instructions to linked DWARF source lines."""
    if not elf.has_dwarf_info(strict=True):
        raise SystemExit("SIL coverage requires AXF debug information.")
    dwarf = elf.get_dwarf_info()
    addresses = sorted(executed)
    executable = [(segment["p_vaddr"], segment["p_vaddr"] + segment["p_filesz"])
                  for segment in elf.iter_segments("PT_LOAD") if segment["p_flags"] & 1]
    coverage = defaultdict(dict)
    for unit in dwarf.iter_CUs():
        program = dwarf.line_program_for_CU(unit)
        if program is None:
            continue
        paths = source_paths(program, unit)
        previous = None
        for row in program.get_entries():
            state = row.state
            if state is None:
                continue
            if previous is not None and previous.file in paths and previous.line:
                start, end = previous.address, state.address
                if start < end and any(low <= start < high for low, high in executable):
                    index = bisect_left(addresses, start)
                    hit = index < len(addresses) and addresses[index] < end
                    lines = coverage[paths[previous.file]]
                    lines[previous.line] = max(lines.get(previous.line, 0), int(hit))
            previous = None if state.end_sequence else state
    if not coverage:
        raise SystemExit("No linked application lines found for SIL coverage.")
    return coverage


def write_report(report, coverage):
    records = ["TN:LoRa SIL"]
    total, covered = 0, 0
    for source, lines in sorted(coverage.items()):
        hits = sum(lines.values())
        records.append(f"SF:{source.as_posix()}")
        records.extend(f"DA:{line},{hit}" for line, hit in sorted(lines.items()))
        records.extend((f"LF:{len(lines)}", f"LH:{hits}", "end_of_record"))
        print(f"  {source.relative_to(workspace).as_posix()}: "
              f"{hits}/{len(lines)} lines ({100 * hits / len(lines):.1f}%)")
        total += len(lines)
        covered += hits
    temporary = report.with_suffix(".tmp")
    temporary.write_text("\n".join(records) + "\n", encoding="utf-8")
    temporary.replace(report)
    print(f"SIL line coverage: {covered}/{total} ({100 * covered / total:.1f}%)")
    print(f"LCOV: {report.resolve()}")


report = args.image.with_name("lcov.info")
unity_json = args.image.with_name("unity-results.json")
report.unlink(missing_ok=True)
unity_json.unlink(missing_ok=True)
with args.image.open("rb") as stream:
    elf = ELFFile(stream)
    if elf.elfclass != 32 or not elf.little_endian or elf["e_machine"] != "EM_ARM":
        raise SystemExit("Expected a little-endian ARM ELF32 image.")

    cpu = Uc(UC_ARCH_ARM, UC_MODE_THUMB | UC_MODE_MCLASS)
    cpu.ctl_set_cpu_model(UC_CPU_ARM_CORTEX_M0)
    cpu.mem_map(0x08000000, 0x100000)
    cpu.mem_map(0x20000000, 0x20000)
    gpio_base = 0x50000000
    cpu.mem_map(gpio_base, 0x2000)

    def write_gpio(uc, _access, address, _size, value, _data):
        offset = (address - gpio_base) % 0x400
        if offset == 0x18:
            output = address - 4
            current, = unpack("<I", uc.mem_read(output, 4))
            uc.mem_write(output, pack("<I", (current & ~(value >> 16)) | (value & 0xFFFF)))
        elif offset == 0x28:
            output = address - 0x14
            current, = unpack("<I", uc.mem_read(output, 4))
            uc.mem_write(output, pack("<I", current & ~value))

    cpu.hook_add(UC_HOOK_MEM_WRITE, write_gpio, begin=gpio_base, end=gpio_base + 0x1FFF)
    for segment in elf.iter_segments("PT_LOAD"):
        if segment["p_filesz"]:
            cpu.mem_write(segment["p_vaddr"], segment.data())

    executed = set()

    def trace_instruction(_cpu, address, _size, visited):
        visited.add(address)

    cpu.hook_add(UC_HOOK_CODE, trace_instruction, executed)
    stop = 0x080FF000
    cpu.reg_write(UC_ARM_REG_SP, 0x20020000)
    cpu.reg_write(UC_ARM_REG_LR, stop | 1)
    cpu.emu_start(elf["e_entry"] | 1, stop, timeout=5_000_000, count=2_000_000)
    if cpu.reg_read(UC_ARM_REG_PC) != stop:
        raise SystemExit("Simulation did not return")
    unity_results, raw_output = read_unity_results(elf, cpu)
    print_unity_results(unity_results, raw_output, unity_json)
    failures = cpu.reg_read(UC_ARM_REG_R0)
    if failures:
        fail = unity_results["first_failure"] if unity_results else None
        if fail:
            raise SystemExit(f"FAIL: {fail['file']}:{fail['line']} {fail['test']} - {fail['message']}")
        raise SystemExit(f"FAIL: {failures} Unity test failure(s)")
    coverage = collect_coverage(elf, executed)

print("PASS SIL: Cortex-M0+ Unity tests & coverage")
write_report(report, coverage)
