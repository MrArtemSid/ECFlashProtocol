# KB9012QF-A3: one verified NP350V5C case

**Scope:** Compal LA-8861P, HM76, coreboot, `A3:04`, chip ID `9012`. This is a hardware report and an offline regression test, not a general-purpose downgrade command. The source of the transaction engine is preserved in `engine.h`. It used a one-session privileged launcher tied to an exact boot, expected preimage and merged image. The launcher, machine IDs, private flash contents and boot configuration are not distributed. Do not transplant this engine into the C3 writer or relax its guards.

## What ran

- The upstream P06AAL [candidate](../../firmware/README.md) contributed only `0x02000..0x1cfff`. The original first 8 KiB and final 12 KiB were verified unchanged across programming. Neither PCH SPI nor coreboot was flashed.
- In this run the controller moved one 18-byte `5a a5` record between 128-byte slots in the 4 KiB area at `0x1d000` on service entry. The first attempt stopped on a stale preimage **before erase**. After inspecting the changed pages, the successful session required slot `0x18` before entry and `0x19` after entry. Two complete reads had to match each other and the exact expected full preimage. This is not permission to ignore tail differences or predict other units' contents.
- `FF1D.2` selects the register bank: `FF1E:FF1F` returned `90:12` with the bank clear and `FF17.3` clear. In the clock bank `CLKCFG2` read `1f`. The engine verified divider changes and restoration. `FC22.6` is GPIO16 output data, not a timing prerequisite; its output and mux were disabled. This case does not toggle it.
- 177 pages erased and programmed, 12736 bytes different. Each page was checked, then two full reads matched the target before releasing reset. The EC acknowledged restart. Paired LPC version reads reported **P06AAL** after normal Linux reboot and on a subsequent check. ACPI EC, keyboard and touchpad were detected, input interrupt counts increased, and fan tachometer samples updated without timeout. This is not a test of battery health, calibrated RPM, fan response under load or long-term reliability.

## Diagnostic build (separate from the case above)

`make kb9012-diag` builds the **P10AAL-only** A3 diagnostic binary from `../linux.c` and `../engine.h`. It has no flash erase/program path. `check` validates the environment without hardware port access. The only other form is `dump LA-8861P --recovery-ready --ac-only NEWFILE`. This is not an ordinary desktop command. It expects a root-owned systemd service (`kb9012-dump.service`, unified cgroup), `systemd.unit=multi-user.target acpi=off i8042.nokbd i8042.noaux`, no ACPI or active serio ports, and Ethernet carrier on `enp2s0`. The observed setup used shutdown and sleep inhibitors and disabled automatic restart. No service is installed.

**A dump still stops the EC** and can affect cooling, power and the record slot. AC detection does not prove a UPS, a working battery or a recovery setup. Require independent recovery, a verified off-machine backup, stable power, no competing I/O and an operator on site. For a live version only, use `kb9012.py info --lpc` instead. Do not use the diagnostic dump on P06AAL.

## Reproducible offline test

`make test` includes `lpc/a3/test`, a synthetic register and flash model with no port I/O. It exercises slot migration, stale-backup refusal, banked timing, full verification, rollback and communication failures. It does not contain a laptop dump. The test data are not an emulation of all effects of a real EC reset.
