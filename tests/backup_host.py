"""Use the C++ UART fixture as the API data source. No network or board."""

import asyncio
import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
module = runpy.run_path(str(ROOT / "tools" / "backup_mcu.py"))
BackupError = module["BackupError"]
backup = module["backup"]


class HostTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture = subprocess.check_output([ROOT / "build" / "backup-test"], text=True).splitlines()
        if len(cls.fixture) != 130:
            raise RuntimeError("Unexpected number of fixture blocks")

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.out = Path(self.tmp.name)
        self.pages = self.fixture.copy()
        self.requested = []
        self.messages = []
        self.mutate = lambda data: data

    async def call(self, ticket, part):
        self.requested.append(part)
        response = dict(ticket=ticket, part=part, pid=0x440, status="ready", data=self.pages[part])
        if self.requested == [0]:
            return dict(ticket=ticket, part=part, pid=0, status="waiting")
        return self.mutate(response)

    def collect(self):
        return asyncio.run(backup(self.call, self.out, self.messages.append))

    def test_roundtrip(self):
        path = self.collect()
        self.assertEqual(self.requested, [0] + list(range(130)))
        flash = (path / "main-flash.bin").read_bytes()
        self.assertEqual(len(flash), 65536)
        self.assertEqual(flash, bytes.fromhex("".join(self.pages[:64])))
        self.assertEqual((path / "page63.bin").read_bytes(), flash[0xFC00:])
        meta = json.loads((path / "manifest.json").read_text())
        self.assertEqual(meta["sha256"], hashlib.sha256(flash).hexdigest())
        self.assertEqual(meta["option_bytes"]["rdp"], "level_0")
        self.assertTrue(meta["vectors_plausible"])
        self.assertFalse(meta["matches_fw01_04_14_prefix"])
        self.assertEqual(path.stat().st_mode & 0o077, 0)
        self.assertFalse(any(self.pages[0] in line for line in self.messages))

    def test_mismatch_in_last_page(self):
        self.pages[127] = "ff" * 1024
        with self.assertRaisesRegex(BackupError, "0800FC00"):
            self.collect()
        self.assertFalse(list(self.out.iterdir()))

    def test_protected(self):
        self.mutate = lambda r: dict(r, status="read_double_nack")
        with self.assertRaisesRegex(BackupError, "Two NACKs"):
            self.collect()
        self.assertEqual(self.requested, [0, 0])
        self.assertFalse(list(self.out.iterdir()))

    def test_option_failure_preserves_flash(self):
        self.mutate = lambda r: dict(r, status="nack") if r["part"] == 128 else r
        path = self.collect()
        self.assertEqual((path / "main-flash.bin").stat().st_size, 65536)
        self.assertEqual(json.loads((path / "manifest.json").read_text())["option_bytes"], "unavailable")
        self.assertNotIn(129, self.requested)

    def test_bad_reply(self):
        for field in ({"ticket": 0}, {"part": 24}, {"pid": 0x441}, {"data": "aa"}):
            with self.subTest(field=field):
                self.mutate = lambda r: dict(r, **field)
                with self.assertRaises(BackupError):
                    self.collect()
                self.assertFalse(list(self.out.iterdir()))


if __name__ == "__main__":
    unittest.main()
