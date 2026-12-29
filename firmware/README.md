# Samsung NP350V5C · P06AAL EC candidate

[NP350V5C_P06AAL_EC.bin](NP350V5C_P06AAL_EC.bin) is the original 131072-byte EC trailer, **not a live backup, a merged target, or a BIOS image**. Never write the whole candidate over a controller. The tested update used only `[0x2000, 0x1d000)` from it. Keep both outer ranges from the actual device, including its current rotating record. See the [A3 case](../lpc/a3/README.md).

Source: Samsung legacy update `ITEM_20121009_726_WIN_P06AAL.EXE`, published AAL item 726 at `http://sbuservice.samsungmobile.com/upload/BIOSUpdateItem/`. Retrieved over HTTP; the checksums identify these bytes but do **not** authenticate the issuer. Third-party firmware; no license to the firmware is granted by this project.

| Artifact | SHA-256 |
| --- | --- |
| Samsung package | `4dde254971f9cb89436314020650f5c321706d84b7f077b3fac3dd4d0841bbc6` |
| `BIOSEC.ROM` | `67032adcd9636375c9c7723fc9f5ce9c4b61371bb764434e6c1fcd6ed69e36ab` |
| EC candidate | `1f071a173fe5f175f5a2f56e4163c2cb6308dcb3ca93e7374e6ccfddf23f23b1` |

Reproduce the comparison offline using a copy of the exact package in this directory. Do not execute the installer. This offset applies only to this combined image.

```sh
set -e
set -C
7z x -so ITEM_20121009_726_WIN_P06AAL.EXE BIOSEC.ROM > extracted.rom
test "$(wc -c < extracted.rom)" -eq 6422528
cmp -i 6291456:0 extracted.rom NP350V5C_P06AAL_EC.bin
sha256sum extracted.rom NP350V5C_P06AAL_EC.bin
```
