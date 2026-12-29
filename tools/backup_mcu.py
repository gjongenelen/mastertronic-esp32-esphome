#!/usr/bin/env python3
"""Read a Mastertronic STM32F030R8 using the temporary ESPHome ROM reader."""

import argparse
import asyncio
import hashlib
import json
import logging
import os
from pathlib import Path
import secrets
import struct
import sys
import tempfile
import time
from datetime import datetime, timezone

ROOT = Path(__file__).resolve().parents[1]
BACKUPS = ROOT / "firmware" / "backups"
NAME = "mastertronic-backup"
SERVICE = "read_mastertronic_page"
FLASH_SIZE = 65536
PAGE = 1024
VENDOR_LEN = 27868
VENDOR_SHA = "a01781e4e5eaf38d6bd779e00cf0ee783306adc0e57ec4bf4072f48993926024"
ERRORS = {
    "read_double_nack": "Two NACKs on the initial read. This strongly suggests active readout protection on the F030x8.",
    "read_nack": "First read refused. The protection level is unknown.",
    "wrong_id": "Unexpected chip family (expected 0x0440). No memory was read.",
    "sync_timeout": "No bootloader response. Check BOOT0 at reset, RX/TX and GND. Protection status unknown.",
    "not_quiet": "UART still active. Check boot mode and wait for an idle line.",
    "occupied": "The ESP has an active session. Restart both devices in the correct mode before retrying.",
    "nack": "Bootloader refused a command. Protection status unknown.",
    "rx_timeout": "Incomplete bootloader response. Protection status unknown.",
    "unexpected_rx": "Unexpected UART data. Check boot mode and connection.",
}


class BackupError(Exception):
    pass


def sha(data):
    return hashlib.sha256(data).hexdigest()


async def receive_part(call, ticket, part):
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        reply = await call(ticket, part)
        if not isinstance(reply, dict) or reply.get("ticket") != ticket or reply.get("part") != part:
            raise BackupError("Reply belongs to another session or page.")
        status = reply.get("status")
        if status == "waiting":
            await asyncio.sleep(0.06)
            continue
        if status != "ready":
            raise BackupError(ERRORS.get(status, "The ESP ended the read attempt."))
        if reply.get("pid") != 0x440:
            raise BackupError("Unexpected chip family.")
        encoded = reply.get("data")
        n = PAGE if part < 128 else 16
        if not isinstance(encoded, str) or len(encoded) != 2 * n or any(c not in "0123456789abcdef" for c in encoded):
            raise BackupError("Incomplete or damaged page.")
        return bytes.fromhex(encoded)
    raise BackupError("ESP response timed out. Protection status unknown.")


def save(folder, name, data):
    path = folder / name
    with path.open("xb") as file:
        file.write(data)
        file.flush()
        os.fsync(file.fileno())
    if path.read_bytes() != data:
        raise BackupError("The saved file differs from the original data.")


async def backup(call, destination=BACKUPS, report=print):
    ticket = secrets.randbelow(0x7FFFFFFE) + 1
    image = bytearray()
    report("Checking bootloader, chip family and read access.")
    for part in range(128):
        page = await receive_part(call, ticket, part)
        if part == 0:
            report("Chip family 0x0440. First block of main flash is readable.")
        if part < 64:
            image.extend(page)
        else:
            start = (part - 64) * PAGE
            if image[start:start + PAGE] != page:
                raise BackupError(f"Mismatch at 0x{0x08000000 + start:08X}. No verified backup.")
        if part % 16 == 15:
            report(f"Pass {part // 64 + 1} of 2, {part % 64 + 1} of 64 KiB.")

    if len(image) != FLASH_SIZE or len(set(image)) < 2:
        raise BackupError("Main flash is empty or incomplete.")
    sp, reset = struct.unpack_from("<II", image)
    vectors = 0x20000000 < sp <= 0x20002000 and sp % 4 == 0 and 0x08000000 < reset < 0x08010000 and reset % 2 == 1
    stock = sha(image[:VENDOR_LEN]) == VENDOR_SHA
    cal = image[-PAGE:]
    erased = cal[:4] == b"\xff" * 4
    timestamp = datetime.now(timezone.utc)
    destination.mkdir(parents=True, mode=0o700, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix=timestamp.strftime("stm32-%Y%m%dT%H%M%SZ-"), dir=destination))
    # Save the two-pass result before attempting optional, separately scoped reads.
    save(folder, "main-flash.bin", image)
    save(folder, "page63.bin", cal)
    report(f"Saved two matching reads in {folder}")
    report(f"Main flash SHA-256 {sha(image)}")
    if stock:
        report("The first 27,868 bytes match Focustronic FW01.04.14.")
    else:
        report("Warning. The application differs from reference FW01.04.14.")
    if not vectors or erased:
        report("Warning. Unexpected vectors or an erased first calibration word. Inspect the backup before use.")

    meta = {
        "utc": timestamp.isoformat(), "product_id": "0x0440", "base": "0x08000000",
        "length": len(image), "matching_passes": 2, "sha256": sha(image),
        "page63_base": "0x0800FC00", "page63_sha256": sha(cal),
        "first_cal_word_erased": erased, "vectors_plausible": vectors,
        "matches_fw01_04_14_prefix": stock, "option_bytes": "unavailable",
    }
    try:
        first = await receive_part(call, ticket, 128)
        second = await receive_part(call, ticket, 129)
        if first != second:
            raise BackupError("The two option byte reads differ.")
    except Exception as exc:
        reason = str(exc) if isinstance(exc, BackupError) else type(exc).__name__
        report(f"Main flash is complete. Could not confirm option bytes ({reason}).")
    else:
        # Record configuration as diagnostic metadata only, never a flashable file.
        normal = first[:2] == b"\xaa\x55"
        meta["option_bytes"] = {"base": "0x1FFFF800", "hex": first.hex(), "matching_passes": 2,
                                "rdp": "level_0" if normal else "inconclusive"}
        if normal:
            report("Option bytes confirm RDP level 0. Readout protection is off.")
        else:
            report("Unexpected option bytes. RDP level is inconclusive.")
    save(folder, "manifest.json", (json.dumps(meta, indent=2) + "\n").encode())
    return folder


async def connect(device):
    import yaml
    from aioesphomeapi import APIClient

    try:
        key = yaml.safe_load((ROOT / "esphome" / "secrets.yaml").read_text())["api_encryption_key"]
        if not isinstance(key, str) or not key:
            raise ValueError
    except Exception:
        raise BackupError("Check api_encryption_key in esphome/secrets.yaml.") from None
    client = APIClient(device, 6053, None, noise_psk=key, expected_name=NAME, client_info="MT read-only")
    await client.connect(login=True, log_errors=False)
    try:
        _, services = await client.list_entities_services()
        service = next((s for s in services if s.name == SERVICE), None)
        if service is None or [arg.name for arg in service.args] != ["ticket", "part"]:
            raise BackupError("No matching backup action on this ESP32.")

        async def call(ticket, part):
            reply = await client.execute_service(service, {"ticket": ticket, "part": part},
                                                 return_response=True, timeout=6)
            if reply is None or not reply.success:
                raise BackupError("The ESPHome action returned no result.")
            return json.loads(reply.response_data)

        await backup(call)
    finally:
        await client.disconnect()


def main():
    parser = argparse.ArgumentParser(description="Read the STM32F030R8 using the temporary ESPHome backup firmware.")
    parser.add_argument("--device", required=True, help="IP address or host name of mastertronic-backup")
    args = parser.parse_args()
    # Homebrew isolates ESPHome and its matching encrypted API client.
    try:
        import aioesphomeapi  # noqa: F401
        import yaml  # noqa: F401
    except ImportError:
        interpreter = Path("/opt/homebrew/opt/esphome/libexec/bin/python")
        if interpreter.exists() and not sys.flags.isolated:
            os.execv(interpreter, [str(interpreter), "-I", str(Path(__file__).resolve()), *sys.argv[1:]])
        parser.error("Use the ESPHome Python environment with aioesphomeapi and PyYAML.")
    logging.disable(logging.CRITICAL)
    print("Only for the STM32F030R8 with the Pi disconnected and the ROM bootloader active.")
    print("Isolate motors and pumps before proceeding. See docs/backup.md.")
    try:
        if input("Type READ to start the UART backup: ").strip() != "READ":
            return 1
        asyncio.run(connect(args.device))
    except (KeyboardInterrupt, EOFError):
        return 1
    except BackupError as exc:
        print(f"Stopped. {exc}", file=sys.stderr)
        return 1
    except Exception as exc:
        print(f"Stopped ({type(exc).__name__}). Check the address, reader firmware, connection and disk space.",
              file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
