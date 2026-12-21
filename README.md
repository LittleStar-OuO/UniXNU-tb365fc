# UniXNU-tb365fc

[English](README.en.md) · [设备适配记录](porting.toml) · [维护指南](AGENTS.md) · [项目总览](docs/workspace.md)

联想小新 Pad 12.1（2025）TB365FC 的实验性 UniXNU 设备仓库。板型 `cava_prc_consumer_wifi`，MediaTek MT6835，Mali-G57 MC2，BOE HX83122B 1600 × 2560。目标为 iPadOS 17.7.11（21H461）。

> **仅限开发，当前暂停上机。** Android 使用 A 槽，禁止刷写 A 槽。iPadOS 使用 B 槽，诊断镜像仅限 `vendor_boot_b`。不要按历史文档写入 `userdata`、重分区或回锁引导程序。`board.toml` 中的原厂几何不是当前双系统写入依据。

## 验证范围

历史诊断构建已进入 SpringBoard，观察到 Mali 硬件作业和 GOP 显示复制。纹理读回仍有 CPU 参与。触摸、画面一致性、应用交互与稳定性尚未验收。第 1176 轮需要手动回收，diag1178 约 42 秒即返回 fastboot，没有新 XNU 日志。**自动复位尚未验证通过。**

- [GPU 计划与验收标准](GPU适配推进计划与验收标准.md)定义通过条件；[推进日志](推进日志.md)记录逐轮证据和更正。
- [历史交接与分区记录](docs/history/README.md)仅供溯源，不是操作指南。
- [取证工具](tools/README.md)用于核对原厂输入；固件来源与摘要见 [proprietary-files.txt](proprietary-files.txt)。

## 主机检查与构建

需要 UniXNU 构建环境、Python 3.11+、同级 `UniXNU-mt6835-common` 和 `uefi-tb365fc` 检出、匹配的 IPSW 与原厂输入。主仓本地参数见[配置说明](https://unixnu.com/zh/reference/configuration)，设备覆盖参考 [local.toml.example](local.toml.example)。不要提交本机配置、密钥、固件镜像或原始设备日志。

在 **UniXNU 主仓**执行；第一条检查无需连接设备。后续命令请在独立构建目录对应的干净检出中运行，避免覆盖诊断树。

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

[配置](board.toml)按官方 sheng 的 21H461 配方分层。使用本地框架 `ea7ae06`、UEFI `c399733`、同级 `TB365FC-ShengUfs` Git 仓和 [锁文件](unixnu.lock)。板级存储子模块尚未发布；不要替换成 SM8550 驱动。固件需提供 [MT6835 DTB](proprietary-files.txt)。独立构建、保护检查和未闭合的 ABI 输入见[工程总览](docs/workspace.md)。以上为构建步骤，不是刷机指南。

[移植流程](https://unixnu.com/zh/porting/) · [设备仓库规范](https://unixnu.com/zh/porting/device-repository) · [适配记录格式](https://unixnu.com/zh/porting/records) · [GPU 参考](https://unixnu.com/porting/gpu)
