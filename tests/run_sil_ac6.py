#!/usr/bin/env python3
"""Build the Cortex-M0+ SIL AXF with Arm Compiler 6 (armclang/armlink) and run it in Unicorn."""

from __future__ import annotations

import argparse
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


def run(cmd: list[str], cwd: Path) -> None:
    print("+", shlex.join(cmd), flush=True)
    subprocess.run(cmd, cwd=cwd, check=True)


def resolve_tool(name: str, arm_bin: Path | None) -> str:
    if arm_bin is not None:
        for candidate in (arm_bin / name, arm_bin / f"{name}.exe"):
            if candidate.is_file():
                return str(candidate)
    found = shutil.which(name)
    if found:
        return found
    raise FileNotFoundError(f"Arm Compiler tool '{name}' not found on PATH or in {arm_bin}")


def main() -> int:
    repo = Path(__file__).resolve().parents[1]
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rtos-include", type=Path, required=True,
                        help="Path to CMSIS RTOS2 Include directory (containing cmsis_os2.h).")
    parser.add_argument("--unity-include", type=Path, required=True,
                        help="Path to Unity src directory (containing unity.c and unity.h).")
    parser.add_argument("--arm-bin", type=Path, default=None,
                        help="Optional directory containing armclang and armlink (defaults to PATH).")
    parser.add_argument("--build-dir", type=Path, default=repo / "tests" / ".build" / "SIL",
                        help="Output directory for SIL objects, AXF, and coverage reports.")
    args = parser.parse_args()

    armclang = resolve_tool("armclang", args.arm_bin)
    armlink = resolve_tool("armlink", args.arm_bin)

    build_dir = args.build_dir.resolve()
    build_dir.mkdir(parents=True, exist_ok=True)

    unity_c = (args.unity_include / "unity.c").resolve()
    if not unity_c.is_file():
        raise FileNotFoundError(f"unity.c not found at {unity_c}")
    if not (args.rtos_include / "cmsis_os2.h").is_file():
        raise FileNotFoundError(f"cmsis_os2.h not found in {args.rtos_include}")

    includes = [
        repo / "Core" / "Inc",
        repo / "App",
        repo / "App" / "Protocol" / "At",
        repo / "App" / "Protocol" / "DebugUart",
        repo / "App" / "Protocol" / "Sx126x",
        repo / "App" / "Drivers",
        repo / "App" / "Task",
        args.rtos_include.resolve(),
        args.unity_include.resolve(),
        repo / "tests",
        repo / "Drivers" / "CMSIS" / "Include",
        repo / "Drivers" / "CMSIS" / "Device" / "ST" / "STM32G0xx" / "Include",
        repo / "Drivers" / "STM32G0xx_HAL_Driver" / "Inc",
    ]
    common_flags = [
        "--target=arm-arm-none-eabi",
        "-mcpu=cortex-m0plus",
        "-mthumb",
        "-std=c11",
        "-ffunction-sections",
        "-D__MICROLIB",
        "-DSTM32G0B1xx",
        "-DUSE_FULL_LL_DRIVER",
        "-DUNITY_INCLUDE_CONFIG_H",
        *[f"-I{inc}" for inc in includes],
    ]

    harness_sources = [
        unity_c,
        repo / "App" / "Tests" / "Sil" / "Sim.c",
        repo / "App" / "Tests" / "Sil" / "IrqSim.c",
    ]
    protocols = sorted((repo / "App" / "Protocol").rglob("*.c"))
    tasks = sorted((repo / "App" / "Task").rglob("*.c"))
    app_sources = protocols + tasks

    objects: list[Path] = []
    for src in harness_sources:
        obj = build_dir / f"{src.name}.o"
        extra = ["-Oz"]
        if src != unity_c:
            extra.extend(["-Wall", "-Wextra", "-Werror"])
        run([armclang, *common_flags, *extra, "-c", str(src), "-o", str(obj)], cwd=repo)
        objects.append(obj)

    for src in app_sources:
        obj = build_dir / f"{src.name}.o"
        run(
            [armclang, *common_flags, "-Og", "-g", "-Wall", "-Wextra", "-Werror",
             "-c", str(src), "-o", str(obj)],
            cwd=repo,
        )
        objects.append(obj)

    image = build_dir / "LoRa_SIL.axf"
    scatter = repo / "tests" / "sim.sct"
    run(
        [
            armlink,
            "--cpu=Cortex-M0+",
            "--library_type=microlib",
            "--entry=Sim_RunTests",
            f"--scatter={scatter}",
            *[str(obj) for obj in objects],
            "-o",
            str(image),
        ],
        cwd=repo,
    )

    run([sys.executable, str(repo / "tests" / "run_sim.py"), str(image)], cwd=repo)
    print(f"SIL image: {image}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
