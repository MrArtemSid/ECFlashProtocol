#!/usr/bin/python3 -I
"""Linux diagnostics and external EDI updates for Samsung NP350V5C / LA-8861P."""

import argparse
import fcntl
import hashlib
import os
import re
import signal
import struct
import subprocess
import sys
import tempfile
from pathlib import Path


def require(ok, message):
    if not ok:
        raise ValueError(message)


def platform_check(sysfs=Path("/sys")):
    dmi = sysfs / "class/dmi/id"
    identity = tuple(
        (dmi / key).read_text().strip() for key in ("sys_vendor", "product_name", "board_name")
    )
    require(identity == ("SAMSUNG", "NP350V5C", "NP350V5C"), f"Unsupported DMI: {identity!r}")
    with (sysfs / "bus/pci/devices/0000:00:1f.0/config").open("rb", buffering=0) as cfg:
        data = cfg.read(0x94)
    require(len(data) == 0x94, "Short PCI config read; run check as root")
    require(
        struct.unpack_from("<HH", data) == (0x8086, 0x1E59)
        and struct.unpack_from("<HH", data, 0x2C) == (0x144D, 0xC0D8),
        "Unexpected LPC bridge or subsystem",
    )
    require(data[4] & 1, "PCI I/O disabled")
    windows = struct.unpack_from("<4I", data, 0x84)
    require(
        windows.count(0x0004FD61) == 1,
        "Expected one active 0xfd60/8 LPC window; refusing to reconfigure PCI",
    )
    return windows.index(0x0004FD61) + 1


def version(read):
    def sample():
        return bytes(read(i) for i in range(0xFA97, 0xFAA1))

    raw = sample()
    require(raw == sample(), "Unstable EC version reads")
    # OemSetupPage converts numerical fields before dropping a zero suffix.
    fields = raw[:6] if raw[6:] == bytes(4) else raw
    text = bytes(x + 0x30 if x <= 0x10 else x for x in fields)
    require(
        re.fullmatch(rb"[PE][0-9]{2}[A-Z]{3}([ ._-][A-Za-z0-9]{3})?", text),
        f"Unrecognized EC version: {raw.hex()}",
    )
    if text[7:] == b"000":
        text = text[:6]
    return text.decode("ascii")


def indexed_read(fd, address):
    # Never write the data port or select the flash controller.
    require(0xFA97 <= address <= 0xFAA0, "Outside the version window")
    require(os.pwrite(fd, address.to_bytes(2, "big"), 0xFD61) == 2, "Short index write")
    result = os.pread(fd, 1, 0xFD63)
    require(len(result) == 1, "Short data read")
    return result[0]


def info():
    with open("/dev/port", "r+b", buffering=0) as port:
        fcntl.flock(port, fcntl.LOCK_EX | fcntl.LOCK_NB)
        print("EC version:", version(lambda address: indexed_read(port.fileno(), address)))


SIZE = 0x20000
START, END = 0x2000, 0x1D000  # half-open OFBD update range
BLOCK = 4096


def digest(data):
    return hashlib.sha256(data).hexdigest()


def validate(data, candidate=False):
    require(len(data) == SIZE, "Expected exactly 131072 bytes (raw EC, not BIOS)")
    require(len(set(data[START:END])) >= 16, "Blank or suspicious EC body")
    if candidate:
        require(data[0x4005] == 9, "KB9012 recovery marker missing at 0x4005")
    return data


def load(path, candidate=False):
    with path.open("rb") as stream:
        return validate(stream.read(SIZE + 1), candidate)


def save(path, data):
    # Exclusive creation; a failed write may leave an incomplete file, never reuse it.
    fd = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    with os.fdopen(fd, "wb") as stream:
        require(stream.write(data) == len(data), "Short file write")
        stream.flush()
        os.fsync(stream.fileno())
    require(load(path) == data, "Saved file failed verification")


def merge(old, new):
    return old[:START] + new[START:END] + old[END:]


def blocks(old, target):
    return [i for i in range(START, END, BLOCK) if old[i : i + BLOCK] != target[i : i + BLOCK]]


class EDI:
    """Use flashrom for EC identification, EDI transport and page handling."""

    def __init__(self, programmer):
        require(
            re.fullmatch(
                r"ch341a_spi|linux_spi:dev=/dev/spidev[0-9]+[.][0-9]+"
                r"(,spispeed=[1-9][0-9]*)?",
                programmer,
            ),
            "Use an external ch341a_spi or linux_spi:dev=/dev/spidevN.M programmer",
        )
        self.command = ["/usr/bin/flashrom", "-p", programmer, "-c", "KB9012 (EDI)"]

    def read(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "read.bin"
            subprocess.run([*self.command, "-r", path], check=True)
            return load(path)

    def write(self, target):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "target.bin"
            layout = Path(folder) / "layout"
            layout.write_text(f"{START:08x}:{END - 1:08x} body\n", encoding="ascii")
            save(path, target)
            subprocess.run([*self.command, "-l", layout, "-i", "body", "-w", path], check=True)


def stable_read(device):
    first = device.read()
    require(first == device.read(), "unstable EC reads; check power, wiring and contact")
    return first


def flash(device, backup, candidate, confirmation):
    target = merge(backup, candidate)
    require(confirmation == digest(target), "Wrong confirmation: use target SHA-256 from plan")
    require(stable_read(device) == backup, "Current EC does not match backup")
    if backup == target:
        print("Already matches; no write")
        return
    print("Writing EC body; keep power and programmer connected.", flush=True)
    # flashrom inherits SIG_IGN; keep both processes protected through readback.
    previous = {}
    try:
        for sig in (signal.SIGINT, signal.SIGHUP, signal.SIGTERM):
            previous[sig] = signal.signal(sig, signal.SIG_IGN)
        device.write(target)
        require(device.read() == target, "Full readback mismatch! Do not boot; retain backup")
    finally:
        for sig, handler in previous.items():
            signal.signal(sig, handler)
    print("Full readback verified:", digest(target))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("check", help="check DMI and PCI decode only")
    probe = commands.add_parser("info", help="read live version via LPC", allow_abbrev=False)
    probe.add_argument(
        "--lpc", action="store_true", required=True, help="allow index writes to 0xfd61 and 0xfd62"
    )
    dump = commands.add_parser("dump", help="double-read external EC into a new file")
    dump.add_argument("output", type=Path)
    plan = commands.add_parser("plan", help="offline: preview changed blocks and target hash")
    verify = commands.add_parser("verify", help="offline: check a full readback")
    update = commands.add_parser("flash", help="write via external EDI only", allow_abbrev=False)
    for sub in (plan, verify, update):
        sub.add_argument("backup", type=Path)
        sub.add_argument("candidate", type=Path)
    verify.add_argument("readback", type=Path)
    for sub in (dump, update):
        sub.add_argument("-p", "--programmer", required=True, help="external flashrom programmer")
    update.add_argument("--board", required=True, choices=["LA-8861P"])
    update.add_argument("--confirm", required=True, metavar="TARGET_SHA256")
    args = parser.parse_args(argv)
    if args.action in ("check", "info"):
        print(f"NP350V5C / HM76: GEN{platform_check()}_DEC maps 0xfd60-0xfd67")
        if args.action == "info":
            info()
        return
    if args.action != "dump":
        backup = load(args.backup)
        candidate = load(args.candidate, candidate=True)
        target = merge(backup, candidate)
        if args.action == "plan":
            changed = blocks(backup, target)
            print("Backup SHA256:", digest(backup))
            print("Candidate SHA256:", digest(candidate))
            print(
                "Ignored bytes differing outside body:",
                sum(x != y for x, y in zip(target, candidate)),
            )
            print("Changed 4 KiB blocks:", len(changed), *(f"0x{i:05x}" for i in changed))
            print("Target SHA256:", digest(target))
            return
        if args.action == "verify":
            require(load(args.readback) == target, "Full readback mismatch")
            print("Full readback verified:", digest(target))
            return
    device = EDI(args.programmer)
    # Hold a single advisory lock across the entire multi-process transaction.
    with open("/usr/bin/flashrom", "rb") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if args.action == "dump":
            require(not os.path.lexists(args.output), "Output already exists")
            data = stable_read(device)
            save(args.output, data)
            print("Two identical reads. Backup SHA256:", digest(data))
        elif args.action == "flash":
            flash(device, backup, candidate, args.confirm)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError, KeyboardInterrupt) as exc:
        print(f"Error: {exc or 'interrupted'}", file=sys.stderr)
        if sys.argv[1:2] == ["flash"]:
            print(
                "If writing began, do not boot until a full readback is verified.", file=sys.stderr
            )
        sys.exit(1)
