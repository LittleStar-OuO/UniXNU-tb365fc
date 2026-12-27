# TB365FC 移植工程总览

[设备说明](../README.md) · [Porting record](../porting.toml) · [历史资料](history/README.md) · [官方设备仓库规范](https://unixnu.com/zh/porting/device-repository)

<a id="resume"></a>
## 暂停点与恢复步骤（1209）

**先恢复源码，不连接设备。** Android A 已回收，最后实测为 1208；1209 只完成离线构建和部署前检查。不要把旧 `flash-ok`、日志、镜像或设备身份用于下一轮。不要通过提高内存限额、关闭复位或软件渲染绕过问题。

在空目录的 Linux/WSL 环境执行。不要用 GitHub 的 ZIP 代替 Git 检出。两个主仓均非默认分支，初始归档标签为 `tb365fc-pause-1209`，板仓文档勘误为 `tb365fc-pause-1209-r1`，源码相同。定制驱动在所属仓库的独立标签 `tb365fc-driver-DarwinBoot`、`tb365fc-driver-GopFramebuffer`、`tb365fc-driver-ShengUfs`；模块内容按 gitlink 检出，不是主仓源码递归嵌套。

```sh
set -eu
ORG=https://github.com/LittleStar-OuO
for name in UniXNU UniXNU-tb365fc; do
  git clone -b tb365fc-port "$ORG/$name.git" "$name"
  tag=tb365fc-pause-1209
  if [ "$name" = UniXNU-tb365fc ]; then tag=tb365fc-pause-1209-r1; fi
  git -C "$name" checkout --detach "$tag"
  git -C "$name" submodule update --init --recursive
  git -C "$name" submodule status --recursive
done
git clone "$ORG/UniXNU-mt6835-common.git"
git -C UniXNU-mt6835-common checkout --detach 42f8c71bd02c8fa90da10b03cbb0e7c7f500a77d
git clone "$ORG/uefi-tb365fc.git"
git -C uefi-tb365fc checkout --detach c3997334361afc5e26a72abcdd04bb675255a35d
D=$(realpath UniXNU-tb365fc)
F=$(realpath UniXNU)
(cd "$F" && python3 scripts/porting-record.py check --device "$D")
python3 -I "$D/patches/diag1178/test_guard.py"
```

确认框架 `0710956caa4e22ee9e5b06f3ed43dd7e5960424f`、DarwinBoot `90acb0c723b368f0eb401127c01d0b5db4654e18`、GopFramebuffer `cefb351b0ca13657b76b373bd2fdc7a82d85950d`、ShengUfs `9e24cf3786906f4818d2d3c834eaa1212c3342e7`。子模块状态前缀 `-`、`+` 或 `U` 均需先解决。UEFI 依其自身说明初始化所需模块，不能把本地缺失的专有二进制当成源码。

### GPU 源码还原

`gpu/userspace/recovery/history.json` 是 **107 个本地提交**的回放清单，不是上游 HEAD。准备 `$BASE` 目录，放入分别名为 `MaliMetal`、`mesa-git`、`metal2vulkan-ref` 的 Git 仓，必须含对应 `base` 提交。来源为 [MaliMetal](https://github.com/Ken-u/MaliMetal)、[Mesa](https://gitlab.freedesktop.org/mesa/mesa)、[metal2vulkan](https://github.com/steelbrain/metal2vulkan)；也可直接使用离线恢复包的 `gpu/`。脚本仅从本地仓读取基础对象，在不存在的新目录逐次核对树及提交哈希。补丁和头文件按原字节使用，保留上游许可；Mali UAPI 来自 `7167b67ccb20d6c8a29260c0bb1ee30d487617f5`。

```sh
# 有私有备份时使用 BASE=/path/to/recovery/gpu，跳过下列三个 clone。
# 若从上游获取，需完整历史或显式取回 history.json 的 base，不能只克隆最新 HEAD。
# git clone https://github.com/Ken-u/MaliMetal.git "$BASE/MaliMetal"
# git clone https://gitlab.freedesktop.org/mesa/mesa.git "$BASE/mesa-git"
# git clone https://github.com/steelbrain/metal2vulkan.git "$BASE/metal2vulkan-ref"
P=$D/gpu/userspace
python3 -I "$P/restore-sources.py" "$BASE" "$WORK/restored"
METAL=$WORK/restored/MaliMetal
MESA=$WORK/restored/mesa-git
M2V=$WORK/restored/metal2vulkan-ref
MALI=$P/recovery/Mali
DRM_HEADERS=$P/recovery/drm
```

下文 GPU 构建示例为基础版。恢复 1191 实测用户态时，`build-metal.py` 追加 `--gop-error`，`build-panvk.py` 追加 `--queue-error --icd-sync --diag868-color`，之后运行 `stage-runtime.py`、`build-gpu-runtime.py`。`NativeMali.gpuaddon` 应为 `e69cbc9d796908b21fd80d298397a2ef9520e8314148382d25157ffb493f009c`，信任包为 `d5ff8c0fe0704c12872bb1b0033fa013d0a27484c0a53ca297d233c3790c7069`。不符先查明差异，禁止自动部署。

### 不能由公开 Git 恢复的输入

必须另存私有恢复包，至少将 `inputs/` 与项目分离备份。不要发布 SDK、Apple 文件、设备身份、密钥、镜像和原始日志。保留合法取得的 IPSW、原厂固件、设备配置、签名材料和工具链；私有包不是原设备或整个开发环境的克隆。恢复前在 `inputs/` 运行 `sha256sum -c SHA256SUMS`。将 `$I` 设为该目录绝对路径，`$DIAG` 为新建空目录；`$WORK` 是另一空目录。解压到 Linux 文件系统。

```sh
ABI_INPUTS=$I/abi
KERNELCACHE=$I/kernelcache.decompressed
ORIGINAL_TRUST=$I/original.bundle
VENDOR_DTB=$I/dtb.img
B=tb365fc/ipados-17.7.11-21H461/tb365fc
tar -xzf "$I/feeds.tar.gz" -C "$DIAG"
mkdir -p "$DIAG/$B/tree/.cache"
tar -xzf "$I/source-cache.tar.gz" -C "$DIAG/$B/tree/.cache"
python3 -I "$D/scripts/prepare-icon-seed.py" "$I/op13t-ram-data.dbr" "$WORK/icon.dbr"
cmp "$WORK/icon.dbr" "$I/icon.dbr"
cd "$F"
./unixnu defconfig tb365fc_defconfig -D "$D" --out "$DIAG"
GIT_ALLOW_PROTOCOL=file python3 -I "$D/scripts/build-diagnostic.py" --process-life --framework "$F" --out "$DIAG" --kernelcache "$KERNELCACHE" --abi "$ABI_INPUTS" -j 4
```

`inputs/sdk.tar.gz` 提供原 SDK，`runtime.tar.gz` 为已暂存的 1191 运行时备用。`tb365fc.dtb` 仅放在 UEFI 的 `Resources/DTBs/`，与 vendor `dtb.img` 不同。实际封装必须使用 `--data-ramdisk "$WORK/icon.dbr"`、`--owner-trust-cache`、逐行传入 `patches/diag1178/kernel-args.txt` 和合法的本机身份；下文合成身份示例不能上机。原始种子仍含图标禁用项。

1208 源码在板仓 `9113858`，内核 `f4f7c016e078cd9b079f69ae61a6c757648ddf33bb301dc563ac466c9e99bc73`。1209 基于 `16d9491`，内核 `01addad1f465dfcf6cae43d942b1f0062f2edda397d84172c566802722c02e77`；以上为历史构建摘要，重建路径和时间也可能改变哈希。`tools/diagnostics/{life,ledger,measure}.py` 各接收一个含 `decoded/*/msgbuf.txt` 的轮次目录，`compare.py` 接收两目录，`icons.py` 接收正常、占位、待测三个完整日志窗口。1209 使用 64 条容量，旧报告若有溢出须按当轮容量解析。

可用 `bash scripts/package-1209.sh` 在板仓单独封装，需导出 FRAMEWORK、UEFI、VENDOR_DTB、KERNEL、ICON_SEED、BUNDLES、OUTPUT、UNIXNU_UNIQUE_CHIP_ID 和 FEEDS（指向 `$DIAG/feeds`）。OUTPUT 必须不存在；仅做离线封装，不连接设备。该入口已用合成身份离线封装通过，不可直接上机。

**恢复演练**：从 GitHub 全新检出四仓和三个定制驱动。用远端源码、已备份模块、私有输入及现有 WSL 工具链，在新目录禁网重建 1209 内核，11 项函数检查通过。与原树对比，5206 个 XNU 文件、板级、ArmCpu、GopFramebuffer 源码相同。新内核 SHA-256 `9454fe15d43620e02322ef4401f9bfce24e57f0275e4e8ebb6b4b649cc79d196`，比原件大 8192 字节，编译时间不同，其他二进制差异未完全解释，不视为可直接部署的等价镜像。图标种子、已暂存运行时重新封装的插件和信任包均逐字节复现；未在全新 OS 上重新编译全部 GPU 与 UEFI。

下次工作：先独立验证恢复输入，确认仍允许真机测试后再验证 1209。第一目标是区分缓冲区分配、描述符交付、实际映射和释放，解释图标进程约 19 MiB IOKit 与 12 MiB 净匿名占用；另线排查 WidgetRenderer 白色内容来源。1208 的两个图标区域不是整屏验收。历史分区操作和备份中的脚本不能直接重放。

## 项目边界

本项目将 iPadOS 17.7.11（21H461）移植到联想小新 Pad 12.1（2025），不是单独的 GPU 插件。UniXNU 框架、设备仓、SoC、UEFI 和各驱动分别维护版本。GitHub 板级 `tb365fc-port` 是项目文档入口，不把上游源码、固件和机器配置复制进设备仓。

> Android 固定 A 槽，禁止刷写。iPadOS 固定 B 槽。项目已暂停，不运行部署脚本。旧单系统记录中的 `userdata` 几何和写入步骤不能用于当前设备。

## 仓库版本与来源

按 [sheng 358df514](https://github.com/UniXNU/UniXNU-sheng/tree/358df514adf25918951b6391954964776d215315) 的 `os_overrides.ipados-17.7.11-21H461` 组织，保留 MT6835 平台的 ABI 和板级脚本。下列路径相对新工作区，`tmp/` 名称仅描述旧实验来源。

- `UniXNU`：`0710956`，相对 `ea7ae06` 仅调整两个子模块地址。DarwinBoot `90acb0c` 和 GopFramebuffer `cefb351` 的定制提交由框架仓托管。
- `UniXNU-mt6835-common`：`feeds.toml` 固定 `694324c`，不使用机器私有的 `local.toml`。`unixnu.lock` 由 `fetch` 生成，子模块以 gitlink 为准。
- `drivers/ShengUfs`：板仓通过 gitlink 固定 `9e24cf3`，由板仓的独立驱动引用提供，不要求额外创建 UFS 仓。
- `uefi-tb365fc`：`c399733`。事先核对忽略目录下的 `Resources/DTBs/tb365fc.dtb`，不要用骨架 DTS 冒充。`board.toml` 临时应用 `Resources/MuPatches/TB365FC.patch` 到锁定的 edk2，而非手改 Mu 子模块。

## 构建及运行关系

| 层 | 工作区位置 | 核对内容 |
| --- | --- | --- |
| 构建与 XNU | `UniXNU` | 从此目录运行 `./unixnu`。核对 `components.toml`、OS profile、子模块和本地覆盖。`out/` 是构建树，不是源码主仓。 |
| 板级 | `UniXNU-tb365fc/` | [board.toml](../board.toml)、[feeds.toml](../feeds.toml)、[DTS](../dts/tb365fc.dts)、[配置](../configs/tb365fc_defconfig)。本目录从原 `-work` 的 `2c2fc11` 派生，不能混用工作区外的同名旧仓。 |
| SoC | `UniXNU-mt6835-common` | `soc.toml`、`configs/mt6835.config`、`dts/mt6835.dtsi`。引脚、面板和分区留在板级。 |
| 固件 | `uefi-tb365fc` | LK → Mu-Silicium → DarwinBoot。核对 `Platforms/Lenovo/tb365fcPkg` 的 DSC、FDF、DXE 加载顺序和 Mu 补丁。 |
| 启动、CPU、显示 | `UniXNU/drivers` | DarwinBoot、ArmCpu、GopFramebuffer 按框架 gitlink 核对。SPI 600 实验不是共享 ArmCpu 的默认行为。 |
| 存储与用户态 | 板仓 `drivers/ShengUfs`、`package`、`scripts` | 区分 UEFI 的 payload 读取和 XNU 原生存储；分别检查根卷、SystemOS、RAM Data、launchd、SpringBoard。 |
| 触控与复位 | [MtTouchSpi.cpp](../package/MtTouchSpi.cpp)、[诊断保护](../patches/diag1178/ResetGuard.hpp) | 保留 `touch=4 auto-mode=3 auto-bcb-delay=600`。700 秒扫描线程和 750 秒中断保护属于诊断构建，均非独立硬件看门狗。 |
| GPU 内核 | [NativeMali.cpp](../package/NativeMali.cpp)、[ABI](../package/NativeMaliABI.h)、[DRM 适配](../gpu/libdrm/native_drm.c) | Mali-G57 MC2，Valhall JM。区分板仓基线、`tmp/Mali` 参考及 `tmp/dual_sys/diag*` 实验副本。 |
| GPU 用户态 | `tmp/MaliMetal`、`tmp/metal2vulkan-ref`、`tmp/mesa-git` | Metal → AIR/SPIR-V → PanVK → Mali。`tmp/ios-bridge`、`tmp/llvm-shim` 和 WSL 构建目录不能按文件夹名称认定为缓存。 |
| 显示与验证 | 旧 `tmp/dual_sys` | 依据作业、完成通知、IOSurface 和扫描输出核验。纹理读回仍有 CPU 参与。参考[验收计划](../GPU适配推进计划与验收标准.md)与[推进日志](../推进日志.md)。 |

## 验证顺序

1. 先按 [README](../README.md) 在主仓检查记录。执行 `git submodule status`，分别检查子仓提交与未提交差异。仅核对主仓 HEAD 不能证明组件一致。
2. 在独立构建树核对 SoC、OS、板级覆盖、补丁顺序和 ABI。组件先验证源与主机测试，再分别记录 kernel、package、firmware、payload 和启动镜像结果。参考[构建指南](https://unixnu.com/building)和[固件集成](https://unixnu.com/porting/uefi-firmware#required-integration)。
3. 1176 失联与 1178 早返为历史故障，1180 修复计时器指令后已有多轮自动回收。没有新 boot ID、超时、命令失败或提前返回均不得继续循环。
4. 发布前固定依赖并生成锁文件，审查固件授权和隐私，再从干净检出复现。实验归档不等于可交付版本；不要迁移其他设备的地址、刷机脚本或未验证寄存器值。

## 主机复查

在框架目录执行 [README](../README.md) 的配置、fetch、status、tree 步骤。框架依赖本地改动过的驱动提交；离线核验时可从已审核的 Git 源预置 `out/feeds` 和各子模块。不得复用原工作区 `tree/build`。在 WSL 下单独运行：

```sh
D=../UniXNU-tb365fc
T=out/tb365fc/ipados-17.7.11-21H461/tb365fc/tree
python3 -I -m unittest discover -s scripts/unixnu -p 'test_*.py'
python3 -I "$D/scripts/stage-abi-reference.py" --tree "$T" --input "$ABI_INPUTS"
python3 -I "$D/patches/diag1178/test_guard.py"
python3 -I "$D/scripts/prepare-diagnostic.py" --tree "$T" --output out/diag-export
```

`$ABI_INPUTS` 是本机受控的 ABI 参考目录，包含 `xnu-prelink/` 的显示和 HID 两组 Mach-O/JSON 及 `darwinboot-owner-hvf-mobile-graphics-legacy-class/gdb-stop.json`。先在 `tree` 后、`build kernel` 前导入。缺少这些历史证据时不能宣称仅凭 IPSW 完整重建；参考文件不参与链接。

`diag-export` 是一次性源覆盖目录，不是独立内核或可直接部署的树。主路径不启用 SPI 600。`patches/diag1178/kernel-args.txt` 是旧实验完整参数，不能盲目应用。固件包和无 ramdisk 的 bootimg 仅能验证主机封装，不验证 XNU 或复位。

`gpu/userspace/inputs.py --help` 列出源码锁、历史导入与差异。`--plugin` 仅需已固定的 MaliMetal 源；`--prepare` 是历史源导入而非完整构建。对于已经签名并放在同一目录的运行时，可在板仓执行：

```sh
python3 -I scripts/build-gpu-runtime.py --runtime "$RUNTIME" --original-trust "$ORIGINAL_TRUST" --output "$NEW_OUTPUT"
```

目标必须不存在。核对输出中的 `SHA256SUMS`。严禁提交或分发 SDK、原厂固件、信任包、用户数据或私钥。历史显示和 HID 的 ABI 审核还依赖已鉴定的参考 Mach-O 与 JSON；不得跳过检查或用未知 ABI 替代。完整源码构建、带载荷封装及真机回收分开验收。

## GPU 用户态：从固定 Git 对象重新构建

在设备仓执行。`$METAL`、`$M2V`、`$MESA` 是包含 [inputs.json](../gpu/userspace/inputs.json) 中提交的 Git 仓，允许离线读取对象；`$MALI` 需提供相符的 `mali_uapi.h`。构建只导出固定版本，不直接编译这些仓库中未提交的改动。`$SDK` 指向 iPhoneOS 17.5 SDK，`$DRM_HEADERS` 是与 `drm-headers.json` 对应的头文件目录，`$ORIGINAL_TRUST` 为本机提供的原始 v2 信任包，`$WORK` 是新建的空目录。

在 PATH 提供 Rust 1.100（含 aarch64-apple-ios）、Cargo 离线依赖、Python 3.12、LLVM 19、clang-24、Meson、Ninja、mesa_clc、vtn_bindgen2 和 panfrost_compile。交叉编译不模拟运行 iOS 目标程序。主机工具和 SDK 仍需另备。

```sh
P=gpu/userspace
python3 -I "$P/build-metal.py" --metal "$METAL" --m2v "$M2V" --mesa "$MESA" --mali "$MALI" --sdk "$SDK" --out "$WORK/metal"
python3 -I "$P/build-panvk.py" --mesa "$MESA" --sdk "$SDK" --drm-include "$DRM_HEADERS" --out "$WORK/panvk"
# Linux host: clang-19 and sanitizer runtimes
python3 -I "$P/test-syncobj.py" "$WORK/panvk/src"
python3 -I "$P/stage-runtime.py" --metal "$METAL" --metal-out "$WORK/metal" --panvk-out "$WORK/panvk" --sdk "$SDK" --mali "$MALI" --out "$WORK/runtime"
python3 -I scripts/build-gpu-runtime.py --runtime "$WORK/runtime" --original-trust "$ORIGINAL_TRUST" --output "$WORK/bundles"
(cd "$WORK/bundles" && sha256sum -c SHA256SUMS)
```

`runtime.patch` 保留最终 Rust 差异，`panvk.patch` 只覆盖已找到的六个 JM、图像与队列源文件。载入器以处理后的 ICD 内容摘要命名；成套生成载荷和信任包，不能混用旧候选。该流程不读取 `diag*` 目录、旧 Ninja 命令或旧静态库。尚未证明与原有诊断二进制等效。启动参数和硬件验证另行管理。

## 主机侧 vendor_boot v4 封装

在设备仓执行 `python3 -I scripts/build-vendor-boot.py --help`。必须提供 `--uefi`、62 MiB FAT `--payload`、原厂 vendor_boot 的 `--dtb`、对应的 `--kernel`、`--trust` 和不存在的 `--output`。vendor DTB 的 SHA-256 为 `41809e82b497f13aae1111e3293892f0334f8e9873a879874b537e1337e51674`，不要用 UEFI 内嵌 DTB 或 XNU ADT 替代。

工具读取 FAT 内的三项复位参数、内核、信任包及 ADT，再核对生成镜像的头部、上限和各数据段。历史封装测试不代表已从源码生成可启动的内核，也不是刷机授权。

### 21H461 离线封装验证（不可部署）

从框架目录执行。`D` 是板仓，`WORK` 是上文已验证的 GPU 构建目录，`UEFI` 是固件仓，`VENDOR_DTB` 是提取的 vendor DTB。示例身份为合成值，未加入 Data 种子，GPU 插件独立保存。`--trust-cache` 用于原厂白名单输入；自建包需使用框架的 owner 参数。

```sh
B=out/tb365fc/ipados-17.7.11-21H461/tb365fc
TRUST="$WORK/bundles/native-mali-trust.bundle"
(cd "$WORK/bundles" && sha256sum -c SHA256SUMS)
./unixnu build payload -D "$D" --unique-chip-id 0x0123456789abcdef --owner-trust-cache "$TRUST"
python3 -I "$D/scripts/build-vendor-boot.py" --uefi "$UEFI" --dtb "$VENDOR_DTB" --payload "$B/payload/payload.img" --kernel "$B/kernel/kernel.macho" --trust "$TRUST" --output out/offline-test-seed-only.img
```

### 1180 诊断内核（独立、一次性）

从框架目录运行，`DIAG` 为全新独立目录，不可使用常规 `out`。先准备固定子模块和独立的离线 `feeds`；`KERNELCACHE` 为 21H461 解压后的原始输入。Linux 离线时仅在 `$DIAG/tb365fc/ipados-17.7.11-21H461/tb365fc/tree/.cache` 预置 `sources`、`linux/Libc`、`linux/llvm-project` 源缓存，不复制 build、fakeroot 或旧库。不要提前执行 `tree`。

```sh
./unixnu defconfig tb365fc_defconfig -D "$D" --out "$DIAG"
python3 -I "$D/scripts/build-diagnostic.py" --framework . --out "$DIAG" --kernelcache "$KERNELCACHE" --abi "$ABI_INPUTS" -j 4
```

`build-diagnostic.py --process-life` 仅在隔离诊断树记录执行和退出阶段。`d2life` 的 k=0–5 依次为设置、SpringBoard、backboardd、WidgetRenderer、chronod、图标服务；event=1 是执行通知点，2 是退出点。每组最多 8 条，按 `d2life-count` 区分溢出与缺记录。1202 对设置、chronod、iconservicesagent 三个精确文件名增加 event=3（路径复制成功、尚未查找文件）和 4（映像激活返回，status 为十六进制返回码）。不保存路径。路径复制前的错误和未到达该函数的请求不可见，零条不等同未请求。1203 的 event=5 表示 PID 1 在 open1 成功路径上打开普通文件，k=2/4 为 backboardd/chronod 的 plist 文件名，k=5 为文件名含 iconservices 和 .plist。不证明所在目录、读取内容或服务已注册；该事件与同组其他事件共享 8 条上限。1204 将 event=5 扩展到所有打开者，pid 为打开者而非服务进程，图标组要求 .plist 后缀。d2init-open 只统计 PID 1 的普通文件、取得名称及 plist 次数，三个计数独立采样。1205 仅 event=5 重用三个字段：status=0/1/2 表示未取得名称/匹配 com.apple.iconservices.iconservicesagent.plist/其他；ns=0/1/2/3/4 表示父目录未知/LaunchDaemons/Preferences/LaunchAgents/其他；code=0/1/2/3/4/5/6 对应未分类/launchd/cfprefsd/runningboardd/SpringBoard/lsd/xpcproxy。仅为缓存名称快照，不代表完整路径。

1207 起每组容量为 16，解析时使用相应上限。`d2iconmem` 在 405–435 秒的原有进程采样点报告图标进程 footprint 与 limit 原始字节值。仅 event=6 表示图标进程的内存限额回调，status 位 0/1/2 依次为 warning/active/fatal，ns 为限额右移 20 位后低 32 位，code 为十六进制 footprint 字节数。二者均非 GPU 独占用量。

1208 的 `d2iconledger` 按 due 和 pid 对应 `d2iconmem`。参照 XNU `osfmk/kern/task.c:1177`，按字节比较 `in-alt+comp-ac+io+pur+pc+pt` 与 footprint，保留差额。字段依次读取，并非原子快照；IOKit 映射不一定全部来自 Mali。

1209 每组容量为 64。图标客户端 event=7 为分配成功，8 为描述符交付，9 为释放请求。pid 为当前调用进程，ns 为十进制句柄，code 为十六进制字节数（释放请求填 0）。不能将交付等同用户态映射成功，也不能将释放请求等同解除映射；按 PID 和句柄区分复用。

1206 图标对照：`python3 -I scripts/prepare-icon-seed.py ORIGINAL.dbr ICON.dbr` 仅接受已核验的诊断种子，要求输出不存在。将新副本作为 `--data-ramdisk`，不得原地改写。新副本 SHA-256 为 `429a3fb63786073cdbbecaf43a9fd04a4465429b5bfecff8fc465f26bd5a80df`。通过 APFS 复读 `/db/com.apple.xpc.launchd/disabled.plist`，只去掉图标服务禁用项，其余七项与空迁移标记保留。仅用于 iPadOS 内存盘，不涉及 Android userdata。

`prepare-diagnostic.py` 保留原 1178 快照，仅用于历史对照。`build-diagnostic.py` 在 `cli.prepare` 后校验 1178 源摘要，再应用 `counter-darwin.patch` 并校验修正后的 ArmCpu.cpp 与 ABI，物化 ArmCpu、GopFramebuffer 和板级包，再调用标准 build 和 prelink。输出为 `$DIAG/tb365fc/ipados-17.7.11-21H461/tb365fc/kernel/kernel.macho`。不要在此目录重新组树。仅做离线封装时另建输出目录，用 `--kernel` 指向该文件，逐行传 `--kernel-arg=...`，逐字核对 `payload.json` 的参数与 `patches/diag1178/kernel-args.txt` 的空格连接结果。该实验含 SPI 600，不是默认配置。

### GPU 独立窗口与日志证据

- 1191 在 1190 参数上追加 `--diag868-color`，复现实验性 v9 颜色访问声明。来源为固定 MaliMetal 的 `mesa-patches/v9-jm/0006-panvk-v9-color-access.patch`。默认关闭，深度和模板能力不变；不代表有序读写已验证。
- `build-panvk.py --icd-sync --queue-error` 构建 1190 对照：将 Mesa 的 `vk_drm_syncobj.c` 链入 ICD，并用 `llvm-nm-19` 检查关键同步符号均为本地定义。不向 Vulkan 宣告外部同步文件导入导出。不可直接复用旧加载器或信任包。
- `build-panvk.py --queue-error` 可定位 JM 与 Vulkan 运行时返回 `VK_ERROR_UNKNOWN` 的位置。错误码快照只作辅助，不能单凭 errno 归因。必须重新生成对应加载器、插件和信任包。
- 1196 的 `wh-draw` 限组件索引绘制，`white28` 为共享片元缓冲槽 0 相对偏移 28 的 Half4 白色匹配（-1 未测，0 不匹配，1 匹配）。`tex` 是片元纹理槽 0–15 非零格式掩码，不证明着色器读取。
- `build-metal.py --widget-handoff` 以 1191 为对照，保留 GOP 错误探针。W 是组件回写路径记录（1195 即时记录，`wh-skip` 标记未采样条件），S/B 是 SpringBoard/backboardd 片元纹理绑定请求。只在 W 统计 BGRA 白色、透明样点；n=0 不代表黑屏。每进程上限 64 条，首次超限报告 `wh-overflow`。按时间、尺寸、表面编号和 seed 对照，不据绑定推断采样成功。
- 1200 的 `--service-visibility` 保留 0/1 对照。仅当 chronod 有三个配置键时按排序查询，编号 2–4；不再查 backboardd。`icon-conditions` 记录配置条件，不证明条件已生效。
- 1199 `icon-reference` 的 2/3 分别对应 chronod 和 backboardd。只选与 Label 同名或唯一的配置键；`selected=0` 表示未查询，不是服务查找失败。
- 1198 的 `--service-visibility` 从图标任务的单个 MachServices 键查找端口，`icon-port control=0` 为目标，`control=1` 为不存在的名称。成功仅说明可取得发送权，不证明进程活跃或图标请求成功。未记录返回值按未知处理。
- 1197 的 `--service-visibility` 增加 `icon-job` 配置与程序状态、`icon-app` 系统应用资源计数；stat/car 为 0 表示非空普通文件，-1 无路径，-2 非普通文件或空文件，正值是 errno。资源存在不证明图标交付。
- `build-metal.py --service-visibility` 保留 GOP 错误日志，在 SpringBoard 约 585 秒时采集设置重开结果、服务配置和 WidgetKit 扩展路径匹配计数，不与其他 Metal 探针参数组合。目录不可读、接口不可用或未收到日志均不得判为无服务。
- `build-metal.py` 的 `--gop-error`（显示复制失败的 Metal 回执）、`--fetch-error`（绘制读取颜色附件被拒绝的具体原因）和 `--diag1179` 三选一，也可全部省略。诊断不改变成功判据。
- `build-metal.py --diag1179` 在校验 1168 源后应用 1024 点采样修正，不传该参数保留原构建。重新生成插件和 owner 包，不能只更换其中之一。
- 板级 XNU 补丁依赖 UFS `9e24cf3`。只有 `sheng-gpu-addon=1` 时才安装；`gpu-addon-lba=2605056` 只允许读取 10 GiB `unixnu` 分区的 `[2605056,2613248)` 4 KiB 块。未指定 LBA 时保留 RAM 载荷来源。常规参数不自动启用诊断插件。`ngpu-exec=1` 需要插件安装成功并验证联合挂载可见。旧 1178 的 Data 种子不是 Android userdata，也不提交到仓库。
- 仅在主机离线解析：`python3 -I scripts/read-sheng-log.py --previous-window "$BEFORE" --decode "$AFTER" --out "$LOGDIR"`。输入是同台板测试前后的完整窗口。退出非零即停止；新日志缺少复位证据时仍保留现场。成功也只说明日志与标志检查通过，不替代自动进入 fastboot、回收时间、槽位或 Android 状态核验。

### 启动指令复核

在设备仓执行 `python3 -I scripts/audit-diagnostic-kernel.py --tree "$DIAG/tb365fc/ipados-17.7.11-21H461/tb365fc/tree"`，需要 `llvm-objdump-19`。除三层复位入口外，检查设置截止时间、IRQ 比较、剩余时间报告是否真正读取 CNTVCT_EL0。旧版 1178 只有 ISB 而没有读计数器；禁止用旧版做无人值守测试。指令审计不验证硬件时钟、复位或系统可用性。
