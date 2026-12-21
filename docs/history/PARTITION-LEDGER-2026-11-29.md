> **历史快照，不可照做。** 旧分区和槽位说明已失效。禁止刷写 Android A 槽或覆盖 userdata。参见[当前状态](../../README.md)。

# TB365FC 分区与槽位台账（2026-11-29）

> 取代 `PARTITION-LEDGER-2026-11-21.md`。GPT 已由官方 dual_sys 工具重分，userdata 已缩容，槽位状态已变化。
> 设备：Lenovo TB365FC（MT6835），eMMC，4 KiB 逻辑扇区，slot a 活动，bootloader 已解锁（**永不回锁**）。

## 0. 关键备份与方案包（全部在 `E:\workspace\device-data`）

| 路径 | 内容 |
|---|---|
| `gpt-backup-20261129\gpt-primary-1MiB.bin`、`gpt-backup-tail-1MiB.bin` | 分卷前的原始 GPT（救砖后原厂布局） |
| `gpt-after-rescue-20261129\gpt-primary-1MiB.bin` | 救砖后 GPT 确认转储 |
| `slot-backup-20261129\vendor_boot_a-skyward.img` | 当时的 vendor_boot_a（sha `ac5b9996…`） |
| `slot-backup-20261129\vbmeta_a-current.img` | 当时的 vbmeta_a（sha `50750421…`） |
| `slot-backup-20261129\init_boot_b-current.img`、`vbmeta_b-stock.img` | 救砖后 b 槽内容（现已被覆盖） |
| `dual-applied-20261129b\` | **本次 GPT 变更的权威方案包**：`gpt-primary.before/after`、`gpt-backup.before/after`、`plan.json`、`plan.env`、`apply.log`、`twrp.sh`、`f2fs-shrink` |
| `C:\Users\LittleStar\Downloads\TB365FC_ZUXOS_1.1.10.122\tool\Readback` | 2026-10-25 全分区回读（当时 b 槽为全零） |

## 1. 当前 GPT（2026-11-29 官方 dual_sys apply 后）

- 磁盘 `/dev/block/sdc`：4 KiB 逻辑扇区，共 31,240,192 LBA（249,921,536 × 512 B）
- 主 GPT：header LBA 1，entries LBA 2，**num_entries 71 → 72**
- 备份 GPT：header LBA 31,240,191，entries LBA 31,240,184（MTK 非标准位置，区域共 8 扇区）
- `userdata`：LBA 3,459,072..28,610,303（95.944 GiB）；f2fs 27,772,920 → 25,150,968 块
- `unixnu`：LBA 28,610,304..31,231,743（10.000 GiB，GPT 第 72 项，Linux data 类型）
- `mrdump` 31,231,992..31,236,087、`flashinfo` 31,236,088..31,240,183（未动）
- unixnu 与 mrdump 之间对齐空隙 1,015,808 B（原 userdata 尾部）

## 2. 当前分区内容

| 分区 | 内容 / sha256 |
|---|---|
| boot_a | 原厂安卓 boot.img `52fd4ff2…` |
| vendor_boot_a | `8b57e34f…`（救砖后的 recovery/vendor_boot） |
| init_boot_a | `e2f19cd2…`（SukiSU 时代保留） |
| dtbo_a / vbmeta_a | `38e289c1…` / `50750421…` |
| boot_b | diag131 UEFI FD `bbe66952…` |
| vendor_boot_b | diag335 payload `9cc8c7b9…` |
| init_boot_b / vbmeta_b | 克隆自 a 槽（`e2f19cd2…` / `50750421…`） |
| dtbo_b | 原厂 dtbo.img `38e289c1…` |
| unixnu | iPadOS root policy 镜像 `34c57fc2…`（9,455,955,968 B），首 4 KiB `bc908a6c…`（已回读校验） |
| userdata | 安卓 /data（显示 96 G，文件完好） |

b 槽已被 LK_AB 标记为 unbootable；当前活动槽 a。

## 3. 双系统分区流程（官方 + 本地适配）

- 上游工具：`UniXNU/scripts/dual_sys`（partition.py / gpt.py / twrp.sh / f2fs-shrink.c）
- 本地适配副本：`UniXNU-tb365fc-work/tools/dual_sys-tb365fc/`
  - 备份 GPT 非标准位置（按 header 的 entries LBA 读取/写回，区域 8 扇区）
  - userdata 后面还有 mrdump/flashinfo（允许尾部存在其他分区）
  - disk GUID 全零、misc/para 低于 first_usable_lba（MTK 出厂特征）
  - `num_entries 71 → 72` 的安全扩展（先验证保留区为全零，再同步双表 count/CRC）
  - 无 TWRP 属性的 vendor recovery（保留 root/设备/GPT/挂载等全部硬校验）
  - /sdcard 与 /data 同为 dm-9 时额外卸载
  - WSL 下调用 Windows `adb.exe` 的本地路径转换；`--confirm` 非交互确认
- helper 构建：`aarch64-linux-gnu-gcc -static -O2 -Wall -Wextra -Werror f2fs-shrink.c`
- 实际流程：`inspect` → `plan --size-gib 10` → `apply`（内核 `F2FS_IOC_RESIZE_FS` 在线缩容；先写备份 GPT 并回读，再写主 GPT 并回读）→ 重启 recovery → `verify` PASS
- 命令与输出：`dual-applied-20261129b\apply.log`

## 4. 槽 b 启动：根因与修复（2026-11-29，已解决引导层）

- 现象：切 b 后无 LK logo/fastboot，上电短暂 PreLoader VCOM 后进 BROM 循环
- 根因：**出厂 b 槽引导固件缺失**。官方 scatter 中 `lk_b`/`gz_b`/`tee_b` 的 `file_name` 均为 `NONE`；设备上 `lk_b` 是 16 MiB 全零（`logo_b`、`spmfw_b`、`sspm_b`、`mcupm_b`、`pi_img_b` 同样全零），preloader 无法为 b 槽加载 LK
- 修复：在 recovery 里将 14 个 a 侧固件分区直接对拷到 b（先校验尺寸，写入后逐项 sha 比对）：
  `lk tee gz spmfw sspm mcupm pi_img dpm scp vcp connsys_bt connsys_wifi connsys_gnss logo`
  现在 b 侧与 a 侧逐字节一致（`lk_b` = `6c4a3f76…`）
- 验证：补齐后切 b，Lenovo logo 正常出现（LK 已运行）
- 注意：**原厂安卓无法在 b 槽启动**——`super` 只含 `_a` 逻辑分区，与引导固件无关；不要用安卓镜像测试 b 槽
- 结果：b 槽已部署 UniXNU 链并**成功显示 UniXNU/UEFI 界面**（2026-11-29）：
  `boot_b`=diag131 `bbe66952…`，`vendor_boot_b`=diag335 `9cc8c7b9…`，
  `init_boot_b`=a 槽克隆 `e2f19cd2…`，`vbmeta_b`=a 槽克隆 `50750421…`，`dtbo_b`=原厂 `38e289c1…`
- 回退安卓：关机后按键进 fastboot → `fastboot --set-active=a`（或等待 LK_AB 自动回退）
- 待办提醒：diag335 的 kernel 仍按 `userdata` 找根，iPadOS 在 `unixnu` 上要等重建 diag336 后才能挂根

### 4.1 2026-11-29 结果：b 槽进入 iPadOS 桌面

- 重建内核（`CONFIG_XNU_BUILD_ARCHIVES=y`，`build-arm-driver.py ShengUfs` 真正重编）后，新 kernel 含 `no unixnu/userdata partition` 等字符串（旧串消失）
- diag336（payload 60,817,408 B，vendor_boot 61,018,112 B）刷入 `vendor_boot_b` 并切 b：
  内核不再 panic；`policy in / pol ok / pol rd in blocks=17095` 表示根镜像策略校验通过；
  `IOSurfaceRoot::InstallMemoryRegions` 等 IOKit 日志出现；随后进入每 10 s 的 TSP 汇总
- **用户确认：iPadOS 桌面已进入**（root 已从 `unixnu` 挂载，用户态启动成功）
- 当前 b 槽链：boot_b=diag131、vendor_boot_b=diag336、init_boot_b/vbmeta_b=a 槽克隆、b 侧 14 个固件分区=a 槽拷贝
- 后续迭代方式：只重建 payload/内核 → 刷 `vendor_boot_b` → 切 b 重启；**不再触碰 userdata/GPT/unixnu**
- 遗留：TSP 事件栈仍全零（触摸未工作），是下一步主攻方向

## 5. 内核适配（源码已改，待重建）

- `drivers/ShengUfs/RootLayout.h`：`findRootLayout` 优先查找 `unixnu`，缺失时回退 `userdata`；GPT 校验逻辑保持不变
- 待办：重建 kernel + payload（建议 diag336），部署到 `vendor_boot_b` 后才能在 b 槽从 `unixnu` 启动 iPadOS
- **在 b 槽启动问题解决前不要部署**

## 6. 风险与规则

- 永不回锁 bootloader（不运行 `flashing lock` / `oem lock`）
- 不触碰 mrdump/flashinfo 等无关分区
- GPT 变更只使用官方 dual_sys（或带前后镜像 + 回读校验的工具）；**禁止手写 num_entries/CRC**
- 每次 GPT 变更保留 primary/backup 原始扇区，写入后必须回读比对
- 关闭 Android OTA 自动更新（避免槽位翻转覆盖 b）
- 数据备份：apply 前未做整盘导出；如需回滚到分卷前，可用 `dual-applied-20261129b` 中的 before GPT + 原 f2fs 数据（数据未被移动）

## 7. 触摸（HX83122B）2026-11-29 进展与硬事实

- SPI3 正确配置（对照 mainline `spi-mt65xx.c` + DTS）：**PAD_SEL=0**（原写 1 是错的）、**CPHA=1**（SPI_CMD bit8，从未设置）、CS 低有效（CS_POL=0）、TX/RX MSB first；CFG2=0x00670067 ≈1 MHz；loopback 写 `5A A5 3C C3` 回读 `c33ca55a` 证明传输可用
- MT6835 pinctrl 寄存器（公开源码 `pinctrl-mt6835.c`）：
  - IOCFG_LM = 0x11B10000；`+0x50` bits 13/14/16/15 = GPIO68/69/70/71 的 IES（输入使能）
  - IOCFG_BM = 0x11D30000；`+0x30` bit14 = INT GPIO4 的 IES
  - 修复前 INT 恒读 0、MISO 恒读 0（输入缓冲未开）；修复后 `TSP pads lm=7affffff bm=ffffffff int=1`
- SPI3 上 ZF 固件下载成功：下载后 `fw_ver=0x42028408`、`vendor=0x16085aa5` 与已知一致；但 **reload_to_active/0x72C0 握手未完成（c6=0000, rl=0）**
- 多字节读的限制：16 B 完整；32/64 B 尾部丢失（约 24 B 后失配）；**71 B 事件栈 pop 全零**——MTK SPI 多包/CS 保持需要按 mainline 的 must_tx/RESUME 语义重写后才有望解决
- 采样教训：从 t=10 s 起 5 kHz 弹栈会饿死单核并触发看门狗 panic（`low/fr≈82 万`）；应边沿触发 + `IOSleep(1)` 让出 CPU
- Skyward（原厂内核+`hxchipset`）正常态：ZF 下载→sense_on→**pin_reset 低 2 ms/高 1 ms**→reload_to_active（读回 0xEC）→轮询 0x72C0；INT 空闲 `in hi`
- 已构建试用镜像：diag335~diag344（vendor_boot_b），当前最新 diag344 = pad 修复 + 原 bit-bang 流程（t=610 s）

## 8. 自动复位与 SPI 多包真相（diag355–diag359，2026-11-30）

### 8.1 无按键自动进 fastboot（已验证）

- PSCI `SYSTEM_RESET` 在 MT6835 上返回未实现；BCB（misc 写命令）被 LK 忽略，不能决定启动目标
- 正确方法：MTK TOPRGU watchdog @ `0x1C007000`
  - `+0x24` 是 syscon-reboot-mode，低 4 位选择启动模式：charger=1、recovery=2、**bootloader(fastboot)=3**、dm-verity=4、kpoc=5、ddr-reserve=6、meta=7、rpmbpk=8
  - `+0x14` 写 `0x1209`（WDT_SWRST 钥匙）立即软复位
- 实测：diag355/356/357/358 均在 TSP 计时 `t=240 s` 时写 mode=3 + 复位，随后**无需按键自动枚举 fastboot**（约 1.5–2 min 后；若 hwProbe 变慢会推迟）
- 日志参数行格式：`TSP args bcb='' d=240 m=3`

### 8.2 SPI 多包上限的真正原因（diag357–diag358）

- 厂商 `hxchipset.ko`（符号未剥离，可从 `/vendor_dlkm/lib/modules/` 拉取反汇编）给出协议事实：
  - 读：`himax_bus_read(pipe, buf, len)` 单次 `spi_sync`，帧 = `F3 <pipe> 00` + len 个 dummy，数据在帧内第 3 字节起
  - 写：`himax_bus_write` 帧 = `F2 <pipe> <addr:4>` + 数据；pipe 命令（addr=0xFFFFDAF1 哨兵）= `F2 <pipe> <val>`
  - 寄存器读序列：`F2 13 31`（burst）→ `F2 0D 10/11`（len>4 自增）→ `F2 00 <addr>` → `F2 0C 00`（读方向）→ 上述读帧
- mainline `spi-mt65xx.c` 的 FIFO 语义：每包最多 32 B，**CS 由 `SPI_CMD_PAUSE_EN`(bit4) 保持**，包结束 `STATUS0(0x1c) bit1` 暂停，后续包用 `RESUME`(bit1)，消息结束清 `PAUSE_EN` + `RST`(bit2)
- diag357 让读与写都走该保持 CS 路径：**16/32/64 B 回读全部正确**（24 B 上限消失）——证明此前 32/64 B 截断是“包边界 CS 撤销”所致，而不是芯片限制
- 但同一路径用于 512 B ZF 写入时芯片会失联（此后全 0、INT 全无）：写必须回到逐包 `ACT` 的旧流程
- diag358（读保 CS、写 ACT）：ZF 下载后芯片存活（`fw=42028408`、`rd2 rs=1/1 v=0200`、`ra=101/01ec`），但随后读又退回 24 B、`l5 w71 m16=25`——原因是 **ACT 路径没有收尾复位**，`0x20` 状态是锁存位，下一包/下一消息在控制器未结束时就开始，CFG1 被中途改写
- 结论（diag359 起）：**所有消息结束都做 `RST` 脉冲（与 mainline `set_cs` 撤销一致）**；读保持 CS；写节流在 `0x20` 与 `STATUS0 bit0` 两种完成位之间实测择优（suite A/B）
- C072 未发布仍未解决：`reload_to_active` 已成功读回 `EC 01`，但 `0x100006C0` 始终 0；厂商 `himax_mcu_set_reload_cmd/program_reload/reload_disable` 与 `sense_on`（读 `0x9000005C`→10 ms→reload→`F2 31 31`）是可对照的下一步

### 8.3 事件栈现状

- diag356/358：芯片活着时 INT 约 9 次/秒（`evsum low≈45–50`），但 68 B 弹栈为全零；diag357 芯片失联时 INT 为 0
- 厂商事件栈就是裸 pipe 读 `F3 30 00 + 68 dummy`（`hx83122_read_event_stack` 无额外命令），68 B = `(max_pt + raw_cnt_max + 2) * 4`

### 8.4 diag361–diag362：ZF 镜像字节级正确、C072 首次出现

- 多包**写**的规律：`ACT` 逐包可写但状态位锁存无法节流；CS 保持（PAUSE）能写测试 RAM 但写 ZF 固件区会让芯片失联；固定延时节流仍不可靠
- 最终采用：**所有写入拆成 16 字节数据的单包消息**（`F2 00 addr` 6 B 头 + 16 B = 22 B，一包），读保持 CS
- diag362 结果：
  - `TSP len4 16/16、32/32、64/64、71/71`（68 B 那项偶发 m=0，后续复测）
  - ZF 回读比对 **`w12=0`（FW 129024 B 全对）、`w14=0`（配置 27632 B 全对）**
  - `zf wf c6=72c0` → **`0x100006C0` 首次发布 C0 72**；`zf2 … rl=1 c6=72c0 up=1`
  - 随后自写的 reload2（二次 pin reset + 重载）把状态打回 `c6=0`，因此 diag363 起默认**跳过 reload2**（`zf-reload2=1` 可恢复）
- 复位准时（uptime 531 s 左右进 fastboot），`err=1` 以内

### 8.5 diag363–diag364：触摸事件链就绪（待真实触摸验证）

- diag363（跳过 reload2）：`id3b … c6=000072c0` 稳定保持；FW 版本 `42028408`、vendor `16085aa5`、`w12=0、w14=0`
- **68 B 事件帧读取正常**：同一构建内重复两次均 `m=68`（此前一次 m=0 为偶发）；`TSP len4 71/71`
- 空闲时 FW 只上报一次全 `0xFF` 帧（`sp3 f=1 cnt=0 n=0`），INT 不再以 ~9 Hz 空转——C072 运行态下 INT 现在是真正的触摸中断
- diag364 起 `spi3EventThread` 已接现有解码与 `native_touch_publish`：INT 低电平期间持续弹 68 B 帧，校验和 `sum&0xff==0`、点数在 `frame[52]`，x/y 大端，`touch-rotate` 映射后发布 HID
- 待办：用户触摸时观察 `TSP sp3 f=… cnt=… n=…` 与 summary `tx=frames/reports`；若坐标异常，按原始帧（`r=` 前 8 字节）校准偏移
- 已知写入限制仅用于诊断项：多包 71 B 写仍会在第 3 包丢数据（`l5 w71 m16=25`），正式流程已全部改为 16 B 单包写，不再受影响

## 9. CPU / 内存 / 启动耗时（2026-11-30 晚）

- 硬件：MT6835（天玑 6400），**8 核** = 6×Cortex-A55（MPIDR 0x000–0x500）+ 2×Cortex-A76（0x600/0x700）；**8 GB** 内存（Android `MemTotal 7,969,296 kB`）
- diag368（`sheng-smp=1`）实测：`TSP smp mem=0MB step=0/7/7/7/0/0/0/0` —— 只起了 **CPU0–3 共 4 核**
- 根因：内核按 `ARM64_BOARD_CONFIG_BCM2837` 构建（XNU 基线配置），该 board config 里 `MAX_CPUS 4`、`MAX_CPU_CLUSTERS 1`；XNU 的 CPU 拓扑只登记 4 个，`ml_get_cpu_number()` 对其余 MPIDR 返回 -1，`ArmCpu::probe` 因此跳过 4–7 号核
- 已改：`board_config.h`（feed 与 `.cache/xnu-work` 两处）BCM2837 段 `MAX_CPUS 4→8`（cluster 仍 1，全部按 SMP 单簇处理，`HAS_CLUSTER=0`）；diag369 全量重编译中
- 内存打印：`ml_get_booter_memory_size()` 在该端口返回 0；改用 XNU 全局 `mem_size`（`osfmk/arm64/arm_vm_init.c`，非 static）输出 `mem=…MB`
- 启动慢的事实：`SpringBoard` 在 lateLoop `t≈110`（≈2 分钟）就 dexec，但桌面可交互要在 ~20 分钟后 —— 慢在 SpringBoard 启动阶段，疑似**无 GPU 加速的软件合成/渲染**与根盘窗口 I/O，而非单纯核数
- 已顺带去掉 `-v`、`-enable_kprintf_spam`（board.toml），减少启动刷屏

### 9.1 8 核实验结论（失败，已回退）

- 把 BCM2837 段 `MAX_CPUS` 改 8 后全量重编（汇编对象也已按新头重编，`start.o/locore.o` 22:56）：内核**在 UEFI 交接后立即挂死**，持久日志无任何新行（kprintf 未初始化），屏幕停在 UEFI 彩条
- 用同一内核分别试了 `sheng-smp=1`、`sheng-smp=0`、以及去掉 entry/console 补丁，全部同样卡住 → **不是 SMP，也不是补丁**，是 MAX_CPUS=8 内核本身早期问题
- 已回退 `MAX_CPUS` 4 并全量重编；8 核需要后续单独排查（干净重编 / 专用 board config / start.s 与 pmap 静态布局），不能直接改一个宏就上
- 内存：硬件 8 GB；`ml_get_booter_memory_size()` 在该端口为 0，改用全局 `mem_size`（新内核会打印 `TSP smp mem=…`）；启动慢的主因不是核数（4 核时用户体感同样慢），更像无 GPU 加速的 SpringBoard 软件渲染/根盘 I/O

### 9.2 主屏“抖动/减号”= 长按误判（diag373 修复）

- 症状：轻点/滑动被识别成长按，主屏所有图标出现减号（iOS 编辑模式）
- 日志证据：按下/抬起帧都在发（`cnt=1` 后跟 `cnt=0`，`tx` 计数成对）；但**只要漏掉一次抬起帧，HID 手指就会一直按住**，之后所有触摸都被当成拖动/长按
- 修复：事件线程加 **50 ms 静默自动抬起**——按住/滑动时固件帧率 ~120 Hz，不会误抬；抬手后若抬起帧丢失，则以最后坐标补发 tip-up
- 同时把无 GPU 加速的启动瓶颈列为下一步：用墙钟打点量化 UEFI→内核→SpringBoard→锁屏→桌面各阶段

## 10. 启动慢的真正主因：XNU 只有 1.38 GB 内存（2026-12-01）

- 新内核的墙钟打点正常：`TSP ev t=60 up=64 … t=590 up=594`，t 与真实时间几乎无漂移；`SpringBoard` 在 `t≈110`（约 2 分钟）就 dexec
- **`TSP smp mem=1382MB`**：XNU 实际只拿到 1.38 GB（硬件 8 GB）——来自 `board.toml` 的 `owned_memory_size = "0x56600000"`（1449 MB）
- 机制：`drivers/DarwinBoot` 按 `chosen/darwinboot-memory-size` 在 UEFI 内存图里找**一段连续 conventional memory**，用 `AllocatePages(AllocateAddress)` 分配为 XNU 的 “owned window”；XNU 的 `mem_size` 就等于这个窗口。窗口合法范围 256 MiB–8 GiB、2 MiB 对齐
- 实验：
  - 4 GiB（`0x100000000`）：分配失败，UEFI 菜单显示 `'UniXNU' returned: Out of Resources`（没有 4 GiB 连续块）；失败时 DarwinBoot 会在屏幕顶部画 `NO WINDOW / BIG RUN / FREE …` 内存段诊断
  - 2 GiB（`0x80000000`）：diag376 已构建待测
- 影响判断：iOS 17 在 1.38 GB 下内存压力极大，换页全部落在我们较慢的根盘窗口读路径上——这比核数更可能是“到桌面要 20 分钟”的主因
- 备注：`-enable_kprintf_spam` 是 kprintf 输出到 msgbuf 的开关；去掉它会让持久日志为空。静默方案应为“保留 kprintf、去掉控制台大字号绘制补丁”

### 10.1 内存窗口实测与滑动修复（2026-12-01 下午）

- 实测：`owned_memory_size` 1.38 GiB → **2 GiB 成功（mem=2048MB）** → **3 GiB 成功（3072MB）** → **3.5 GiB 成功（3584MB）**；4 GiB 失败（无连续块，UEFI 返回 Out of Resources）
- 3.5 GiB 下 iOS 能正常到锁屏/桌面；截图里 home screen 已出现，但小组件仍是白色占位块（渲染/资源加载仍慢）
- 触摸滑动问题：日志显示锁屏滑动时 61 帧、24 次上报，但**空栈 0xFF 读取被当成抬起**，一次滑动被拆成一串点按 → 锁屏上滑无效
- 修复：**空帧不再触发抬起**；只有“校验和有效且 count=0”的帧或 50 ms 静默才发 tip-up（diag380 已包含，待用户实际滑动验证）
- 3.5 GiB 是当前可用上限附近（4 GiB 无连续块）；后续启动速度应从渲染/I-O 侧继续找

### 10.2 EINT 锁存修复：触摸真正工作（2026-12-01 晚）

- 实测 `low=9 ls=9 fr=9`：用户做了几十次手势，2 ms 引脚轮询只采到 9 次 INT 低电平 —— **INT 是短脉冲，轮询几乎必漏**
- 固件是高频上报（EINT 修复后滑动一次抓到 2605→4105 帧），此前 iOS 只能看到偶发“静止按下”
- 修复（diag387）：MT6835 GPIO4 = **EINT4**，instance 2（`eint-s` @ **0x11DE0000**），按 generic mtk-eint 寄存器布局配置：
  - `0x0C0` mask_set、`0x1C0` sens_clr（边沿）、`0x380` pol_clr（下降沿）、`0x400` dom_en=0xffffffff
  - 事件线程轮询 `STAT(0x000)` 位4 → 立即 `ACK(0x040)` → 连续排空事件栈（数据帧间 1ms，空帧 6ms）
- 结果：滑动期间 `fr=4105 tx=4105 h=4096`，触摸完全工作；剩余问题仅为坐标映射（左右↔上下对调）
- 坐标：原始 x 即横屏水平轴（横向滑动 raw x 到 ~15000），正确映射为 identity（`touch-rotate=0`），diag388 验证中
- 另：`edge::install`（IOHIDEventDriver vtable 包装）已加 `touch-edge` 开关（默认关），排除其干扰
