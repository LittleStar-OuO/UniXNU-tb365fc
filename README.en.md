# UniXNU-tb365fc

[中文](README.md) · [Porting record](porting.toml) · [Maintainer guide](AGENTS.md) · [Workspace map (Chinese)](docs/workspace.md)

Experimental UniXNU device repository for the Lenovo Xiaoxin Pad 12.1 (2025), TB365FC. Board `cava_prc_consumer_wifi`, MediaTek MT6835, Mali-G57 MC2, BOE HX83122B 1600 × 2560. Target: iPadOS 17.7.11 (21H461).

> **Hardware tests are paused.** Android owns slot A. Never flash slot A. iPadOS uses B; only `vendor_boot_b` is eligible for diagnostic images. Do not replay historical userdata writes, repartition the device or relock the bootloader. The stock geometry in `board.toml` is not a deployment map for the current dual-boot layout.

## Verification scope

Earlier diagnostic builds reached SpringBoard and demonstrated Mali hardware jobs and GOP display copies. Texture readback still involves the CPU. Touch, frame consistency, application interaction and stability remain unqualified. Round 1176 required manual recovery. Diag1178 returned to fastboot after about 42 seconds without a new XNU log. **Automatic recovery is not verified.**

- [GPU acceptance criteria](GPU适配推进计划与验收标准.md) and [experiment log](推进日志.md) track measurements and corrections in Chinese.
- [Historical handovers and partition records](docs/history/README.md) are evidence, not instructions.
- See [inventory tools](tools/README.en.md) and [firmware provenance](proprietary-files.txt) for stock inputs.

## Host checks and build

Use a UniXNU build environment, Python 3.11+, sibling `UniXNU-mt6835-common` and `uefi-tb365fc` checkouts, the matching IPSW and stock inputs. See [local configuration](https://unixnu.com/reference/configuration) and [device overrides](local.toml.example). Keep machine settings, keys, images and raw logs out of Git.

Run from **the UniXNU checkout**. The record check requires no device. Run subsequent steps in a separate clean checkout to avoid replacing an active diagnostic tree.

```sh
D=../UniXNU-tb365fc
python3 scripts/porting-record.py check --device "$D"
./unixnu defconfig tb365fc_defconfig -D "$D"
./unixnu fetch -D "$D"
./unixnu status --json -D "$D"
./unixnu tree -D "$D"
./unixnu build package -D "$D"
./unixnu build firmware --uefi ../uefi-tb365fc -D "$D"
python3 -I "$D/scripts/stage-abi-reference.py" --tree out/tb365fc/ipados-17.7.11-21H461/tb365fc/tree --input "$ABI_INPUTS"
./unixnu build kernel -D "$D" --kernelcache "$KERNELCACHE"
```

The [board](board.toml) uses the 21H461 profile layout from sheng. Use framework `ea7ae06`, firmware `c399733`, the sibling `TB365FC-ShengUfs` Git repository and the [source lock](unixnu.lock). The storage fork is local; upstream SM8550 code is not a substitute. Firmware needs the [measured MT6835 DTB](proprietary-files.txt). See [workspace notes](docs/workspace.md) for offline checks and outstanding ABI inputs. Build steps are not deployment instructions.

[Porting](https://unixnu.com/porting/) · [Device repository](https://unixnu.com/porting/device-repository) · [Record format](https://unixnu.com/porting/records) · [GPU guide](https://unixnu.com/porting/gpu)
