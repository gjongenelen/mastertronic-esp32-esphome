#!/usr/bin/env python3
"""Build the STM32F030R8 application only. No flasher or backup access."""
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess as sp

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "build"
LIMIT = 28 * 1024
BASE = 0x08000000
HEADERS = {
    "cmsis_compiler.h": ("b51963d271c1571ca3463654c76aa7ea50c4eac5d0a2710df10414ac64d9e0f8",
        "https://raw.githubusercontent.com/ARM-software/CMSIS_5/5.9.0/CMSIS/Core/Include/cmsis_compiler.h"),
    "cmsis_gcc.h": ("43bfd1fe69fbbc2ca70aaf7d43cc3e20f16e0c7f66e1bdef9b51af6dc14b2617",
        "https://raw.githubusercontent.com/ARM-software/CMSIS_5/5.9.0/CMSIS/Core/Include/cmsis_gcc.h"),
    "cmsis_version.h": ("184c19fd3ee73632edf35a0b4d49cd48be75fbf49e6ccb19d9db05fa83bea4b3",
        "https://raw.githubusercontent.com/ARM-software/CMSIS_5/5.9.0/CMSIS/Core/Include/cmsis_version.h"),
    "core_cm0.h": ("ac13cb645f108666a0e57c93467872660d6bc860a839f840dc870b7a5863b4bf",
        "https://raw.githubusercontent.com/ARM-software/CMSIS_5/5.9.0/CMSIS/Core/Include/core_cm0.h"),
    "stm32f030x8.h": ("bd262b0354d3c9188bf98770cf5724db9fb634d42ca5111a3ee8b7cb7f369cba",
        "https://raw.githubusercontent.com/STMicroelectronics/cmsis-device-f0/v2.3.8/Include/stm32f030x8.h"),
    "system_stm32f0xx.h": ("d7773a877737eee25efd275f32046c67f473fd23f5278e53004490f48096dbfb",
        "https://raw.githubusercontent.com/STMicroelectronics/cmsis-device-f0/v2.3.8/Include/system_stm32f0xx.h"),
}


def sha(data):
    return hashlib.sha256(data).hexdigest()


def extract(elf):
    if elf[:6] != b"\x7fELF\x01\x01" or struct.unpack_from("<H", elf, 18)[0] != 40:
        raise SystemExit("Expected ARM ELF32")
    off = struct.unpack_from("<I", elf, 28)[0]
    size, count = struct.unpack_from("<HH", elf, 42)
    result = bytearray()
    for i in range(count):
        kind, src, _, addr, n = struct.unpack_from("<5I", elf, off+i*size)
        if kind != 1 or not n:
            continue
        if not (BASE+len(result) <= addr <= BASE+LIMIT-n and src+n <= len(elf)):
            raise SystemExit("Invalid load region")
        result.extend(b"\xff" * (addr-BASE-len(result)))
        result.extend(elf[src:src+n])
    sp0, reset = struct.unpack_from("<II", result)
    if sp0 != 0x20002000 or not (reset & 1 and BASE+192 < reset < BASE+len(result)):
        raise SystemExit("Invalid reset vector")
    return bytes(result)


def build():
    os.chdir(ROOT)
    os.umask(0o077)
    (OUT / "cmsis").mkdir(parents=True, exist_ok=True)
    for name, (digest, url) in HEADERS.items():
        path = OUT / "cmsis" / name
        data = path.read_bytes() if path.exists() else sp.check_output(["curl", "-fsSL", url])
        if sha(data) != digest:
            raise SystemExit("CMSIS checksum mismatch for " + name)
        if not path.exists():
            path.write_bytes(data)
    for name in ("board", "io"):
        sp.run(["clang", "--target=arm-none-eabi", "-mcpu=cortex-m0", "-mthumb", "-std=gnu11",
                "-ffreestanding", "-fno-builtin", "-Os", "-Wall", "-Wextra", "-Werror",
                "-fno-unwind-tables", "-ffunction-sections", "-fdata-sections", "-isystem",
                "build/cmsis", "-Iesphome", "-Istm32", "-c", f"stm32/{name}.c", "-o",
                f"build/{name}.o"], check=True)
    linker = ["ld.lld"]
    if not shutil.which("ld.lld"):
        lib = Path(sp.check_output(["rustc", "--print", "target-libdir"], text=True).strip())
        linker = [str(lib.parent / "bin/rust-lld"), "-flavor", "gnu"]
    sp.run(linker + ["-T", "stm32/board.ld", "--gc-sections", "-Map=build/mt-io.map",
                     "build/board.o", "build/io.o", "-o", "build/mt-io.elf"], check=True)
    app = extract((OUT / "mt-io.elf").read_bytes())
    print(f"STM32F030R8 {len(app)} bytes, SHA-256 {sha(app)}")
    versions = OUT / "versions"
    versions.mkdir(exist_ok=True)
    (versions / f"{sha(app)}.bin").write_bytes(app)
    (OUT / "mt-io.bin").write_bytes(app)


if __name__ == "__main__":
    build()
