import hashlib
import subprocess
import tempfile
import unittest
from pathlib import Path


class DiagnosticCLI(unittest.TestCase):
    def test_isolated_interface(self):
        with tempfile.TemporaryDirectory() as temp:
            tool = Path(temp) / "diag"
            subprocess.run(
                [
                    "cc",
                    "-std=c11",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-O2",
                    "-DDIAGNOSTIC_DUMP",
                    "lpc/linux.c",
                    "-lcrypto",
                    "-o",
                    tool,
                ],
                check=True,
            )
            for args in [
                ["flash", "LA-8861P", "--recovery-ready", "old", "new", "0" * 64],
                ["dump", "LA-8861P", "--recovery-ready", "path"],
                ["dump"],
                ["dump", "LA-8862P", "--recovery-ready", "--ac-only", "dest"],
            ]:
                p = subprocess.run([tool, *args], check=False, capture_output=True)
                self.assertEqual(p.returncode, 2)
            p = subprocess.run([tool, "check"], check=False, capture_output=True, text=True)
            self.assertIn("EC Diagnostics", p.stdout)
            self.assertIn(p.returncode, (0, 1))


class ServiceCLI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.tool = Path(cls.tmp.name) / "kb9012-lpc"
        subprocess.run(
            [
                "cc",
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-O2",
                "lpc/linux.c",
                "-lcrypto",
                "-o",
                cls.tool,
            ],
            check=True,
        )

    def test_refuse_before_io(self):
        # Never pass the physical board acknowledgement in this test.
        for args in [
            [],
            ["dump", "file"],
            ["flash", "old", "new"],
            ["dump", "LA-8862P", "--recovery-ready", "file"],
        ]:
            p = subprocess.run([self.tool, *args], check=False, capture_output=True)
            self.assertEqual(p.returncode, 2)

    def test_dump_missing_parent_refused_before_run(self):
        path = Path(self.tmp.name) / "missing" / "backup.bin"
        p = subprocess.run(
            [self.tool, "dump", "LA-8861P", "--recovery-ready", path],
            check=False,
            stdin=subprocess.DEVNULL,  # Service mode requires a TTY even if preflight regresses.
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("output path", p.stderr)
        self.assertEqual(p.stdout, "")

    def test_offline_hash_and_protected_edges(self):
        root = Path(self.tmp.name)
        old = bytearray(bytes(range(256)) * 512)
        old[0x4005] = 9
        candidate = bytearray(old)
        candidate[5] ^= 1
        candidate[0x7000] ^= 1
        candidate[-1] ^= 1
        (root / "old").write_bytes(old)
        (root / "new").write_bytes(candidate)
        target = old[:0x2000] + candidate[0x2000:0x1D000] + old[0x1D000:]
        cmd = [self.tool, "plan", root / "old", root / "new"]
        self.assertIn(hashlib.sha256(target).hexdigest(), subprocess.check_output(cmd, text=True))
        for bad in [candidate[:-1], candidate + b"X", bytes(len(old)), bytes(range(256)) * 512]:
            (root / "new").write_bytes(bad)
            self.assertNotEqual(subprocess.run(cmd, check=False, capture_output=True).returncode, 0)

    def test_wrong_confirmation(self):
        root = Path(self.tmp.name)
        data = bytearray(bytes(range(256)) * 512)
        data[0x4005] = 9
        f = root / "ec.bin"
        f.write_bytes(data)
        p = subprocess.run(
            [self.tool, "flash", "LA-8861P", "--recovery-ready", f, f, "0" * 64],
            check=False,
            capture_output=True,
            text=True,
        )
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("confirmation", p.stderr)

    def test_check_does_not_touch_ports(self):
        p = subprocess.run([self.tool, "check"], check=False, capture_output=True, text=True)
        self.assertIn(p.returncode, (0, 1))
        self.assertIn("Service boot:", p.stdout)
        self.assertIn("DMI/PCI:", p.stdout)
