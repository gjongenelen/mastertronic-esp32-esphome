#!/usr/bin/env python3
"""Stage and verify a local F030R8 application via the encrypted ESPHome API."""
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
import time

ROOT = Path(__file__).resolve().parents[1]
LIMIT = 28 * 1024
# ESPHome copies string arguments along the API response path. Keep each
# hex payload small while the board image is staged in ESP32 memory.
CHUNK = 128
BASE = 0x08000000
ACTIVE = {"entering", "checking", "rechecking", "prepared", "writing", "body", "vector", "verifying"}


class Stop(Exception):
    """Stop without sending another programming command."""


def sha(data):
    return hashlib.sha256(data).hexdigest()


def image_digest(data):
    if not 256 <= len(data) <= LIMIT:
        raise Stop("Expected a raw STM32 application from 256 to 28672 bytes.")
    sp, pc = struct.unpack_from("<II", data)
    if not (0x20000000 < sp <= 0x20002000 and sp % 8 == 0 and pc & 1 and
            BASE + 0xC0 <= pc < BASE + len(data)):
        raise Stop("Invalid F030R8 application vectors. Check the image and link address.")
    return sha(data.ljust(LIMIT, b"\xff"))


def backup_matches(folder, tail):
    """Only trust a matching two-pass backup, including calibration and option bytes."""
    try:
        meta = json.loads((folder / "manifest.json").read_text())
        full = (folder / "main-flash.bin").read_bytes()
        opts = meta["option_bytes"]
        if (len(full) == 65536 and sha(full) == meta["sha256"]
                and meta["matching_passes"] == 2 and meta["product_id"] == "0x0440"
                and full[-1024:] == (folder / "page63.bin").read_bytes()
                and sha(full[-1024:]) == meta["page63_sha256"] and sha(full[LIMIT:]) == tail
                and opts["matching_passes"] == 2 and opts["rdp"] == "level_0"
                and bytes.fromhex(opts["hex"]) == b"\xaa\x55" + b"\xff\x00" * 7):
            return sha(full[:LIMIT])
    except (OSError, KeyError, ValueError, TypeError):
        pass
    return None


def identify(reply, backup=None, current=None, root=ROOT):
    folders = [backup] if backup else (root / "firmware/backups").glob("*/")
    originals = {d for folder in folders if (d := backup_matches(folder, reply["tail"]))}
    if not originals:
        raise Stop("No matching verified backup. Supply --backup DIR with the original two-pass backup.")
    observed = reply["current"]
    if current:
        if image_digest(current.read_bytes()) != observed:
            raise Stop("--current does not match the mainboard.")
        return "supplied current image"
    if observed in originals:
        return "original backup"
    for path in (root / "build/versions").glob("*.bin"):
        raw = path.read_bytes()
        if sha(raw) != path.stem:
            continue
        try:
            if image_digest(raw) == observed:
                return "local build " + path.stem[:12]
        except Stop:
            continue
    return None


async def run(call, args, confirm=input, root=ROOT):
    ticket = secrets.randbelow(0x7ffffffe) + 1

    async def request(op="status", pos=0, data=""):
        r = await call(ticket, op, pos, data)
        if (not isinstance(r, dict) or r.get("ticket") != ticket or
                not {"status", "offset", "current", "target", "tail", "locked"} <= r.keys()):
            raise Stop("Unexpected PI API reply.")
        return r

    async def wait(r):
        deadline = time.monotonic() + 180
        last = None
        while r["status"] in ACTIVE:
            progress = r["status"], r["offset"] // 8192
            if progress != last:
                print(f'{r["status"]}  {r["offset"] // 1024} KiB', flush=True)
                last = progress
            if time.monotonic() > deadline:
                raise Stop("Wait timed out. Use --status before taking further action.")
            await asyncio.sleep(.35)
            r = await request()
        return r

    r = await request()
    if args.status:
        print(f'{r["status"]}  offset={r["offset"]}  recovery_lock={r["locked"]}')
        if "reset_reason" in r:
            print(f'ESP32 reset_reason={r["reset_reason"]}  free_heap={r["free_heap"]}  stack_margin={r["stack_margin"]}')
        return
    if r["status"] in ACTIVE - {"checking", "entering"} or r["status"] == "uploading":
        raise Stop("Another operation is in progress. Observe it with --status.")
    r = await wait(r)
    if r["status"] not in ("ready", "verified"):
        raise Stop(f'MCU state: {r["status"]}. Check Bootloader Enabled and the wiring.')
    digest, tail = r["current"], r["tail"]
    print(f"STM32 ROM responded. Application region SHA-256 {digest}")
    known = identify(r, args.backup, args.current, root)
    print("Matching backup and preserved area. Current image:", known or "unrecognized")
    if not args.write:
        print("Read-only check complete. No write requested.")
        return
    data = args.write.read_bytes()
    target = image_digest(data)
    if target == digest:
        print("The requested application is already present. No write needed.")
        return
    if r["status"] == "verified":
        raise Stop("This session is complete. Start a fresh ROM session for another update.")
    if not known and not r["locked"]:
        raise Stop("Unrecognized application. Supply its exact previous binary with --current FILE.")
    print(f"File {args.write} ({len(data)} bytes), SHA-256 {sha(data)}")
    print("Disconnect loads and isolate the aquarium. Keep both controllers powered.")
    print("Only application pages 0–27 will be replaced. Do not start ESP OTA or reset either board.")
    if r["locked"]:
        print("Interrupted write. Recovery requires the same target image.")
    phrase = ("RECOVER " if r["locked"] else "WRITE ") + target[:8]
    if (await asyncio.to_thread(confirm, f"Type {phrase} to continue: ")).strip() != phrase:
        raise Stop("Cancelled before staging.")
    r = await request("begin", len(data), digest + tail + target)
    if r["status"] != "uploading" or r["target"] != target or r["offset"] != 0:
        raise Stop(f'Staging refused: {r["status"]}')
    for pos in range(0, len(data), CHUNK):
        if pos % 1024 == 0:
            print(f"Staging in ESP32 RAM  {pos}/{len(data)} bytes", flush=True)
        chunk = data[pos:pos+CHUNK]
        r = await request("chunk", pos, chunk.hex())
        if r["status"] != "uploading" or r["offset"] != pos + len(chunk) or r["target"] != target:
            raise Stop(f'Upload stopped: {r["status"]}')
    print("Staged. Rechecking board before erase.", flush=True)
    r = await wait(await request("commit", len(data), target))
    if (r["status"] != "verified" or r["current"] != target or r["target"] != target
            or r["tail"] != tail or r["locked"]):
        raise Stop(f'Verification incomplete: {r["status"]}. Keep Bootloader Enabled on.')
    print("Verified all 64 KiB and option bytes. Turn Bootloader Enabled off to start the application.")


async def connect(args):
    import yaml
    from aioesphomeapi import APIClient

    key = yaml.safe_load(args.secrets.read_text())["api_encryption_key"]
    if not key:
        raise Stop("Missing ESPHome API encryption key.")
    client = APIClient(args.device, 6053, None, noise_psk=key, expected_name="mastertronic-monitor",
                       client_info="Mastertronic PI updater")
    await client.connect(login=True, log_errors=False)
    try:
        _, services = await client.list_entities_services()
        service = next((s for s in services if s.name == "pi_firmware"), None)
        if not service or [a.name for a in service.args] != ["ticket", "operation", "offset", "data"]:
            raise Stop("This ESP does not expose the expected PI firmware action.")

        async def call(ticket, operation, offset, data):
            response = await client.execute_service(
                service, dict(ticket=ticket, operation=operation, offset=offset, data=data),
                return_response=True, timeout=8)
            if response is None or not response.success:
                raise Stop("No confirmed ESPHome response.")
            return json.loads(response.response_data)
        await run(call, args)
    finally:
        await client.disconnect()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", required=True, help="ESP32 IP or hostname")
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--check", action="store_true", help="read-only preflight (default)")
    modes.add_argument("--status", action="store_true", help="observe an ongoing session")
    modes.add_argument("--write", type=Path, metavar="FILE", help="stage a raw MCU .bin after confirmation")
    parser.add_argument("--current", type=Path, help="optional exact binary already on the board")
    parser.add_argument("--backup", type=Path, help="original verified backup directory")
    parser.add_argument("--secrets", type=Path, default=ROOT / "esphome/secrets.yaml")
    args = parser.parse_args()
    try:
        import yaml, aioesphomeapi  # noqa: F401
    except ImportError:
        py = Path("/opt/homebrew/opt/esphome/libexec/bin/python")
        if py.exists() and not sys.flags.isolated:
            os.execv(py, [str(py), "-I", str(Path(__file__).resolve()), *sys.argv[1:]])
        parser.error("Use the ESPHome Python environment with aioesphomeapi and PyYAML.")
    logging.disable(logging.CRITICAL)
    try:
        asyncio.run(connect(args))
        return 0
    except Stop as exc:
        print(exc, file=sys.stderr)
    except (Exception, KeyboardInterrupt) as exc:
        print(f"Stopped ({type(exc).__name__}).", file=sys.stderr)
    if args.write:
        print("Do not reset during a write. Check --status first.", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
