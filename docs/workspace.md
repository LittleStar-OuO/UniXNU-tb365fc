# TB365FC 移植工程总览

[设备说明](../README.md) · [Porting record](../porting.toml) · [历史资料](history/README.md) · [官方设备仓库规范](https://unixnu.com/zh/porting/device-repository)

## 项目边界

本项目将 iPadOS 17.7.11（21H461）移植到联想小新 Pad 12.1（2025），不是单独的 GPU 插件。UniXNU 框架、设备仓、SoC、UEFI 和各驱动分别维护版本。板级 `main` 是项目文档入口，不把上游源码、固件和机器配置复制进设备仓。

> Android 固定 A 槽，禁止刷写。iPadOS 固定 B 槽。当前 S0 阻塞，不运行部署脚本。旧单系统记录中的 `userdata` 几何和写入步骤不能用于当前设备。

## 构建及运行关系

| 层 | 工作区位置 | 核对内容 |
| --- | --- | --- |
| 构建与 XNU | `Repository/UniXNU` | 从此目录运行 `./unixnu`。核对 `components.toml`、OS profile、子模块和本地覆盖。`out/` 是构建树，不是源码主仓。 |
| 板级 | `Repository/UniXNU-tb365fc-work` | [board.toml](../board.toml)、[feeds.toml](../feeds.toml)、[DTS](../dts/tb365fc.dts)、[配置](../configs/tb365fc_defconfig)。无 `-work` 后缀的是早期独立历史。 |
| SoC | `Repository/UniXNU-mt6835-common` | `soc.toml`、`configs/mt6835.config`、`dts/mt6835.dtsi`。引脚、面板和分区留在板级。 |
| 固件 | `Repository/uefi-tb365fc` | LK → Mu-Silicium → DarwinBoot。核对 `Platforms/Lenovo/tb365fcPkg` 的 DSC、FDF、DXE 加载顺序和 Mu 补丁。 |
| 启动、CPU、显示 | `Repository/UniXNU/drivers` | DarwinBoot、ArmCpu、GopFramebuffer 按框架 gitlink 核对。SPI 600 实验不是共享 ArmCpu 的默认行为。 |
| 存储与用户态 | 板仓 `drivers/ShengUfs`、`package`、`scripts` | 区分 UEFI 的 payload 读取和 XNU 原生存储；分别检查根卷、SystemOS、RAM Data、launchd、SpringBoard。 |
| 触控与复位 | [MtTouchSpi.cpp](../package/MtTouchSpi.cpp)、[诊断保护](../patches/diag1178/ResetGuard.hpp) | 保留 `touch=4 auto-mode=3 auto-bcb-delay=600`。700 秒扫描线程和 750 秒中断保护属于诊断构建，均非独立硬件看门狗。 |
| GPU 内核 | [NativeMali.cpp](../package/NativeMali.cpp)、[ABI](../package/NativeMaliABI.h)、[DRM 适配](../gpu/libdrm/native_drm.c) | Mali-G57 MC2，Valhall JM。区分板仓基线、`tmp/Mali` 参考及 `tmp/dual_sys/diag*` 实验副本。 |
| GPU 用户态 | `tmp/MaliMetal`、`tmp/metal2vulkan-ref`、`tmp/mesa-git` | Metal → AIR/SPIR-V → PanVK → Mali。`tmp/ios-bridge`、`tmp/llvm-shim` 和 WSL 构建目录不能按文件夹名称认定为缓存。 |
| 显示与验证 | `tmp/dual_sys` | 依据作业、完成通知、IOSurface 和扫描输出核验。纹理读回仍有 CPU 参与。参考[验收计划](../GPU适配推进计划与验收标准.md)与[推进日志](../推进日志.md)。 |

## 验证顺序

1. 先按 [README](../README.md) 在主仓检查记录。执行 `git submodule status`，分别检查子仓提交与未提交差异。仅核对主仓 HEAD 不能证明组件一致。
2. 在独立构建树核对 SoC、OS、板级覆盖、补丁顺序和 ABI。组件先验证源与主机测试，再分别记录 kernel、package、firmware、payload 和启动镜像结果。参考[构建指南](https://unixnu.com/building)和[固件集成](https://unixnu.com/porting/uefi-firmware#required-integration)。
3. 先解决 1176 失联和 1178 早返。区分启动前失败、XNU 卡死和 Android 回收阶段错误。没有新 boot ID、超时、命令失败或提前返回均不得继续循环。确认安全回收后再推进 GPU 故障、画面、应用、性能与长测。
4. 发布前固定依赖并生成锁文件，审查固件授权和隐私，再从干净检出复现。实验归档不等于可交付版本；不要迁移其他设备的地址、刷机脚本或未验证寄存器值。
