"""Exercise the actual Python transfer against the native PI state machine, offline."""
import asyncio
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import mastertronic_pi_flash as tool


async def test(folder, sim):
    backup = folder / "firmware/backups/fixture"
    backup.mkdir(parents=True)
    flash = b"\x33" * 65536
    (backup / "main-flash.bin").write_bytes(flash)
    (backup / "page63.bin").write_bytes(flash[-1024:])
    (backup / "manifest.json").write_text(json.dumps({
        "sha256": tool.sha(flash), "page63_sha256": tool.sha(flash[-1024:]),
        "matching_passes": 2, "product_id": "0x0440",
        "option_bytes": {"hex": "aa55" + "ff00" * 7, "matching_passes": 2, "rdp": "level_0"}
    }))
    image = folder / "mock.bin"
    image.write_bytes(struct.pack("<II", 0x20002000, 0x080000c1) + b"\x42" * 6608)
    calls = []
    erases = []

    async def call(ticket, op, pos, data):
        if op == "chunk":
            assert 0 < len(data) <= 256
        calls.append(op)
        print(ticket, op, pos, data or "-", file=sim.stdin, flush=True)
        status, owner, offset, current, tail, target, locked, erase = sim.stdout.readline().split()
        erases.append(int(erase))
        return dict(ticket=int(owner), status=status, offset=int(offset), current=current, tail=tail,
                    target=target, locked=locked == "1")

    args = SimpleNamespace(backup=None, current=None, write=None, status=False)
    await tool.run(call, args, root=folder)
    assert calls == ["status"] and erases == [0]
    args.write = image
    try:
        await tool.run(call, args, lambda _: "wrong", folder)
        raise AssertionError("Bad confirmation accepted")
    except tool.Stop as e:
        assert "Cancelled" in str(e)
    assert set(calls) == {"status"} and not any(erases)
    (backup / "page63.bin").write_bytes(b"bad")
    try:
        await tool.run(call, args, lambda _: "wrong", folder)
        raise AssertionError("Bad backup accepted")
    except tool.Stop as e:
        assert "backup" in str(e)
    (backup / "page63.bin").write_bytes(flash[-1024:])
    digest = tool.image_digest(image.read_bytes())
    await tool.run(call, args, lambda _: "WRITE " + digest[:8], folder)
    assert calls.count("commit") == 1 and calls.count("chunk") == 52 and erases[-1] == 28
    await tool.run(call, args, lambda _: "unexpected", folder)
    assert calls.count("commit") == 1
    print("Offline end-to-end transfer passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp, subprocess.Popen(
        [ROOT / "build/mastertronic-pi/test-flash", "--simulate"], text=True,
        stdin=subprocess.PIPE, stdout=subprocess.PIPE,
    ) as process:
        try:
            asyncio.run(test(Path(tmp), process))
        finally:
            process.stdin.close()
            assert process.wait(timeout=5) == 0
