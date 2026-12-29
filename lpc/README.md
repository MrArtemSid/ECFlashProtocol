# kb9012-lpc — experimental service-boot backend

**The C3:04 writer below is not hardware-validated.** For the distinct A3:04 diagnostic build and the tested one-off P10AAL → P06AAL transaction, see [A3 notes](a3/README.md). This is a separate, native Linux x86-64 executable for one coreboot configuration of the Samsung NP350V5C / Compal LA-8861P. It talks to the ENE KB9012 through the LPC index/data window; it does not call flashrom, modify PCI decode, unlock the PCH flash or replace the BIOS.

**Even `dump` resets the EC's 8051.** Charging, fans, keyboard, temperature supervision and power sequencing may stop. A hang, loss of power or incompatible firmware can leave the laptop unable to turn on. Do not attempt either hardware operation without a tested external EDI recovery setup, a verified original backup made independently and an operator at the machine. Keep off-board copies. Never rely on this tool as the only way to recover. It cannot provide atomic updates.

## Build and non-invasive checks

From the project root on Linux with a C11 compiler, make and OpenSSL development files:

```sh
make
make test
./kb9012-lpc check
```

`check` does not use I/O ports. It reports environment and DMI/PCI eligibility separately. On a normally booted laptop it should fail the service check; PCI may also be unreadable without root. A pass does not prove that the controller is accessible or that the image is compatible.

Offline, use **raw** 131072-byte files and verify their provenance. Both must have the observed `09` marker at `0x4005` and a nontrivial body. Neither is proof of board identity. A PCH dump, a random slice of a BIOS image, or another board's EC is not a suitable candidate. The tool does not authenticate firmware. Confirm revision, project, boot code, configuration and preserved-region compatibility yourself.

```sh
./kb9012.py plan original.bin candidate.bin
./kb9012-lpc plan original.bin candidate.bin
```

Compare the **Target SHA256** printed by both. The target uses the original's `[0,0x2000)` and `[0x1d000,0x20000)`, and only `[0x2000,0x1d000)` from the candidate. Verify any ignored differences. No full-chip erase or boot-block recovery mode is exposed.

## Required service environment

Use a temporary, offline maintenance system on removable media, not the daily OS. Build against that system's libraries. Include the binary, its runtime dependencies, `/bin/sh`, USB keyboard and storage support, and a writable persistent location for backups. Do not use the onboard keyboard. Maintain stable AC, a healthy charged battery and adequate independent cooling. Do not make the following options permanent: they disable normal power management and input devices and give direct console access.

- Boot directly to a local root `sh` as PID 1 with `acpi=off i8042.nokbd i8042.noaux` and either `rdinit=/bin/sh` for an initramfs or `init=/bin/sh` for a suitable root filesystem. Mount procfs, sysfs and devtmpfs. Run directly from that shell, with all three streams attached to the console. No SSH, pipes, background jobs, suspend, watchdog resets, EC polling or other port users. No service is installed.
- The CLI checks the boot arguments, parent, terminal, lack of ACPI sysfs and absence of active serio ports. A bare i8042 platform device may exist even with both ports disabled. These checks do not exclude SMM or every possible I/O race. The kernel must provide `/dev/port`, `ioperm` and sufficient memory-lock allowance; respect kernel security policy. Do not bypass missing prerequisites.
- Requires `coreboot`, exact NP350V5C DMI, HM76 and Samsung subsystem `144d:c0d8`, and the enabled `0xfd60/8` window. It takes an advisory lock, blocks catchable signals, locks memory and requests only `0xfd61..0xfd63`. The tool also checks hardware and EDI IDs `c3:04`, two identical `PnnAAL` version reads, the Compal mailbox signature, idle state, external power and EC gauge **50–100%**. The supply is sampled before stopping the 8051; it cannot be monitored reliably while stopped.

## Bench sequence

`--recovery-ready` is an explicit operator acknowledgement, **not** detection of a programmer. Never have an external programmer driving the target during an internal operation. Do not automate this sequence. Stop on any nonzero status.

1. Run `./kb9012-lpc check`. Do not proceed unless both lines say `OK` and the physical setup and recovery prerequisites above are satisfied.
2. For the first qualification, only run `./kb9012-lpc dump LA-8861P --recovery-ready /mnt/backup/lpc.bin` using a fresh path on persistent media. The file is created exclusively after the EC is released. Ensure the file was synced and compare it byte-for-byte with the independently verified off-board original. A mismatch, incomplete output or failure to resume is a stop condition. Check cooling, power and input operation before considering any write.
3. Review both offline plans. For an explicitly authorized bench update only, the syntax is `./kb9012-lpc flash LA-8861P --recovery-ready original.bin candidate.bin TARGET_SHA256`. The hash is mandatory. Two fresh, identical full snapshots must match the backup before any erase. Only differing 128-byte pages are erased and programmed. Each page is compared immediately; a fresh complete comparison covers both preserved ranges too. Identical images skip writes. Successful completion checks that reset is released and the vendor acknowledgement cleared. This does not prove the new firmware boots correctly.
4. No automatic reboot. Verify the running EC version and physical operation independently after a successful update. If anything fails, do not assume rebooting will fix it.

## Failure handling and limits

Mailbox and busy polls are bounded. The implementation uses the indexed mailbox path, not MMIO or raw PS/2 commands. It requires a restrictive assumed initial timing state for the alternate `FE9E.4` path. There is no force option. A comparison failure with healthy communication triggers **at most one** restore pass, only after two matching fresh snapshots, intact outer ranges and no differences on pages not yet attempted (including pages scheduled for a later write). This is not a guarantee of rollback.

`RESTORED` (11) is a failed update: original bytes were rewritten as needed and verified. `RECOVERY` (12) means the tool cannot prove a safe image or controller state. It deliberately avoids releasing reset into an unverified image; **the EC may remain stopped**. `HANDSHAKE` (4) or `RESUME` (13) can also leave the EC unresponsive. Never leave the machine powered unattended with uncertain cooling. Follow your physical bench recovery procedure, isolate power safely and use the external programmer to inspect contents before booting. Do not retry blindly. Power loss, SIGKILL, kernel failure, hardware watchdogs and SMM cannot be handled by the process.

## Evidence and verification scope

Derived from P06AAL OFBD SHA-256 `a31207426eacd26baa7f4675ba4207ead5eed8e7944a7cf75ee0ab28daf86cbb`. PE RVAs: `0x4ee0` enter/exit; `0x592c` indexed mailbox; `0x6d69` AC and charge; `0x528c` read; `0x5040` erase; `0x5130` latch/program. The vendor also has a mapped mailbox path. The C3:04 path remains unverified. Its alternate timing assumptions do not describe the banked A3 interface. The vendor updates in 4 KiB groups; this tool narrows operations to differing 128-byte pages. It never uses the wider PEI recovery range.

`make test` runs the production engine against a C register model, including both timing branches, address boundaries, a complete body change, fault injection, verification and rollback. The model contains no real port instructions. The Python tests compile the CLI and check offline hashing, validation and refusal paths. A virtual machine can check the service shell but is not a KB9012 emulator. No hardware success is implied.
