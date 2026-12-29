import tempfile
import unittest
from pathlib import Path


class BoardTests(unittest.TestCase):
    def test_platform(self):
        import kb9012 as ec

        with tempfile.TemporaryDirectory() as root:
            sysfs = Path(root)
            pci = sysfs / "bus/pci/devices/0000:00:1f.0"
            dmi = sysfs / "class/dmi/id"
            pci.mkdir(parents=True)
            dmi.mkdir(parents=True)
            for k, v in [
                ("sys_vendor", "SAMSUNG"),
                ("product_name", "NP350V5C"),
                ("board_name", "NP350V5C"),
            ]:
                (dmi / k).write_text(v + "\n")
            conf = bytearray(256)
            conf[0:4] = bytes.fromhex("8680591e")
            conf[4] = 1
            conf[0x2C:0x30] = bytes.fromhex("4d14d8c0")
            conf[0x88:0x8C] = bytes.fromhex("61fd0400")
            path = pci / "config"
            path.write_bytes(conf)
            self.assertEqual(ec.platform_check(sysfs), 2)
            for i in [0, 2, 4, 0x2E, 0x88, 0x89, 0x8A]:
                bad = conf.copy()
                bad[i] ^= 1
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    ec.platform_check(sysfs)
            path.write_bytes(conf[:64])
            with self.assertRaisesRegex(ValueError, "root"):
                ec.platform_check(sysfs)
            path.write_bytes(conf)
            (dmi / "product_name").write_text("NP350E5C")
            with self.assertRaises(ValueError):
                ec.platform_check(sysfs)

    def test_version(self):
        import kb9012 as ec

        reads = []
        data = b"P\x01\x00AAL.000"

        def read(index):
            reads.append(index)
            return data[index - 0xFA97]

        self.assertEqual(ec.version(read), "P10AAL")
        self.assertEqual(reads, list(range(0xFA97, 0xFAA1)) * 2)
        for raw in [bytes(20), b"P10AAL.000P06AAL.000", b"P06AAL.00\x1b" * 2]:
            stream = iter(raw)
            with self.assertRaises(ValueError):
                ec.version(lambda _, s=stream: next(s))

    def test_version_zero_suffix(self):
        import kb9012 as ec

        for raw in (b"P06AAL\xff000", b"P06AAL\x00000", b"P06AAL0000"):
            with self.subTest(raw=raw), self.assertRaisesRegex(ValueError, "Unrecognized"):
                ec.version(lambda i, data=raw: data[i - 0xFA97])
        for raw in (b"P06AAL" + bytes(4), b"P06AAL." + bytes(3)):
            self.assertEqual(ec.version(lambda i, data=raw: data[i - 0xFA97]), "P06AAL")

    def test_selectors(self):
        import kb9012 as ec

        with tempfile.TemporaryFile() as port:
            port.seek(0xFD63)
            port.write(b"P")
            port.flush()
            self.assertEqual(ec.indexed_read(port.fileno(), 0xFA97), ord("P"))
            port.seek(0xFD61)
            self.assertEqual(port.read(), bytes.fromhex("fa9750"))
            with self.assertRaises(ValueError):
                ec.indexed_read(port.fileno(), 0xFEAC)


class ImageTests(unittest.TestCase):
    def test_merge(self):
        import kb9012 as ec

        old = bytes(range(256)) * 512
        new = bytearray(old)
        new[0x1FFF:0x2001] = b"xy"
        new[0x1CFFF:0x1D001] = b"yz"
        target = ec.merge(old, bytes(new))
        self.assertEqual(target, old[:0x2000] + new[0x2000:0x1D000] + old[0x1D000:])
        self.assertEqual(ec.blocks(old, target), [0x2000, 0x1C000])
        self.assertEqual(ec.blocks(old, old), [])

    def test_bad_image(self):
        import kb9012 as ec

        for bad in (
            b"",
            bytes(131072),
            b"X" * 131072,
            bytes(6291456),
            bytes(0x20001),
            bytes(0x4005) + b"\x09" + bytes(0x1BFFA),
            bytes(range(256)) * 512 + b"X",
        ):
            with self.assertRaises(ValueError):
                ec.validate(bad)
        with self.assertRaises(ValueError):
            ec.validate(bytes(range(256)) * 512, candidate=True)


class WorkflowTests(unittest.TestCase):
    def setUp(self):
        import kb9012 as ec

        self.ec = ec
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        self.old = bytearray(bytes(range(256)) * 512)
        self.old[0x4005] = 9
        self.old = bytes(self.old)
        data = bytearray(self.old)
        for off in (0x123, 0x2000, 0x1CFFF, 0x1D080):
            data[off] ^= 0x22
        self.new = bytes(data)
        self.target = self.ec.merge(self.old, self.new)
        self.chip = self.root / "chip"
        self.chip.write_bytes(self.old)
        self.backup = self.root / "backup"
        self.candidate = self.root / "candidate"
        self.candidate.write_bytes(self.new)

    def test_external_only(self):
        for bad in [
            "internal",
            "internal:laptop=force_I_want_a_brick",
            "dummy",
            "linux_spi:dev=/dev/port",
            "-E",
            "ch341a_spi:foo",
        ]:
            with self.assertRaises(ValueError):
                self.ec.EDI(bad)
        transport = self.ec.EDI("linux_spi:dev=/dev/spidev0.0,spispeed=128")
        self.assertIn("KB9012 (EDI)", transport.command)

    def test_no_overwrite(self):
        self.ec.save(self.backup, self.old)
        with self.assertRaises(FileExistsError):
            self.ec.save(self.backup, self.new)
        self.assertEqual(self.backup.read_bytes(), self.old)

    def test_flash_guards(self):
        from unittest.mock import Mock

        device = Mock()
        for first, second, expected, message in [
            (self.old, self.new, self.target, "unstable"),
            (self.new, self.new, self.target, "backup"),
            (self.old, self.old, self.new, "confirmation"),
        ]:
            device.read.side_effect = [first, second]
            with self.assertRaisesRegex(ValueError, message):
                self.ec.flash(device, self.old, self.new, self.ec.digest(expected))
            device.write.assert_not_called()
        device.read.side_effect = [self.old, self.old, self.new]
        with self.assertRaisesRegex(ValueError, "readback"):
            self.ec.flash(device, self.old, self.new, self.ec.digest(self.target))
        device.write.assert_called_once_with(self.target)

    def test_flash_signal_protection(self):
        import signal
        from unittest.mock import Mock

        signals = (signal.SIGINT, signal.SIGHUP, signal.SIGTERM)

        def handlers():
            return tuple(signal.getsignal(sig) for sig in signals)

        original = handlers()
        for sig, handler in zip(signals, original):
            self.addCleanup(signal.signal, sig, handler)
        ignored = (signal.SIG_IGN,) * len(signals)
        observed = []
        device = Mock()
        device.write.side_effect = lambda target: observed.append(("write", handlers()))

        def read():
            observed.append(("read", handlers()))
            return next(images)

        device.read.side_effect = read
        images = iter((self.old, self.old, self.target))
        self.ec.flash(device, self.old, self.new, self.ec.digest(self.target))
        self.assertEqual(handlers(), original)
        self.assertEqual(
            observed,
            [("read", original), ("read", original), ("write", ignored), ("read", ignored)],
        )
        images = iter((self.old, self.old, self.new))
        with self.assertRaisesRegex(ValueError, "readback"):
            self.ec.flash(device, self.old, self.new, self.ec.digest(self.target))
        self.assertEqual(handlers(), original)

    def test_no_changes(self):
        from unittest.mock import Mock

        device = Mock()
        device.read.return_value = self.old
        self.ec.flash(device, self.old, self.old, self.ec.digest(self.old))
        device.write.assert_not_called()

    @unittest.skipUnless(Path("/usr/bin/flashrom").is_file(), "needs flashrom dummy")
    def test_real_flashrom_dummy(self):
        # Only the test can substitute a file-backed flashrom programmer.
        from unittest.mock import patch

        device = self.ec.EDI("ch341a_spi")
        device.command = [
            "/usr/bin/flashrom",
            "-p",
            f"dummy:emulate=VARIABLE_SIZE,size=131072,erase_to_zero=yes,image={self.chip}",
            "-c",
            "Opaque flash chip",
        ]
        with patch.object(self.ec, "EDI", return_value=device):
            opts = ["-p", "ch341a_spi"]
            self.ec.main(["dump", *opts, str(self.backup)])
            self.assertEqual(self.backup.read_bytes(), self.old)
            self.ec.main(
                [
                    "flash",
                    *opts,
                    str(self.backup),
                    str(self.candidate),
                    "--confirm",
                    self.ec.digest(self.target),
                    "--board",
                    "LA-8861P",
                ]
            )
            self.assertEqual(self.chip.read_bytes(), self.target)
            self.assertEqual(self.backup.read_bytes(), self.old)

    def test_plan_and_verify(self):
        from contextlib import redirect_stdout
        from io import StringIO

        output = StringIO()
        with redirect_stdout(output):
            self.ec.main(["plan", str(self.chip), str(self.candidate)])
        self.assertIn(self.ec.digest(self.target), output.getvalue())
        self.assertIn("0x02000", output.getvalue())
        self.assertNotIn("0x1d000", output.getvalue())
        self.backup.write_bytes(self.target)
        self.ec.main(["verify", str(self.chip), str(self.candidate), str(self.backup)])
        self.backup.write_bytes(self.new)
        with self.assertRaises(ValueError):
            self.ec.main(["verify", str(self.chip), str(self.candidate), str(self.backup)])

    def test_no_accidental_io(self):
        from contextlib import redirect_stderr
        from io import StringIO
        from unittest.mock import patch

        with (
            patch.object(self.ec, "info") as info,
            patch.object(self.ec, "EDI") as edi,
            redirect_stderr(StringIO()),
        ):
            for args in [
                ["info"],
                ["flash", "backup", "candidate"],
                ["dump", "file"],
                ["flash", "-p", "ch341a_spi", "a", "b", "--confirm", "0" * 64],
            ]:
                with self.assertRaises(SystemExit):
                    self.ec.main(args)
            info.assert_not_called()
            edi.assert_not_called()

    def test_exact_layout_and_no_force(self):
        from unittest.mock import patch

        def observe(cmd, *, check):
            self.assertTrue(check)
            self.assertEqual(
                cmd[:5], ["/usr/bin/flashrom", "-p", "ch341a_spi", "-c", "KB9012 (EDI)"]
            )
            self.assertEqual(cmd[5], "-l")
            self.assertEqual(cmd[6].read_text(), "00002000:0001cfff body\n")
            self.assertEqual(cmd[7:-1], ["-i", "body", "-w"])
            self.assertEqual(cmd[-1].read_bytes(), self.target)

        with patch.object(self.ec.subprocess, "run", side_effect=observe) as call:
            self.ec.EDI("ch341a_spi").write(self.target)
            call.assert_called_once()

    def test_no_io_on_wrong_platform(self):
        from unittest.mock import patch

        with (
            patch.object(self.ec, "platform_check", side_effect=ValueError),
            patch.object(self.ec, "info") as info,
        ):
            with self.assertRaises(ValueError):
                self.ec.main(["info", "--lpc"])
            info.assert_not_called()
