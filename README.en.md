# UniXNU-tb365fc

[中文](README.md) · [Porting record](porting.toml) · [Maintainer guide](AGENTS.md) · [Workspace map (Chinese)](docs/workspace.md)

Experimental UniXNU device repository for the Lenovo Xiaoxin Pad 12.1 (2025), TB365FC. Board `cava_prc_consumer_wifi`, MediaTek MT6835, Mali-G57 MC2, BOE HX83122B 1600 × 2560. Target: iPadOS 17.7.11 (21H461).

> **Hardware tests are paused.** Android owns slot A. Never flash slot A. iPadOS uses B; only `vendor_boot_b` is eligible for diagnostic images. Do not replay historical userdata writes, repartition the device or relock the bootloader. The stock geometry in `board.toml` is not a deployment map for the current dual-boot layout.

## Verification scope

1208 was the last hardware run: 2,171 jobs including 325 icon jobs without reported GPU failures. Two sampled icons recovered. Five widgets remain white; the icon service exceeded its inactive memory limit. 1209 was built offline only. Automatic return was observed, not guaranteed against a complete lockup. **Paused: see [recovery notes](docs/workspace.md#resume).**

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

The [board](board.toml) uses the 21H461 profile layout from sheng. Use the `tb365fc-port` branches with pinned submodules. The [MT6835 DTB](proprietary-files.txt) and private inputs are separate. Build steps are not deployment instructions.

[Porting](https://unixnu.com/porting/) · [Device repository](https://unixnu.com/porting/device-repository) · [Record format](https://unixnu.com/porting/records) · [GPU guide](https://unixnu.com/porting/gpu)
