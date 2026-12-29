# ECFlashProtocol — KB9012 on Linux

Experimental tools for the Samsung NP350V5C, Compal LA-8861P, ENE KB9012. One [A3 hardware case](lpc/a3/README.md) was verified after reboot. The [P06AAL EC image](firmware/README.md) is a vendor candidate, **not** a full-chip replacement. No system BIOS or laptop dumps are included. This is not a general Samsung flasher.

| Command | Run on | What it does |
| --- | --- | --- |
| `check` | Laptop | Reads DMI and PCI config only. No port access. |
| `info --lpc` | Laptop | Selects version registers and reads them twice. Does not enter flash mode. |
| `dump` | Separate programmer host | Makes a new 128 KiB backup from two equal external EDI reads. |
| `plan` | Either, offline | Lists changed 4 KiB blocks, ignored differences and SHA-256 values. |
| `flash` | Separate programmer host | Requests a body-only update via flashrom; verifies all 128 KiB. |
| `verify` | Either, offline | Compares a separate full readback to the expected merged image. |

**Experimental in-system mode:** see [the separate native LPC service tool](lpc/README.md). The original `kb9012-lpc` service CLI targets `C3:04`, not the tested A3. The separate `kb9012-diag` build only dumps P10AAL on `A3:04`. The A3 update engine is preserved separately with an offline test, not enabled as a generic writer. Even a dump stops the controller that manages power and cooling. The commands in the table above belong to the Python tool; its write path is still external only. Never substitute `flashrom -p internal`: that can target the system BIOS.

## Start on the laptop

Linux, Python 3.10+ standard library. No installation or kernel module required. Review the script before running it with privileges.

```sh
git clone https://github.com/MrArtemSid/ECFlashProtocol.git
cd ECFlashProtocol
sudo ./kb9012.py check
```

The initial allowlist is intentionally narrow: coreboot DMI `SAMSUNG` / `NP350V5C` / `NP350V5C`, HM76 `8086:1e59`, subsystem `144d:c0d8`, PCI I/O enabled and an exact `0x0004fd61` generic LPC decode at `00:1f.0`. No PCI registers are modified. A short PCI read usually means insufficient privileges. Other variants, including different stock DMI names, may be rejected.

Only after verifying the physical board, checking for competing index-port users and closing EC tools:

```sh
sudo ./kb9012.py info --lpc
```

This needs `/dev/port` access. It **writes address selectors** at `0xfd61` and `0xfd62`, then reads `0xfd63`. It never writes the data port. Advisory locking only coordinates cooperating processes, not the kernel, firmware or unrelated tools. A successful `check` is not proof of exclusive access or chip identity. Unexpected or unstable versions are rejected. Do not disable kernel security controls to make it work.

## External EDI workflow

Use a separate Linux host with `/usr/bin/flashrom` supporting `KB9012 (EDI)` (check `flashrom -L`). The CLI accepts `linux_spi:dev=/dev/spidevN.M[,spispeed=KHz]` and `ch341a_spi`. Accepting a name does not confirm electrical compatibility. Verify the adapter, pinout, EC marking, board revision, power arrangement and **logic levels** before connecting. Do not use 5 V signaling or combine supplies. This is the EC debug interface, not a clip on either BIOS chip. Keep the laptop off and isolated; even a read may reset the EC. Use only a trusted local directory, a single programmer and a single operator. Do not run any other programmer process concurrently.

The following example assumes a correctly wired EDI setup. The device node and speed are examples, not board defaults. Run with the minimum permissions required by the programmer.

```sh
P='linux_spi:dev=/dev/spidev0.0,spispeed=128'
./kb9012.py dump -p "$P" original.bin
./kb9012.py plan original.bin candidate.bin
```

Copy the original backup to independent storage and check its hash. Never use a partial file from a failed dump. Confirm you have a working independent recovery method. The tool rejects blank/low-diversity bodies and requires a **raw 131072-byte** candidate with the recovery marker `0x09` at offset `0x4005`. These are sanity checks, **not authentication or board matching**. Confirm the firmware source, exact board, revision and compatibility with the preserved areas yourself. A 6 MiB PCH backup, BIOS update EXE or arbitrary 128 KiB slice is not an EC image.

`plan` keeps the first 8 KiB and final 12 KiB from the backup. Only offsets `0x02000..0x1cfff` come from the candidate. A matching hash says nothing about whether the EC will boot. Stop on any unexplained difference. `--board` is the operator's physical identification, not auto-detection. The write command requires the **Target SHA256** from the reviewed plan, not the candidate hash:

```sh
./kb9012.py flash -p "$P" original.bin candidate.bin --board LA-8861P --confirm TARGET_SHA256
```

The tool checks the digest and makes two new full reads that must both match the saved backup. If unchanged, it skips the write. Otherwise it supplies a flashrom layout, leaves automatic verification enabled, and compares a new full read against the merged target. **Do not interrupt programming.** The CLI ignores SIGINT, SIGHUP and SIGTERM during the write and independent readback. This does not protect against a power loss, USB disconnect, SIGKILL or a system shutdown. On any failure, keep the target off, retain the original backup, inspect the connection and establish actual contents before attempting recovery. No automatic retry or rollback. For an extra check before boot:

```sh
./kb9012.py dump -p "$P" readback.bin
./kb9012.py verify original.bin candidate.bin readback.bin
```

## Evidence and tests

The P06AAL module names are misleading. `ECFlashProtocol` probes external SPI IDs; `OFBD` has a separate embedded-flash path. PE-relative offsets in the build examined:

- `OemSetupPage` `0x788` / `0x5ea8`: ten indexed reads from `0xfa97..0xfaa0`, numeric conversion and zero suffix handling. `K99_EC_Version` in a BIOS dump is historical, not a live reading.
- `OFBD` `0x46d4` / `0x528c`: full snapshot. `0x4758` / `0x4708`: 4 KiB comparisons, 128-byte pages, excluding the two outer ranges. This tool reproduces the intended **byte range**, not the vendor's page sequence.
- `BBEcReflash` `0x424`: recovery marker check; recovery can also modify the first 8 KiB. That mode is intentionally not implemented.
- [flashrom ENE definitions](https://github.com/flashrom/flashrom/blob/main/flashchips/ene.c) and [EDI driver](https://github.com/flashrom/flashrom/blob/main/edi.c).

Run `make test` without root (x86-64 Linux, Python 3.10+, C11 compiler, OpenSSL development headers). Use `python3 -m unittest -v test_kb9012` for the Python-only suite. The firmware integrity test checks the included candidate. Model and CLI tests use synthetic data. The integration test uses real flashrom with a file-backed `dummy` programmer (tested on 1.8.0, skipped if `/usr/bin/flashrom` is absent). That model has coarse erase geometry and may expand the layout to the full file. The tests verify layout arguments and final bytes, **not** physical erase boundaries, EDI signaling, hardware reliability or downgrade compatibility.
