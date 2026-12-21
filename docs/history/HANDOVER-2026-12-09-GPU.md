> **历史快照，不可照做。** 旧分区和槽位说明已失效。禁止刷写 Android A 槽或覆盖 userdata。参见[当前状态](../../README.md)。

# HANDOVER 2026-12-11 — TB365FC GPU：GPU 写入已实证上屏 / 合成内容为何是不透明黑

接手对象：联想小新 Pad 12.1 (2025) / Lenovo TB365FC，MT6835 + Mali-G57 MC2 (JM, arch 9)。
目标系统：iPadOS 17.7.11 (21H461)，XNU 10063.141.1。
本轮设备只动 **b 槽**：a = Android（有 11-29 备份，未再改动），b = 各 diag。
**内核 `kernel.macho` 自 614 起未变（`231e48e2f97a98f1…`）**，`auto-bcb-delay` 保留 ⇒
自动复位回 fastboot 的链路始终有效；613–647 全部只改用户态（插件 / bridge / PanVK ICD / payload 参数）。

---

## 0. 最新进展（2026-12-11，diag613–654）

## 0.0 已验证：GPU 写入的内容可以上屏（630 纯绿 / 631 纯蓝，三方一致）
- **630**（强制绿清屏 + 跳过 draw）：面板整屏纯绿持续 8 分钟；
  `pass-end id=1/2 draws=0 clear=ff00ff00`、`wb … nz=66065/66065 mid=ff00ff00` 网格全 `G`、
  内核 `dscan … nz=32768/32768 px0=pxmid=ff00ff00`。
- **631**（强制蓝清屏 + **保留** draw）：面板纯蓝（照片），内核 `dscan px0=pxmid=ff0000ff nz=32730/32768`，
  `pass-end id=1/2 draws=2 clear=ffff0000`（偶发 17/28/35）。
  → **蓝底几乎未被覆盖**：合成 pass 实际只落地极少量绘制，**层树基本是空的**；
  631 照片中央曾出现一个 GPU 画出的小深色方块（632 同配置下没有，说明是瞬态元素）。
- 因此卡点已从"GPU/显示链路"彻底收敛为：**backboardd 合成时拿不到（或没有）内容层**。

## 0.1 本轮踩到并修掉的两个自伤错误
1. **强制清色必须写在附件拷贝之前**：`renderCommandEncoderWithDescriptor` 里
   `pass.colors[i].clear` / `out.load` 由 `for(unsigned i=0;i<8;i++) attachment(...)` 从
   `MTLRenderPassDescriptor` 拷出；628/629 把改写放在该循环之后，于是"跳过 draw 生效、清色从未生效"
   （629 `wb id=1/2 nz=0` 连清屏色都没有）。630 起已移到循环之前并补 `storeAction=MTLStoreActionStore`。
2. **`startDumpFromBootArgs()` 里存在提前 return**：`if (!bootArgValue("mali-dump"…)) { …; return; }`
   位于函数中段，632 的 dump setenv 放在它之后 ⇒ 全部无效（632 零 dump 输出）。
   633 起把 setenv 移到函数开头（`char value[256];` 之后）。
3. **dump 时间窗必须贴着复位点**：msgbuf 环只有 512KB（`rounds=95` ⇒ 约 10 秒覆盖一轮），
   窗口设在 300–330s 会在取日志前被冲掉；633 改为 **860–895s**（`auto-bcb-delay=900` 之前）。

## 0.2a 633/634 的新事实与两处修正
- **渲染服务器会在 t≈661s 挂住**：633 日志尾部最后一条状态行是 `K89 t=661.826s`，伴随
  `shim STUCK pid=444 / pid=447`；`status: G commit-to-complete n=93 total=18957ms max=1552ms mean=203842us`
  ⇒ 每帧 200ms 级、会话约 11 分钟后停摆。**634 起把 `auto-bcb-delay` 从 900 改为 420**（仅 payload 参数，
  内核不变），使采样窗口落在挂死之前，同时缩短单轮周期。
- **合成内容量已量化**：`status: K<idx> t=… rp<passes> dr<draws>` ⇒ 稳定在 **`rp1 dr2`～`rp1 dr9`**
  （每帧 1 个 render pass、2–9 次 draw）。SpringBoard 全会话仅 **4 次** GPU 提交（内存 65→121MB，进程存活）。
  壁纸表面内容真实且在变化（`J120.HEIC '420f'` 两次采样网格不同），但合成底几乎不被覆盖
  ⇒ **卡点是"层内容没有进入合成"，不是 GPU/显示链路**。
- **dump 无输出的真正原因是输出汇**：`dumpReadback()` 原先用 `fprintf(stderr,…)`，而 backboardd 的 stderr
  并不通向内核控制台（633/634 设了环境变量也一行不出）。635 起改为 `native_bridge_metal_klog_raw()` 打印
  （本文件其它行都走这条通道）。
- 读数更正：`samp tex … fmt=500 nz=403/8429` **不能**证明壁纸纹理为空 —— 我对 YCbCr 两平面纹理按 4 字节/像素
  取样本身不成立。判断纹理内容请以 `wb`（按表面）与 635 的按 draw 转储为准。


## 0.2d 635 改变了诊断方向（重要）
635 修好了 dump 的输出汇（`klog_raw`），拿到两类数据：

1. **backboardd 整段会话只提交约 21 个 command buffer**（`dump cb 1…21`、`status: K` 最大 21）——
   画面静止时 CA 不提交，这是正常的按需重绘。
2. **但这些帧里有大量真实绘制**：`rp/dr` 分布为
   `rp1 dr2`×53（空闲帧）、**`rp7 dr36`×28、`rp6 dr77`×25、`rp6 dr93`×14、`rp11 dr73`×13、`rp12 dr66`×9** 等。

⇒ 结论修正：**CA 确实在合成 36–93 次 draw 的丰富帧**，并非"层树为空"。
而 631/633 的面板只有"蓝底 + 一个小方块"，说明**这些帧的产物没有到达我们观测/强制清色的那块显示面**，
或到达后被别的路径覆盖。

3. 同时 `dump cb N: 0 targets` 说明目标收集被过滤空了：`dumpTargets` 只在
   `NATIVE_METAL_DUMP_SAMPLED` + `NATIVE_METAL_DUMP_SIZE` 满足时填充（`attachment()` 只进 `_surfaces`，不进 `dumpTargets`），
   所以按 draw 的纹理明细行也不会出现。要用这条路需同时设 `DUMP_SAMPLED` 与 `DUMP_SIZE`。

**636 的做法**：撤掉强制底色（恢复真实画面），新增**显示面秒级监视线程** `framebufferWatchThread`
（只读采样 8×8 网格，变化才打印 `fbmon id=… nz=… <grid>`；绝不写表面——写只读映射是 627 的 SIGSEGV 根因）。
它给出"送显表面内容随时间的变化"，与面板实际显示对照，即可判定断点在合成侧还是送显侧。


## 0.2e 其它已确认事实
- 631 另有 **16 次作业提交失败 `md sub FAIL … kr=e00002ca`（kIOReturnNoDevice）**，
  原日志无 pid，无法归属进程；632 起 shim 的该日志已带 `pid=`（`native_drm_darwin.c`，用户态）。
  内核 `sSubmit` 本身只返回 NotReady/BadArgument，故 0xca 来自调用层，待 pid 归属后再查。
- 632 观测到显示面被后续 pass 当作**源**采样时是满屏有值的：
  `samp tex 1600x2560 fmt=80 nz=8534/8534 rgb=8534 id=2 lbl=com.apple.coreanimation.framebuffer-surface`
  （即 ping-pong 读上一帧），而 `…image-client-storage` 层纹理读回仍为 0。
- 本插件（NSBundle 后期加载）的 `__DATA,__interpose` 对 `MGCopyAnswer` 之外的符号**无效**：
  `IOSurfaceCreate`、`IOConnectCallStructMethod`、`IOConnectCallMethod` 四处探针全程零日志；相关死代码已删。


## 0.2f 636：显示面整段会话为空（监视线程，只读）
`framebufferWatchThread` 每秒采样一次，60 行全部是
`fbmon id=1 1600x2560 nz=0/4096 kkkk…` —— **CA 自己的帧从未写入这块显示面**；
同轮 `dswap sub=14 acc=14 rej=0`、`dscan … pxmid=ff000000`（拷进去的是空帧）、0 崩溃。
而 630/631 的强制清色能把**同一块**表面写满 ⇒ 写入通道没问题。

结合 635（`rp6 dr93`、`rp7 dr36` 等丰富帧）⇒ **那些 draw 落在别处（离屏纹理），
"离屏 → 显示面"的收尾一步没有发生**：要么 CA 用的是 blit/resolve 而我们这条路径失败，
要么显示附件被以 `MTLStoreActionDontCare` 存储（结果直接丢弃）。

## 0.2g 637 的两枚探针（正在跑）
1. `pass-target` 加上 **`load=`/`store=`** 与纹理标签，上限 12→400
   （`store=2` 即 DontCare 会一眼看出）；
2. 新增 **`blit->surf`**：`copyFromTexture:toTexture:` 与 `copyFromBuffer:toTexture:` 的目标若是表面，
   记录 `kind/t/origin/src 尺寸/表面 id/texfmt/ok|FAILED`，上限 60。
本轮只有 14–21 个 command buffer，日志量极小，环形缓冲（约 10 秒一轮）足以留住。



## 0.2h 637 排除两种猜测，断点收敛到 draw 本身
- `pass-target id=1/2 … **load=1 store=1** lbl=com.apple.coreanimation.framebuffer-surface`
  ⇒ 显示附件是 **Clear + Store**，**不是** `MTLStoreActionDontCare`，不存在"结果被丢弃"。
- **`blit->surf` 零行** ⇒ CA 从不以 blit 方式写入显示面；它就是直接渲染并存储。
- 于是"显示面为空（636）+ 帧里有 36–93 次 draw（635）"只剩一种解释：
  **draw 执行了但没有写出可见像素**（几何被视口/裁剪排除、着色器输出为 0、或采样到的纹理为空）。

## 0.2i 635/637 的 dump 为何只有头行（已修）
`dumpLine()` 受 `dumpTimeOpen()` 时间门约束，而 `dumpReadback()` 的头行**不受**该门约束。
635 把窗口设在 412:416 秒，但 backboardd 只在画面变化时提交（整轮仅 21 个 command buffer），
窗口内没有提交 ⇒ 只有头行、没有 draw 明细。
638 起时间门放开（`NATIVE_METAL_DUMP_TIME=0:1000000`），`DRAWS=1:4`、`DRAWS_TEX=1`、`WORDS=4`；
总量很小（每 pass 前 4 次 draw，整轮 21 个 cb），环形缓冲足以留住。


## 0.4 ★★ 黑屏总根因（638 完整通告，639 修复验证中）
```
[metal2vulkan-degrade-shadowed-texture] a 2D BGRA8Unorm texture of 1600x2560 over a buffer at offset 0
with rows of 6400 bytes: the buffer is a no-copy buffer, and the device makes no linear image of the texture:
the device's image format query reports no linear image of VK_FORMAT_B8G8R8A8_UNORM,
usage TRANSFER_SRC|TRANSFER_DST|SAMPLED|COLOR_ATTACHMENT, flags MUTABLE_FORMAT_BIT **for host allocations**;
and the device's image format query reports no DRM_FORMAT_MOD_LINEAR image of VK_FORMAT_…
```

**含义**：PanVK 对**宿主导入内存（`VK_EXT_external_memory_host`）不支持创建 linear image**。
因此即使行距完全正确（6400 = 1600×4），metal2vulkan 仍会给**每一块 IOSurface 纹理**建 shadow 图像：
GPU 的像素留在运行时私有图像里，**IOSurface 自身页面永远拿不到内容** ⇒ 送显为空 ⇒ 黑屏。

**与本轮改动的因果关系**：
- 622 打开 host-memory 扩展 → 表面导入改为零拷贝（623）；
- 623 我据此加了 `aliased` 判定，认为"零拷贝无需写回"，**恰好关掉了 616 起唯一有效的补救路径**
  （`nmb_texture_get_bytes` 会把 shadow 的像素拷回）；
- 于是 636/638 的显示面整段会话 `nz=0`，而 630 的强制清色能落盘（那轮走的是写回）。

**639 的修复**：`surfaceWriteBackTexture` 不再以"是否零拷贝"决定是否写回，改为**无条件** `getBytes` 写回
（`const bool aliased=false;`），并保留 memcpy 兜底。验证指标：
`wb … id=1/2 … get` 的 8×8 网格应出现非均匀分布；`fbmon` 应随之变化；`dscan` 的 `nz`/`pxmid` 同步。

**后续真正该做的（比写回更根本）**：让 PanVK 能对 host 导入内存创建 linear image
（`panvk_get_physical_device_format_properties` 对 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT`
的 image 支持位），或让运行时对"宿主 buffer + 纹理"走 **DRM 格式修饰符线性图像 + 直接绑定宿主内存**；
否则每帧都要 shadow 拷进拷出，既慢又依赖写回。


## 0.5 ★ 崩溃真因（此前被我误记为旋转代码）：诊断采样越界读
627/628/639/640 的 `native-metal crash: signal 11 … finish+0x1a8` 与 640 的符号化一致，
但**根因不是 diag627 的 `rotateFramebuffer180`**（它确实也越权写，但删掉后崩溃仍在）。
真正越界的是**我自己的诊断采样**：

```c
const size_t bpp=(fmt==0x26424741||fmt==0x42475241)?4:8;      // 非 BGRA 一律按 8 字节/像素“猜”
for(size_t i=0;i<px;i+=step){ const uint32_t v=sp[i*bpp/4]; … }  // px = sw*sh
```

`'420f'`（YCbCr 4:2:0）实际约 **1.5 字节/像素**，按 8 估 ⇒ 3416×3416 会读到 **≈93 MB**，
而该表面映射只有 ≈17.5 MB ⇒ 越界读 SIGSEGV。`mid=(sh/2)*row` 同样可能越界。
`fbmon` 监视线程有相同写法，同样已加边界（按 `IOSurfaceGetAllocSize/4` 收敛）。

**教训**：诊断代码里的“按四cc 猜字节数 + 整幅扫描”必须始终以 `length`/`allocSize` 为界；
否则崩溃会被误归因到被测功能上（本次就误判了一轮）。

## 0.6 SpringBoard 在反复重启（很可能是上述崩溃的下游后果）
640 的保留窗口里 SpringBoard 出现**三个不同 pid**（380、402、415），每次都重新加载插件；
整段会话 SpringBoard 只有 **4 次 GPU 提交**。若 `finish` 的越界读会杀掉持有 command buffer 的进程，
那么 SpringBoard 的反复重启正源于此 —— 这也直接解释了“合成层几乎为空”。
**641（正在跑）**：修好边界后核对三件事 —— 崩溃数是否归零、SpringBoard 是否不再换 pid、
`fbmon`/`wb` 是否终于出现非均匀网格。


## 0.7 ★ 性能塌方的量化与 panvk 侧的根本修复（641→642）
**641（越界读修复后）的量化**：崩溃 0、SpringBoard 只剩 **pid 28 一个实例**（不再重启）—— 但
`dswap` 整段会话只从 0 涨到 **11**，且
```
status: K17 t=275.305s rp12 dr69 kpx12493 ctc=1082328us
status: K16 t=272.094s rp0  dr0  kpx0     ctc=2048781us
status: vkpipe n=56 failed=0 total=2682ms max=212ms cache hit 0 miss 111
```
⇒ **单个 command buffer 的 commit-to-complete 要 1–2 秒**。每帧 12 个 pass、69 次 draw 本该十几毫秒，
慢就慢在 **shadow 图像**：因为运行时无法把表面别名成 linear image，每帧要把 16 MB 级像素**拷进再拷出**多次。
这同时解释了"合成层几乎为空"——不是没层，而是**根本来不及画**。

**根因定位到 panvk 的一处答复**（`src/panfrost/vulkan/panvk_physical_device.c`，
`panvk_get_external_image_format_properties`）：
```c
const VkExternalMemoryHandleTypeFlags supported_handle_types =
   VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT |
   VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;      // 缺 HOST_ALLOCATION
```
对 image 的外部内存查询因此对 host 分配返回 `VK_ERROR_FORMAT_NOT_SUPPORTED`，
metal2vulkan 只能给每块表面纹理建 shadow（即 638 那条完整通告的含义）。

**642 的修复**（用户态 ICD，内核不变）：
1. `supported_handle_types` 加入 `VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT`；
2. host 分配时只报 `VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT`（host 不可导出；
   `DECODABLE` 在本树头文件里属于 Flags2，直接引用会编译失败）；
3. 返回值中 host 情形下 `exportFromImportedHandleTypes=0`、`compatibleHandleTypes` 只含 host。
重建命令：`在 ICD 构建目录（meson build dir）里 ninja src/panfrost/vulkan/libvulkan_panfrost.dylib`
（注意：`ninja vulkan_panfrost` 目标名不存在；且**编译失败时 mk 脚本仍会用旧 dylib 打包**，必须先看编译结果）。

**642 的判据**：`shadowed-texture` 通告应大幅减少乃至归零、`ctc` 应从 1–2 s 降到几十 ms、
`dswap sub` 应重新增长到数百、`fbmon`/`wb` 的显示面网格应出现非均匀内容。
若 image 创建改为报错（`CreateImage` 失败），则说明还需在 `panvk_CreateImage` 里支持绑定 host BO 的线性布局。


## 0.8 642 的结果：panvk 修复生效一半，卡点最终收敛为"源纹理是黑的"
**生效的部分**：
- 内核 host 导入正常：`d2ih ok addr=10d000000 bytes=16449536 va=1510000`；
- **`1600x2560` 的 shadow 通告归零** ⇒ 显示面已直接别名宿主内存；
- 剩余 shadow 只发生在**小纹理**上，通告文本已变成新的原因：
  `its linear image for host allocations lays rows 2432 bytes apart … Metal wants 2400`
  以及 `the driver refuses a DRM_FORMAT_MOD_LINEAR image for host allocations with rows 2400 bytes apart (ERROR_INITIALIZATION_FAILED)`
  ⇒ 下一步可修两点：让 panvk 线性图像接受调用方给定的 16 对齐行距（而非强制 32 取整），
  或让 `VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT + host 分配` 的显式修饰符创建不被拒。

**未解决的部分（真正的卡点）**：
- `fbmon id=1 nz=0` 依旧，但 641 已给出更准的读数：
  `wb #15 get id=9 fmt=42475241 1600x2560 nz=66065/66065 rgb=0 mid=ff000000`
  ⇒ **显示面被完整写入了，只是写进去的是"不透明黑"** —— 层确实被绘制，颜色是黑。
- 于是问题从"像素没落到表面"进一步收敛为：**着色器采样到的源纹理本身没有像素**。

**643 的探针**：在逐 draw 转储里，对每个被绑定的 fragment 纹理**实际取样其像素**
（`nmb_texture_get_bytes` 读前 32 行，统计非零字数与首个非零字），打印
`dump tex f<fmt> WxH <mode> read=ok|FAILED nz=…/… first=…`。
这会直接指出是哪些源为空（图标？字形遮罩？壁纸？），以及是否连读回都被拒。


## 0.9 643 的点名结果，以及"性能数字被我自己污染了"的更正
**643 的逐 draw 纹理取样（120 行，0 崩溃）**：
```
dump tex f70  120x120 nocopy  read=ok    nz=3562/4096   first=12081207   ← 图标有内容
dump tex f1   531x55  nocopy  read=ok    nz=1408/17408                   ← 字形遮罩有内容
dump tex f1   672x270 nocopy  read=ok    nz=300/21504
dump tex f80  32x32   own     read=ok    nz=1024/1024  first=4a5462c2    ← 离屏目标有内容
dump tex f500 3416x3416 surface read=ok  nz=3914/109568                  ← 壁纸稀疏但非空
dump tex f80  600x600 nocopy  read=ok    nz=0                            ← 该客户端图像为空
dump tex f80  176x64 / 64x64 / 114x134 / 631x339 own  read=FAILED        ← 离屏目标读回被拒
```
⇒ **多数源纹理是有内容的**，"源全空"的假设不成立。

**行距限制是硬件性的，不是缺陷**：`pan_linear_or_tiled_row_align_req()`（`src/panfrost/lib/pan_layout.h`）
对 arch≥7 的默认线性行对齐是 **64 字节**，故 Metal 的 2400 行距（600×4，仅 16 对齐）只能取整到 2432，
这类纹理必然 shadow。Apple GPU 允许 16 字节对齐，是我们这代 Mali 不行 —— 属可接受边界。

**重要更正：642/643 的 `ctc` 1–9 秒主要是诊断自身造成的。**
那些 `status: K16 t=272s rp0 dr0 kpx0 bl1 ctc=2048781us` / `K18 … ctc=8891689us` 的行
**pass=0、draw=0、blit=1** —— 它们是 `dumpReadback()` 为回读每个目标而建立的**插件自己的 command buffer**。
643 又把逐 draw 的纹理取样全打开，回读量更大。所以端口的真实帧率至今没有被干净地测过。

**644（正在跑）**：关掉全部 dump（`NATIVE_METAL_DUMP_*` 注释掉），保留零拷贝别名、无条件写回、`fbmon` 监视，
测真实指标：`dswap sub` 增长速率、`status: K` 的 `ctc`、`fbmon` 网格是否出现非均匀内容。


## 0.10 644（关闭全部诊断回读后的干净测量）
```
dswap  sub=15 acc=15 rej=0            ← 420 秒只有 15 帧（≈1 帧/28 秒）
status: G commit-to-complete n=16 total=9134ms max=1681ms mean=570895us
status: K7 t=257s rp1 dr5  kpx4000 ctc=525239us     ← 5 次 draw 也要 525 ms
status: K9 t=267s rp13 dr58 kpx12275 ctc=518895us
status: J surface cache n=54 bytes=760070016 us=142309 max=26514
crashes=0  md sub FAIL=0  shadowed-texture=37
```
⇒ **性能确实是硬约束**（不是诊断造成的）：平均 **570 ms / command buffer**。

**最可疑的开销**：`flushSurfaces()` 在每次提交时对**该 cb 触及的每块表面整幅**做 `dc civac`。
本板表面是 16–32 MB 级，54 次导入累计 760 MB 字节；整幅清理按每 64 字节一条指令计算，
每帧就是数十万条 `DC CIVAC`，与 570 ms 的量级吻合。
（注：上游 `AdrenoMetal` 同样整幅清理，但它的 Turnip 路径与 iPadOS 27 的 `sys_dcache_flush`
只是屏障——见本文件 1418 行的旁注；我们目标是 iOS 17，所以真的在做维护。）

**645（正在跑）的 A/B**：`kSurfaceFlush=false`，只去掉每次提交的整幅清理，
**保留**写回路径里针对实际写入字节的那次清理。判据：
`status: G … mean=` 是否显著下降、`dswap sub` 是否明显增长、
`fbmon`/`wb` 是否仍正确（若内容开始错乱，说明该清理对本板是必需的，需改成按脏区维护）。

**仍存的观测盲区**：`own`（运行时自建的离屏渲染目标）纹理 `getBytes` 返回 `FAILED`，
因为 `framebufferOnly` 使运行时不给它 `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`。
要看到各层离屏渲染结果，需要改 bridge/运行时放宽 usage —— 这是"为什么最终是黑"的最后一块未知，
排在 645 的帧率结论之后做。


## 0.11 645 否定结果 + 对"慢"的重新理解
**645（关闭每次提交的整幅表面 flush）与 644 几乎完全相同**：
```
644: dswap sub=15 acc=15 | ctc mean=570895us | total=9134ms n=16
645: dswap sub=15 acc=15 | ctc mean=571032us | total=9136ms n=16
```
⇒ **整幅 `dc civac` 不是瓶颈**，该假设被证伪（`kSurfaceFlush=false` 已保留，因为它至少无害）。

**重新理解这组数字**：420 秒里总共只有 **16 次提交、15 帧**，`total=9136ms` ——
系统绝大部分时间是**空闲**的，不是"画太慢来不及"。也就是说：
**没有东西要求重绘**，而不是重绘跟不上。

**645 的 `dexit` 65 行**经核对主要是正常启动进程（`ngpu-init/fsck/mount/seputil`）与
`fairplayd.A2`×19 之类的守护进程重启，**SpringBoard 不在其中**（已稳定为单实例）。

**唯一剩下的未知**：各层的**离屏渲染目标**里有没有像素 —— 643 显示这些 `own` 纹理
`getBytes read=FAILED`，因为 `framebufferOnly` 的纹理拿不到 `VK_IMAGE_USAGE_TRANSFER_SRC_BIT`。

**646（正在跑）**：
1. 前端 `textureDescriptor()` 在 `NATIVE_METAL_FORCE_READABLE` 下强制
   `usage|=ShaderRead`、`framebuffer_only=0` ⇒ 离屏目标可被读回；
2. 重新打开逐 draw 转储（本轮目标是内容，不再看帧率；已知回读会放大 `ctc`）。
判据：`dump tex … own read=ok nz=…` —— 若离屏目标**有**像素而显示面仍全零，
断点就在"离屏 → 显示面"的那一步（合成器没有把这些目标画上去）；
若离屏目标也是零，断点在更上游（层内容/绘制本身）。


**(1) 摄像头照片不等于上屏证据。** 00:14 那张"完整 iOS 界面（图标/中文/时钟）"是**假阳性**：图标是
bilibili/快手/夸克/WPS/应用商店/资金中心，并有"点击获取天气"胶囊 —— 那是**这台平板自己的 Android(ZUI) 桌面**
（625 约 00:11 自动复位 → cycle 切 a 槽 → 00:12 起 Android）。所谓"画面旋转 180°"只是平板相对相机放反。
据此加的 180° 旋转在 627 造成 SIGSEGV（`-[NBCommandBuffer finish]+0x1a8`），已删除。
暗场下摄像头只会给出 `YAVG≈45-50 / SATAVG≈4-5` 的噪点，**不能**用来判断有无内容。

**(2) `dscan` 是有效的上屏证据（先前判断已更正）。** diag630 里内核 `dscan` 与用户态 `wb`、摄像头三者一致：
`dscan … nz=32768/32768 px0=ff00ff00 pxmid=ff00ff00` 对应面板纯绿。
628/629 之所以 `dscan` 全零，是因为**拷进扫描缓冲的帧本身就是空的**，不是采样地址无关。
（注意 `bright` 阈值偏严，纯绿时仍报 `bright=0`，应看 `nz` 与 `px0/pxmid`。）
判断"是否上屏"的三件套：**摄像头（仅亮内容可信）+ `dscan` 的 `nz`/`px0`/`pxmid` + 用户态 `wb` 网格**。

## 0.12 646：合成器画满了整屏，但画的是"不透明黑"
```
wb #17 get id=9 1600x2560 nz=66065/66065 rgb=0 mid=ff000000   网格全 k
dscan nz=23926/32768 pxmid=ff000000
pass-end id=1/2/9 draws=1..39（存在 31-draw 的最终 pass）
```
⇒ 显示面被**整屏写满**：每个采样字非零、RGB 全 0、alpha=255 ⇒ **不透明黑**。
而源纹理确有内容（图标 `120x120 nz=3562/4096`、字形 `531x55 nz=1408`、`315x41 nz=3404`、
`32x32 own nz=1024/1024`）⇒ "源全空"假设也被否证。

**同时否证的两条**
- `NATIVE_METAL_FORCE_READABLE` 无效：`176x64/64x64/114x134 own` 仍 `read=FAILED` ——
  它们是 pass 的 **memoryless 第二附件**（`c1 … memoryless`），本就无 CPU 可见内存；
- "整幅表面 flush 是瓶颈"（645 与 644 的 `ctc`/`dswap` 完全一致）。

**遗留矛盾**：`dump cb 8: pass 7 1600x2560 … scissor 455,2336 690x192` —— 31 次 draw 似乎都在
690×192 窗口内，可表面是整屏写满。原因是 dump 只记录**前 4 次 draw 之前**的状态，
其余 draw 的 scissor/viewport 从未被记录。

**647（正在跑）**：对显示尺寸 pass 无条件记录每次 `setScissorRect:`（`scissor x,y WxH (draw N)`），
并把 dump 的 draw 范围放开到全部。判据：
- scissor 都很小 ⇒ **内容被裁剪**，合成只剩背景；
- scissor 为全屏 ⇒ 内容画了但为黑色，转向混合/着色器输出。


## 0.13 647 否证"裁剪"假设，并把范围收到最后一步
```
native-metal: scissor  出现 42 次：
   12 × 0,0 1600x2560 (draw 0/9/11/13/18/26/34…)     ← 多数是全屏
    2 × 840,135 520x520 / 529,84 240x240 / 238,899 520x520 / 238,466 520x240 / 228,84 240x240
```
⇒ **draw 并未被裁进小窗口**，那些小 scissor 是合理的分层裁剪（图标/小组件尺寸）。

同时 647 的 `pass-end` 显示所有显示 pass 的 **`clear=00000000`（透明黑）**，
而 646 的 `wb` 测到表面是 **`ff000000`（不透明黑）** ——
⇒ 有一次**全屏不透明黑填充**落地（CA 的背景层），而其余 15–39 次 draw **没有产生可见结果**。

**常量为何没打印**：`NATIVE_METAL_DUMP_DRAWS_TEX=1` 会**跳过 buffer 绑定**，
而 CoreAnimation 的颜色/矩阵常量正是以 buffer 传入的（647 因此零条 `bytes` 行）。

## 0.14 648 的两处改动（正在跑）
1. **pass 结束时回读自己的目标**（`NBRenderEncoder.endEncoding`，`pass-out id=… draw=… read=… nz=… rgb=… first=…`）：
   直接回答"这个 pass 有没有改变它的目标表面"，而不是等到命令缓冲结束；
2. **转储改为前 2 次 draw 的完整状态**（去掉 `DRAWS_TEX`）⇒ 会打印绑定 buffer 的首字，
   即 CA 传进来的颜色/矩阵常量到底是不是 0。

判据组合：
- `pass-out … nz` 小且 `rgb=0` ⇒ 该 pass 自己就没画出东西 → 看常量与绑定；
- `pass-out` 有内容、但命令缓冲结束时表面又是不透明黑 ⇒ **后面的 pass 把它涂黑了**（背景层顺序或混合问题）。



## 0.15 648 的决定性结果：draw 对颜色附件 0 什么都没写
```
pass-out id=1 draw=2  read=ok nz=0/1601 rgb=0 first=00000000
pass-out id=2 draw=32 read=ok nz=0/1601 rgb=0 first=00000000
pass-out id=2 draw=15 read=ok nz=0/1601 rgb=0 first=00000000
pass-out id=9 draw=2  read=ok nz=0/1601 rgb=0 first=00000000
```
（`pass-out` 是在 `endEncoding` 里、该 pass 刚结束时回读它自己的目标。）

⇒ **不是"后面被涂黑"**：显示 pass 自己画完 32 次 draw 后，其颜色附件**依旧全零**。
⇒ 结合 646/647（源纹理有内容、scissor 多为全屏、clear 为透明黑），
剩下的可能只有：**写掩码 / 混合因子 / 输出附件索引 / 光栅化** 这几处状态映射把 draw 变成了空操作。
（646 看到的 `ff000000` 不透明黑来自**另一次全屏填充**，而非这些内容 draw。）

注意显示 pass 的附件是**两个**：`c0=f80`（表面）+ `c1=f80m0`（memoryless）。
若管线把结果写到输出 1，或 `write_mask=0`，或 `blending` 因子映射错，都会出现"执行了但附件 0 不变"。

## 0.16 649 的探针（正在跑）
在 `newRenderPipelineStateWithDescriptor:` 里打印每条管线**前两个颜色附件**的
`format / write_mask / blending / srcRGB / dstRGB / opRGB` 与 `rasterization`
（`native-metal: pipe-c c0 f… mask=… bl=… …/… op… | c1 f… mask=… bl=… | raster=…`，前 60 条）。
判据：
- 出现 `mask=0` 或 `c1` 才是可写目标 ⇒ 前端映射或 CA 约定问题，按此修正；
- 掩码与因子都正常 ⇒ 转向顶点数据/图元装配（几何退化）与 framebuffer-fetch 模拟。



## 0.17 ★★★ 黑屏的最终根因：管线被建成"关闭光栅化"
**（本节的结论已被 651 否证，保留仅作教训：见 0.18/0.19。`raster=0` 是日志位置错误的假象，光栅化一直是开启的。）**

649 的 `pipe-c` 转储（56 条，全部）：
```
c0 f80  mask=15 bl=0 1/0 op0 | c1 f80 mask=0  bl=0 | raster=0     ×20
c0 f115 mask=15 bl=0 1/0 op0 | c1 f115 mask=0 bl=0 | raster=0     ×14
c0 f80  mask=15 bl=1 1/5 op0 | c1 f80 mask=0  bl=0 | raster=0     ×12
c0 f80  mask=0  bl=0 1/0 op0 | c1 f80 mask=15 bl=0 | raster=0      ×4
```
**每一条管线 `raster=0`**。来源是 `renderDescriptor()` 里的
`p->rasterization = d.rasterizationEnabled;`，而运行时
（`bridge/NativeMetalObjects.rs:1626`）做的是
```rust
out.rasterization_enabled = d.rasterization != 0;
```
⇒ 管线以 **rasterization_enabled = false** 创建 ⇒ **draw 只跑顶点阶段、不产生任何片元** ⇒
颜色附件永不改变。

这解释了此前所有互相矛盾的观测：
- 强制清色能上屏（清色由 load 操作完成，与光栅化无关）；
- 源纹理有内容、scissor 全屏、掩码 `mask=15`、混合因子正常，但 `pass-out` 回读全零；
- `d.rasterizationEnabled` 恒为 0：Metal 的默认值是 YES，且 CA 的每条管线都有 fragment 函数
  （按规范不可能关光栅化）⇒ 是我们这一侧读到的值不对。

**650 的修复**：只有当描述符**确实回答**该 getter 且明确为 NO 时才传 0，否则按 Metal 默认传 1：
```objc
p->rasterization=1;
if([d respondsToSelector:@selector(isRasterizationEnabled)] && !d.rasterizationEnabled) p->rasterization=0;
```
（属性声明是 `getter = isRasterizationEnabled`，点语法会走该 getter；用 `respondsToSelector` 兜底。）

**650 判据**：`pipe-c … raster=1`、`pass-out … nz>0 rgb>0`、`wb` 网格出现非均匀内容、
`dswap sub` 重新增长、以及照片上出现真实 UI。



## 0.18 650 的 `raster=0` 是我自己的测量错误（已纠正）
650 仍报 32 条 `raster=0`，看似修复无效 —— 但 `pipe-c` 那行日志**被插在 `p->rasterization` 赋值之前**，
打印的是零初始化的结构体字段，**与描述符的真实值无关**。
⇒ 650 不能否证 650 的修复；必须把日志移到赋值之后重测。

**651（正在跑）的两处改动**：
1. **关闭全部 draw 转储**（`NATIVE_METAL_DUMP_*` 全去掉）：`dumpBind` 会在**每次绑定**时构造字符串
   （本文件自己的注释就写过：某次 `setScissorRect:` 曾占驱动开销线程的 1/5），
   649/650 都开着它 —— 这既可能污染状态读取，也解释了"pass 数不少但 draw 很少"的观感；
2. 新增 `pipe-rast`（在赋值之后打印）：`raster=… answers=… value=…`，
   直接判定描述符是否回答 `isRasterizationEnabled`、回答什么、以及我们最终传给运行时什么。

保留 `pass-out`（648 的 pass 结束回读）作为结果判据：
- `raster=1` 且 `pass-out nz>0` ⇒ 光栅化就是根因，画面应随之出现；
- `raster=1` 但 `pass-out nz=0` ⇒ 关闭光栅化不是根因（或还有第二处），转向顶点/图元装配与 framebuffer-fetch；
- `answers=1 value=0` ⇒ CA 真的传了 NO，需要查我们传给 `renderDescriptor` 的描述符是不是我们自己的对象。



## 0.19 651 否证光栅化假设，并给出新的头号嫌疑：管线与附件格式不匹配
```
pipe-rast raster=1 answers=1 value=1     ← 全部 40 条
pass-out id=1/2/9 draw=1..39 read=ok nz=0/1601 rgb=0
```
⇒ 描述符**确实**回答 `isRasterizationEnabled` 且返回 YES，原代码传的也是 1。
**光栅化不是根因**；649/650 的 `raster=0` 是日志写在赋值之前的假象。
（教训：状态日志必须写在赋值之后；否则会把零初始化的结构体字段当成被测对象的值，
 从而把整条调查带向错误的"根因"。）

**新的头号嫌疑**：651 的管线分成两类 —— `c0 f80` 与 **`c0 f115`**，
而显示面纹理是 `texfmt=80`（`pass-target` 行）。
`f115` 来自我在 diag618/619 把 `narrowXR` 的 550–555 改映射为 `RGBA16Float(115)`。
若 CA 用 `f115` 的管线画 `f80` 的附件，Vulkan 侧该 draw 无效 ⇒
正好表现为"draw 执行、光栅化开启、附件却全零"。

**652 的验证**：在 `setRenderPipelineState:` 里比较管线 `c0` 格式与本 pass 附件格式，
统计并打印不匹配（`pipe-mismatch pass=f.. pipe=f..`，前 40 条）。
若不匹配成立，修法二选一：
(a) 显示面（4 字节/像素的 'BGRA'/'&BGA'）不再走 115，恢复 80/81；
(b) 让附件纹理与管线同源（按管线格式创建表面纹理）。

## 0.20 652：格式不匹配假设也不成立（且探针自身有缺陷）
```
pipe-rast   raster=1 c0=f80 ×23 ,  raster=1 c0=f115 ×17
pipe-mismatch ×19：  pass=f80 pipe=f4346013184 c1=f80      ← 数值非法
pass-out id=1/2 draw=1..15 read=ok nz=0/1601
```
`pipe-mismatch` 打印的管线格式是明显非法的值（`c1` 正常、`c0` 是垃圾），
说明**探针读错了字段**（`NBRenderPipeline` 新属性的合成/读取问题），不能据此下结论；
而 `c0=f80` 的管线明明有 23 条，`pass-out` 在这些 pass 之后**依然全零**
⇒ 不匹配即使存在，也不是"附件为空"的充分解释。

**方法论教训（连续三轮被自己的测量缺陷带偏）**：627 的"旋转导致崩溃"（实为采样越界）、
649 的"光栅化被关闭"（实为日志写在赋值之前）、652 的"格式不匹配"（实为探针读错字段）。
⇒ 新探针必须**先自证读数可信**：赋值之后再打印、校验取值域、并用已知为真的对照样本校准。

## 0.21 653：不依赖任何日志的对照实验（正在跑）
`finish` 里用 **CPU 直接填**显示面（`NATIVE_METAL_FILL_TEST`）：横向蓝→白渐变 + 中部一条横贯红带。
该图案任何着色器都意外产生不了，且**完全不经过 GPU**。

- 面板出现图案 ⇒ `表面 → swap → 扫描输出 → 面板` 全链路可靠，黑屏只可能出在 **CA 自己的绘制产物**；
- 面板仍黑 ⇒ 显示读的内存不是我们手里这块（回到送显/direct scanout 一侧查）。

判据用**照片 + 内核 `dscan`**（`nz`、`px0/pxmid` 应出现红/蓝通道值），不再依赖自写日志。

## 0.22 653 的对照结果：Metal 侧的表面不是送显的那块
```
native-metal: fill-test id=9  1600x2560 row 6400
native-metal: fill-test id=11 1600x2560 row 6400
dscan … nz=23926/32768 pxmid=ff000000        ← 仍是“不透明黑”
dswap sub=15 acc=15 rej=0 copy=15  crashes=0
```
照片：17:44 是内核开机彩条（`drivers 0 loaded / acpi 0 / kits 0` + UniXNU 标志），17:45 起转黑。

⇒ **CPU 填充确实执行了**（两块表面、带可写判定与缓存清理），但面板与内核采样都看不到。
⇒ 结合 630/631（强制清色能上屏）：**被送显的表面 ≠ 我们在 Metal 侧观察/写入的那块**。
（630 的“能上屏”是通过改写 CA 自己渲染里的 `loadAction` 实现的，走的正是送显那条路径。）

## 0.23 654：从送显路径本身取证（正在跑）
启用 boot-arg **`sheng-fb-gpu=1`**（内核侧 `GopFramebuffer/NativeGOPPresenter` 已在当前 `kernel.macho` 内，
**不重编内核**；呈现线程失败时内核会退回 CPU 拷贝）。插件 `presenterThread` 会收到
**每一帧真正交给显示的表面**（地址/宽高/行距/字节数），新增
`gop frame N: … px0=… pmid=… nz=…` 直接采样它。

判据：
- `gop frame` 有值且面板随之变化 ⇒ 送显路径正常，问题在 CA 交给它的表面内容；
- `gop frame` 全零 ⇒ 送显拿到的就是空帧，需查 CA 为何交出空表面；
- 若日志是 `gop: no GPU hand-off in the display driver` ⇒ 本内核未开该路径，回到 CPU 拷贝侧取证。

## 0.24 655 排除顶点阶段；嫌疑收敛到"双附件顺序"
```
pipe-vtx  c0=f80 :  a0=f31@0/b1 s48  a1=f29@16/b1 s48  a2=f29@24/b1 s48  a3=f27@32/b1 s48
（SDK: 31=Float4, 29=Float2, 27=Half4）
v9 draw go total=4..7 (vtx=6 inst=1)
```
⇒ 顶点描述符是**完全正常**的 `Float4@0 / Float2@16 / Float2@24 / Half4@32`，stride 48；
draw 也确实带 6 顶点进入 GPU。**顶点映射不是根因。**

至此前端每一项都被逐项证实正常：零拷贝别名、行距、格式族、光栅化、写掩码、scissor/viewport、
顶点描述符、作业提交成功、送显交接与 GPU 拷贝（654）。而 `gop frame 1 … nz=0/64` 说明
**交给显示的那一帧本身全零**。

**唯一未验证的具体位置**：显示 pass 有两个颜色附件 —— `c0=f80`（表面，store）与
`c1=f80 memoryless`。若着色器输出 0 实际落到 memoryless 那个附件，就会出现"清色生效、draw 全落空处"。

## 0.25 656：一次定性的双色实验（正在跑）
显示 pass 强制 **不透明红清屏**（`loadAction=Clear, clearColor=(1,0,0,1), storeAction=Store`），
**保留全部 draw**；判据看 `gop frame` 的 `px0`（送显帧本身，而非我们的自写日志）与照片：
- `px0=ff0000ff`（红）⇒ 清色到达送显表面，draw 什么都没盖 ⇒ **输出被写到另一个附件**；
- `px0=00000000` ⇒ 连清色都没到达送显表面 ⇒ 我们渲染的表面与被 swap 的不是同一块。
两种结果都直接给出下一步的修法，且都不需要重编内核。

## 0.26 ★★ 656 发现 642 是回归，已回退（657 验证中）
656 把显示 pass 强制**不透明红清屏 + 保留全部 draw**，结果：
```
pass-out id=1/2/3/10 draw=2 read=ok nz=0/1601      ← 连清色都没落盘
gop frame 1: 1600x2560 stride 6400 px0=00000000 pmid=00000000 nz=0/64
```
而 **630/631 的强制绿/蓝是明确能上屏的**（照片 + `dscan px0=ff00ff00` + `wb mid=ff00ff00`）。
两者之间唯一的实质变化就是 **642 打开的 panvk host linear image 支持**。

⇒ **判定**：642 让运行时认为可以直接别名宿主内存，于是**不再做 shadow 拷回**；
但宿主页上的这些写入实际没有落到 IOSurface 的物页 ⇒ 表面永远全零。
即 642 在"消除 shadow 通告"的同时，**关掉了唯一被验证有效的写回通路**，是净负面改动。

⇒ **已回退** `panvk_get_external_image_format_properties` 的三处改动，恢复"shadow + 拷回"。
（回退时踩坑：`git checkout` 连带删掉了此前会话加的 **`PER_ARCH_FUNCS(9);`** —— 本板 arch 9 的
 v9 入口点声明，缺它则 `panvk_arch_dispatch` 编译失败；已补回并重建 ICD。）

**657 的判据**：恢复后，强制红清屏应重新出现在 `pass-out`/`gop frame`/照片里。
若能复现红 ⇒ 写路径恢复，剩下的只是 CA 内容问题（回到 0.25 的双附件顺序假设）；
若仍全零 ⇒ 说明 630/631 的上屏另有原因，需要重新审视送显与别名的关系。



## 0.27 ★★ 操作事故与恢复：`git checkout` 丢失了未提交的 Darwin 适配
**教训**：本 Mesa 树的**全部端口改动都是未提交状态**（`git status` 显示 `M src/panfrost/...`）。
对其中任何文件执行 `git checkout <file>` 都会**不可逆地丢掉此前会话的适配**。本次即因此丢掉了
`panvk_physical_device.c` 的约 47 行改动，导致 **657 全线失败**：
```
mali: user: m2v: native-metal: device refused: device: NoDevice      ← 每个进程都是
```
（ICD 能加载、`shim icd ok`、`gipa` 查询正常，但物理设备初始化失败。）

**恢复清单**（已做）：
1. `PER_ARCH_FUNCS(9);` —— 本板 arch 9 的 v9 入口点声明，缺则 `panvk_arch_dispatch` 编译失败；
2. `get_drm_device_ids()` —— shim 给出的 `MALI_DEVICE_PATH` 是**伪节点、无法 stat**；
   上游在此返回 `VK_ERROR_INITIALIZATION_FAILED` 会**丢掉物理设备**，Metal 侧即 `NoDevice`。
   改为 `stat` 失败时使用稳定合成 `dev_t`（本端口不用它做显示/lease）。
   （已确认 shim 的 `drmGetVersion` 返回 `"panfrost"`，故 `create_kmod_dev` 的名称检查本身可过。）

**规则（写死）**：
- **禁止**对本树任何文件使用 `git checkout` / `git restore`；
- 改动前先 `cp` 备份；能用前端开关或 boot-arg 回退的，优先不动 ICD；
- 每次 ICD 改动都保留上一版 dylib 副本，便于单独回滚。

**658** 用恢复后的 ICD 重跑 657 的配置（红清屏 + 保留 draw + `gop frame` 采样）。
判据：`device refused: NoDevice` 应消失；红若重新出现在 `pass-out`/`gop frame`，
则 642 的回归判定成立且写路径已恢复，可回到 0.25 的双附件顺序假设继续；
若设备正常但红仍不落盘，则需重新审视 630/631 当时上屏的真实原因。

## 0.28 ★★ 里程碑（diag658，19:17–19:19）：iPadOS 桌面已由 GPU 渲染并肉眼可见
照片（`shots658live/now.png`）内容确认为 **iPadOS 桌面**，不是 Android：
iPad 默认抽象渐变壁纸（粉/橙/绿/青）、Dock 里的信息/Safari/照片图标、
`App Store` 与 `Settings` 图标及其**文字标签**、若干小组件占位、状态栏 `4:05 PM Wed Dec 31` 与电量。

三方交叉验证：
```
内核   dscan nz=32768/32768 bright=15724 px0=ff011919   帧哈希在变（559a07eb… → a543b542…）
显示   dswap sub=19 acc=19 rej=0 copy=19
照片   整屏真实内容（YAVG 95.9 / SATAVG 29.8）
```
⇒ ①–⑧ 全链路（Metal→前端→metal2vulkan→PanVK→shim→内核驱动→GPU→IOSurface→swap→DPU→面板）**已打通**。

**方向已确认正常**：设备平放桌面、横向拍摄，照片里的"旋转 90°"是相机视角所致。
⇒ **不要给扫描输出加任何旋转**：diag627 我曾据误读照片加过 180° 翻转，造成 22 次 SIGSEGV。

**658 同时暴露的残留问题**：客户端进程被拒
```
[SpringBoard] device refused: device: NoDevice   ×5
[CollectionsPoster]/[PhotosPosterProvider] 同上  ×2 each
```
而 640/641 时 SpringBoard 是能拿到设备并有 GPU 提交的 ⇒ 小组件空白与此对应。
待定原因：(a) 0.27 事故残留（`get_drm_device_ids` 是我重写的，非原样恢复）；
(b) backboardd 大量 16–32 MB 表面（shadow 拷贝）耗尽 BO/VA 资源。

**剩余待办（按序）**：干净基线（关掉强制清屏与全部回读）→ 客户端 NoDevice →
帧率（`ctc≈570ms`，根因是 shadow 拷进拷出，需在 PanVK 正确支持宿主内存的线性图像与调用方行距）→
稳定性（`shim STUCK`）→ 撤除插桩 → 长稳。

## 0.29 ★★ 658/659 的真实状态与 660 的修复（含一次我自己造成的回归）
**现场观察（用户）**：桌面出现，但
- 主屏小组件 = 白色实心大方块；负一屏 = 黑底 + 若干白块；
- 打开"设置"闪退回桌面，此后再无响应；
- 长按电源的滑动关机界面变形、滑块拖不动。

**日志对应**（659b，uptime 631s）：
```
[iconservicesagent] bundle loaded ×15   device refused ×15
[SpringBoard] refused ×5   [backboardd] refused ×3   [posters] refused ×2
shim STUCK pid=56 ×3
```
`iconservicesagent` 画 App 图标与小组件内容，它**一次都没拿到设备** ⇒ 白块；
backboardd 后期挂住 ⇒ 无响应。

**这是我引入的回归，不是既有缺陷**：
| 版本 | device refused |
|---|---|
| 641 / 643 / 650 / 656 | **0** |
| 658 / 659 | **27**（iconservicesagent 占 15） |

起因链：`git checkout` 丢了 47 行未提交代码 → 我**重写** `get_drm_device_ids()`，
用**固定合成 `dev_t`** 兜住 `stat` 失败。但事实是 **shim 早已实现 `native_stat`**
（`native_drm_darwin.c:1414`，对 `/dev/dri/*` 返回成功并给出**按节点区分**的 `st_rdev`），
上游代码本就能工作；我的固定值把所有节点压成同一个 rdev，导致除渲染服务器外的进程都建不出设备。

**660 的修复**：完全撤销该补丁，恢复上游实现（本文件仅保留必需的 `PER_ARCH_FUNCS(9);`）。
ICD 已重建（17 targets），包 `diag660-vendor_boot.img`。

**660 验收**：① `device refused=0`、`iconservicesagent` 成功建设备 ⇒ 小组件/图标出现真实内容（不再是白块）；
② 桌面壁纸/图标/文字仍渲染；③ 取到 `status: G/K` 帧率基线；④ `shim STUCK` 是否复现。

**教训（写死）**：
1. 恢复丢失代码前，**先确认依赖侧是否已具备该能力**（本例 shim 已实现 stat 拦截），
   不要凭"上游在这里会失败"的推测直接改写；
2. 任何"看起来更宽松"的兜底（把失败变成功、把多值变常量）都可能只对本进程无害、对其他进程致命；
   **必须对比修改前后的进程覆盖面**（641–656 的 0 拒绝 vs 658 的 27 拒绝）；
3. 现场观察（白块、闪退、拖不动）与日志逐条对齐，比任何单一指标都可信。

## 0.30 ★★★ 660 的真相：渲染服务器从 657 起就没拿到设备，根因是丢失的 `case 9`
**660 的日志推翻了 0.29 对 660 的验收假设。** 逐轮对比 `status:` 行数（`statusThread` 只在
`device && server`，即 backboardd 拿到设备时才启动，是渲染服务器是否持有设备的铁证）：

| diag | `status:` 行数 | backboardd 建设备 |
|---|---|---|
| 642–656 | 467–636 | **成功**（`device object ready`、`device ready`） |
| 657 / 658 / 659 / 659b / 660 | **0** | **`no device`** |

660 里 backboardd 的完整路径：`Found compatible device '/dev/dri/renderD128'` →
`shim gipa vkCreateDevice -> 1` → **`metal: no device (2156 ms)`**。全轮 0 条 `status:`。

⇒ **0.28/0.29 宣称的"658 桌面由 GPU 渲染"不成立**：从 657 起渲染服务器（backboardd，唯一该拿到
设备做 GPU 合成的进程）根本没建起设备，桌面画面来自别处（非本 GPU 栈的合成路径）。之前据照片
判定的"里程碑"必须撤回。

**根因**：657 的 `git checkout` 事故丢掉的"约 47 行"里，v9 移植有三块，658 只补回了第一块
`PER_ARCH_FUNCS(9)`，**漏了 `case 9`**。`panvk_physical_device_init_kbase` 的 arch 开关
（`panvk_physical_device.c:410`）只列了 `case 6/7/14` 与 `case 10/12/13`，**没有 `case 9`**，
本板 JM arch 9 直接落到 `default:` → `VK_ERROR_INCOMPATIBLE_DRIVER "not supported"` →
物理设备创建失败 → `vkCreateDevice` → `no device`。

**更正 0.29/0.30 关于 `stat` 的判断（diag661b + 656 日志共同证明）**：shim 的 `native_stat`
（`native_drm_darwin.c:1414`）**并不能**让 ICD 的 `stat()` 成功——ICD 经 dlopen 加载后，其
`stat` 绑定的是 libSystem 而非 shim 的同名符号。**656（成功轮）的 ICD 内部探针明确打印**
`pv stat /dev/dri/renderD128 rc=-1 errno=2 rdev=0`：stat 一直失败，656 能建设备是因为那版
`get_drm_device_ids` **容忍失败并把 rdev 留 0**。660/661 回退成上游严格版（失败即
`VK_ERROR_INITIALIZATION_FAILED`）后，`vkCreateDevice` 返回 -3，即
`device refused: Vulkan(VkResultCode(-3))`。0.29 所说"shim 已实现 stat 拦截、上游无需改"
是**错的**；658 的错误也不在"用了合成值"，而在**用了非零合成值**（非零 rdev 坑掉所有客户端
进程，656 用的 0 则 0 拒绝）。
第 2 块 `panvk_kbase_sync_gpu_wait_targets` 依赖的 `kbase_cpu_sync` 基础设施在本树完全不存在
（补丁针对更新版 mesa），不适用、不被引用，本树 v9 移植只需前两块。

**修复**：① 补 `case 9:`（提交 `9f173a0`）；② `get_drm_device_ids` 改为 stat 失败时保留
rdev=0、返回 `VK_SUCCESS`（提交 `0505c20`）。重建 ICD，包 `diag662`。

**661 的两轮结果**：第一轮 `LoaderNotFound`（addon 未写，见下）；第二轮（写 addon 后）
`shim self=4 / shim icd ok=4 / loadfail=0`——shim 与 ICD 加载成功，但 `vkCreateDevice`
返回 `Vulkan(VkResultCode(-3))`，即上述 `get_drm_device_ids` 严格版问题。

**662 验收**：① backboardd 出现 `device object ready`/`device ready`、`status:` 行恢复 ⇒
渲染服务器重新拿到设备（最关键判据）；② `device refused` 归零；③ 桌面内容确由本 GPU
栈渲染（`dscan` 帧哈希变化 + `dswap rej=0` + `status: G` 帧时基线）；④ 白块是否随渲染服务器
恢复而消失。

**教训（写死，追加）**：
4. **用"进程是否拿到设备"的硬证据（`status:` 行、`device ready`）判定渲染服务器状态，不要
   用"桌面有画面"反推**——画面可以来自非 GPU 路径，会给出假阳性里程碑；
5. `git checkout` 丢的代码，恢复时**必须逐块核对补丁全量**（本例 v9 移植三块只补回一块），
   并**用一次真机运行验证每一块都还在生效**，而不是只验证"编译通过"。

**刷机正确姿势（用户指出，应走 `/e/workspace/tmp/run-diag.sh`）**：
- 进 fastboot 用 **`adb reboot bootloader`**；`fastboot reboot fastboot` / `adb reboot fastboot`
  会把设备带进 recovery，不干净。
- 镜像分区名是 **`vendor_boot_b`**（不是 `b`；`fastboot flash b` 报
  `partition does not exist`）。镜像在 `UniXNU/out/tb365fc/test-bootloop-*/diagNNN-vendor_boot.img`。
- 刷完 `--set-active=b` 再 `reboot`；a 槽永远不动。

**必须写 gpuaddon 到 LBA 2605056（diag661 踩到）**：shim/ICD 不在启动镜像里，而在
`unixnu` 分区 **LBA 2605056**（`board.toml: gpu-addon-lba=2605056`），内核从那里读。
**只刷 vendor_boot_b 不写 addon** 的后果：设备上仍是旧 shim（嵌旧 ICD 名），而新启动镜像的
信任包只信任新 shim 的 cdhash ⇒ 旧 shim 不受信 ⇒ dlopen 在 dyld 阶段失败（**构造函数都没跑**，
无 `shim self=` 行）⇒ `device refused: LoaderNotFound`。所以每轮必须走
**`/e/workspace/tmp/run-diag.sh N`**（ADB `dd` 写 addon + 恢复 init_boot_b + `bootctl set-active-boot-slot 1`
+ 刷 vendor_boot_b + 启动），不能只 `fastboot flash`。660 能工作是因为它那轮的信任包与设备上
已有的旧 addon 恰好匹配。

## 0.31 ★★★ diag662：渲染服务器设备恢复（657 回归终结），黑输出成为下一层
**diag662（case 9 + 容忍 stat 的新 ICD + 写 addon）验收结果**：
```
metal: no device (N ms)          = 0        ← 设备创建零失败
device refused                   = 0
device object ready 1753 ms / device ready  ← backboardd 拿到设备
status: 行 = 687                            ← 遥测恢复（657–661 恒为 0）
crashes = 0   md sub FAIL = 0
shim self = 4   shim icd ok = 4             ← shim/ICD 正常加载
```
⇒ **657 以来的"渲染服务器无设备"回归彻底修复**。0.30 的修复判定得到真机验证。

**同时暴露的下一层（与事故前 640s–650s 相同）**：合成器的 draw 输出**纯黑**——
`wb #4 get id=9 fmt=42475241 1600x2560 nz=66065/66065 rgb=0 mid=ff000000`（全黑网格），
`gop frame 1 … px0=00000000 nz=0/64`；`dswap sub=3 … xfer=0`（未传输到面板），面板停在
**静态陈旧绿帧**（`dscan px0=ff00ff00`，帧哈希不变）。整个会话只有 4 次提交
（K1–K4，t=133–267 s），此后无提交。
⇒ 设备层恢复后，问题回到 0.15 的"draw 执行了但附件 0 不变"。本轮新增的排除：
- 显示 pass 的管线 **`c0 mask=15`**（`pipe-rast raster=1 … c0 f80 mask=15`）——
  **0.25 的双附件顺序假设在这条 pass 上不成立**（写的是 c0，不是 memoryless 的 c1）；
- pass 链极简：仅 id=1/2/9 三个 1600x2560 framebuffer-surface pass，每 pass 2 draw，
  着色器都是 `fixed_frag`（采样 1 张纹理 + 颜色常量）。

**diag663**：开 `mali-dump=1,8`（逐 draw 转储：绑定纹理的取样内容 `dump tex`、绑定 buffer
首字（CA 的矩阵/颜色常量）、`pass-out`），验证尚未测过的假设：顶点 uniform 退化导致
零面积图元 / 片元输出未落附件 0 / 采样纹理黑。为腾出命令行 1000 字节，去掉了 3 个
`offline-hid-auto-home` 触控注入参数（转储不需要）。

## 0.32 ★★ diag663 的逐 draw 数据：输入全部正常，目标精确全黑
**设备层保持健康**（`status=824`、`device refused=0`、`no device=0`）。转储的关键读数：
```
dump cb 4: pass 1 draw 1: prim 3 start 0 count 6 | PBGRAXm_TimgA2Xhf_Ixrg v=fixed_vert_lph_spc f=fixed_frag_lph_cph c0=f80 c1=f80m0
  vertex  1 buffer …: -532.4 3013 0 1  0.0007494 0.9994 …  2132 3013 0 1     ← 顶点位置+texcoord，正常
  vertex  2 buffer …: 0.00125 0 0 0 0 -0.0007813 0 0 0 0 0 0 -1 1 0 1       ← 变换矩阵，合理非零
  fragment 1 buffer …: 0 0 0 0 …（前 16 字全零）
  fragment 2 buffer …: 0 0 0 0 1 1 0 0 0.00125 0 0 0 0 -0.0007813 0 0
  fragment texture 3: type 2 f500 3416x3416 surface J120.HEIC               ← 壁纸，dump tex 有内容
pass 1 color 0 … 1600x2560 f80 L0 S0 c0 0..0 mean 0 … |................................|   ← 目标精确全黑
```
⇒ **顶点数据、变换矩阵、采样纹理（`nz=3914`、`first=1a1a1b00`）都有内容，管线写掩码
`c0 mask=15`、光栅化开、视口/scissor 全屏，但 pass 结束后目标精确全黑。**
⇒ 事故前 0.15 的"draw 执行了但附件 0 不变"在此完全复现，且输入侧被逐项证实正常。
剩余可能只剩三类：**顶点着色器算出的位置退化（零片元）**、**片元着色器采样/颜色运算输出黑**、
**片元输出未落到附件 0**。管线/顶点特化日志（`S`/`R`）显示变体与 spec 常量均成功
（纹理 index 3、sampler spec 0 fields→6、fixed_frag SPIR-V 5396 词），无法从日志判对错。

**diag664 的决定性对照**：插件加 `mali-red-clear=1`（受 boot arg 控制）——显示 pass
**强制不透明红清屏 + 保留全部 draw**。事故前 656 做过但当时 642 的 host-linear 让清色
根本不落盘；现在 642 已回退、设备正常，红清屏会真正写入：
- 表面/面板**留红** ⇒ draw 什么都没写（顶点退化或着色器丢弃）→ 查 fixed_vert 翻译；
- 表面/面板**变黑** ⇒ draw 写了黑（采样/颜色运算）→ 查 fixed_frag 与 f500 采样。

## 0.33 ★★★ 664/665：清色也不落盘——不是 642，也不是 draw；`kSurfaceFlush` 是头号嫌疑
**diag664（红清屏 + 保留 draw）结果**：
```
pass-end id=1/2/9 draws=2 clear=ff0000ff     ← 红清值确实进了 pass
wb #1 get id=1 nz=0/66065 mid=00000000       ← 表面全零（连 alpha 都 0）
wb #4 get id=9 nz=66065/66065 mid=ff000000   ← 保持 copy-in 的不透明黑
gop frame px0=00000000 / dscan 仍是陈旧绿帧
```
⇒ **连清色都没写进表面**。对照 **656（事故前、原始 v9 移植）**：同样 `clear=ff0000ff` +
`wb nz=0` —— 所以"清色不落盘"**早于事故、也早于 642 的回退**，0.26 把它归因于 642 是**错的**。
而 **631（更早）的清色确实落盘**（`wb mid=ff0000ff`、`dscan px0=ff0000ff`，无 CPU 填充）。

**631 与 656+ 的差异梳理**：
- ICD 行为应与 631 一致（恢复的是同一 v9 移植，仅少日志）；
- 表面格式：631 是 `BGRA`(42475241, row 6400)，656+ 是 `&BGA`(26424741, 上报 row 1600、
  实际 alloc/height=6400)。插件的行宽纠正（4982–4992：`row<least` 时用 alloc/height）**已存在**，
  纹理行宽仍是 6400，故格式/行宽不是已证实的差异点（保留待查）；
- **插件 `kSurfaceFlush`：631 时 ON；diag645 为测帧率关成 OFF，此后一直 OFF。**
  645 的 A/B 是 644(ON) vs 645(OFF)，而 644 已有 642 的 host-linear 破坏写回，两次都黑——
  **那次 A/B 无法证明 flush 对正确性无害**。这是时间线上唯一没被验证过正确性的差异。

**diag665**：`kSurfaceFlush` 重新打开 + 红清屏。若清色落盘 ⇒ flush 对本板是**必需**的
（645 只证了性能、没证正确性），之后按脏区/页维护；若仍不落盘 ⇒ 转查 `&BGA` 表面
与显示纹理的 shadow/别名状态。

**665 结果：flush 假设被否证。** 打开 flush 后红清屏**仍不落盘**（`wb #1 get id=1 nz=0`，
三块显示面全零）。同轮确认：被 shadow 的只有 **600x600（行距 2400）**，显示面不是 shadow；
行宽纠正（4982–4992）把 `&BGA` 的 1600 纠正为 alloc/height=6400，纹理行宽正确。
另一组对照：**631 `dswap sub=482 xfer=482 ts=0`（482 帧全传输）vs 665 `sub=3 xfer=0 ts=ffffffff`**
——合成器只提交 3 帧、送显 0 传输，显示与渲染双双停滞。

**diag666 的决定性探针**：在 `-finish` 的写回**之前**，先 `dc civac` 失效本 CPU 的陈旧缓存行，
再**直接读 IOSurface 自己的页**（`pre id=… px0=… pmid=…`），配合写回后的 `wb mid=` 一起看：
- `pre` 有红 + `mid` 有红 ⇒ 别名渲染正常（问题在送显）；
- `pre` 有红 + `mid` 零 ⇒ GPU 写进了表面，但运行时的 getBytes/拷回把表面**覆盖成零**；
- `pre` 零 + `mid` 零 ⇒ GPU 根本没写进这块内存（目标另有其处）。

**666 结果：渲染→写回→表面这条链是通的。**
```
pre id=10 1600x2560 … px0=00000000 pmid=00000000     ← 新表面，零
（一个 pass 之后）
pre id=10 1600x2560 … px0=ff000000 pmid=ff000000     ← 写回后成了不透明黑
wb #5 get id=10 fmt=42475241 … nz=66065/66065 mid=ff000000
```
⇒ GPU 确实渲染进了纹理镜像、写回把内容拷到了 IOSurface 页上（`BGRA` 表面 id=10 可证）。
**问题因此收敛为：draw 输出的就是不透明黑**（红清色被 2 个全屏 draw 覆盖成黑）。两个 draw
都采样壁纸 `f500 3416x3416 J120.HEIC`（BGR10_XR，走运行时的 R32_UINT + 扩展范围解码路径；
运行时把该格式映射为 `combined(R32_UINT, ExtendedRange)`）。`&BGA` 表面（id=1/2/3）写回仍为零
——是另一条（格式相关的）支线。

**diag667**：红清屏 + **跳过全部 draw**（`mali-skip-draws=1,1,9999`）。区分：
- 表面变**红** ⇒ 清色正常，黑是 draw 输出（查 fixed_frag 的 XR 采样/解码）；
- 表面仍黑/零 ⇒ 连清色都被写成黑（清色值转换/load op 本身坏了）。

**667 的裁决：清色正常落盘，draw 就是黑源。**
```
pass-end id=1 draws=0 clear=ff0000ff
wb #1 get id=1 fmt=26424741 … nz=66065/66065 rgb=66065 mid=ffff0000 RRRR…   ← 红！
wb #2/#3 同上（id=2/3 也全红）
```
⇒ **清色/写回/表面/`&BGA` 纹理全部正常**；放回 draw 后表面变不透明黑 ⇒ **断点就是 draw 的片元输出**。
剩下的唯一问题：两个全屏 draw 采样壁纸（`f500 3416x3416`，'420f' YCbCr 表面、运行时的
扩展范围/R32_UINT 解码路径）后输出不透明黑。`gop frame px0=0`/`dscan` 仍陈旧 —— 送显链路
（surface→scanout）是**另一层**问题，排在 draw 之后。

**diag668**：把 `dump tex` 采样区从前 32 行改为**颜色画布中间 32 行**（`y=…`，可见区域），
带 `mali-dump=1,8` —— 直接回答"shader 采样到的源在可见区域有没有像素"：
- 中间有内容 ⇒ 源正常、片元解码/颜色运算坏了；
- 中间为零 ⇒ YCbCr→纹理的转换/拷贝在可见区域就是空。

**668 结果：源在可见区域有内容，采样把有内容的 XR 纹理采成了 0。**
```
dump tex f500 3416x3416 y=1692 surface read=ok nz=27328/109568 first=abaaaaaa   ← 中间灰，非空
dump tex f80  600x600  y=284  nocopy  read=ok nz=6389/19456  first=cacacaca     ← 也有内容
dump cb 4: pass 1 color 0 … c0 0..0 mean 0                                       ← draw 输出 RGB 全 0
```
`0xabaaaaaa` 的 BGR10_XR 三通道码都是 682，按运行时的解码 `(c-384)/510` = **0.584（中间灰）**，
draw 本应输出约 0x95 的灰，却输出 0 ⇒ **采样返回 0**（码 0 解码为 -0.75 → 截断为 0）。
运行时把 BGR10_XR 表示为 `R32_UINT + ExtendedRange`（usampler2D 采样 + 着色器解码），
所以嫌疑收敛到 **PanVK 对该 R32_UINT 采样视图/采样器返回 0**。

**diag669**：`narrowXR` 把 `f500 → 80`（BGRA8，同为 4 字节/像素）。若 draw 出现壁纸的灰色内容
⇒ 证实是 R32_UINT（扩展范围）采样路径的问题；若仍黑 ⇒ 更深层（采样器/描述符）。

**669 结果：黑不是 XR 特有——普通 BGRA8 纹理同样被采成 0。**
```
dump cb 1/2: fragment texture 3: f80 600x600 nocopy com.apple.coreanimation.image-client-storage
dump tex f80 600x600 y=284 nocopy read=ok nz=6389/19456 first=cacacaca    ← 采样源有内容（灰）
dump cb … color 0 … c0 0..0 mean 0                                        ← draw 仍输出全 0
```
⇒ **通用采样问题**：draw 采样任何有内容的纹理（BGRA8 或 XR）都得到 0。另确认：
- `no-copy buffer refused: HostMemory Unsupported(NotRepresentable)` 在 662 起每轮都有（55 次），
  是长期条件（插件退回拷贝式导入），非本轮新增；
- `forced_linear`（`panvk_image.c:205`）对宿主导入的 image 已生效，线性布局，故不是 AFBC；
- v9 后端的 draw 已正确设置 `cfg.textures/samplers`（`panvk_vX_cmd_draw.c:1051`）。

**diag670**：插件加 `mali-selftest=1`（bundle 加载时在后台线程调用 `nmm_selftest(0)`，并置
`M2V_NO_PRIME` 避开会挂起的 priming）。它跑运行时**自己的**三步自检——compute 核、render pass、
host 导入——并对期望像素计数（`render_bad`）。这是不走 CoreAnimation 的独立判据：
- `render_bad=0` ⇒ 运行时+PanVK 的渲染/采样本身正常，问题在 CA/管线/描述符组合；
- `render_bad>0` ⇒ 渲染/采样在驱动层就坏了，按 self-test 定位。

**670 只走到 open 就失败（缓存目录权限，非渲染）**：
```
selftest: result 0x6501 … compute_bad 0 render_bad 0 import_bad 0
selftest: device: ShaderCache(ShaderCacheError { path: "/private/var/tmp/m2v-selftest", kind: Permission… })
```
backboardd 的沙盒不允许 `/private/var/tmp`。**diag671** 把自检缓存改到
`<pw_dir>/m2v-selftest`（插件建创建设备用同一可写路径），重跑自检。

**671 结果：家目录本身也不可写**（`/var/mobile/m2v-selftest` 仍 Permission）。
**diag672** 改为完全复用插件自己建设备用的
`<pw_dir>/Library/Caches/com.apple.<progname>/m2v-selftest`（构造期先 mkdir 父目录），重跑自检。

**672 结果（自检跑通到 render）：**
```
step 0x6501 open ✓  0x6502 library ✓  0x6503 compute ✓ (compute_bad 0)
0x6504 render ✓ 但 render_bad = 16
0x6505 import ✗（HostMemory Unsupported）
```
render 测试是 **8×8 纹理**：清屏蓝（48 像素）+ 一个**无纹理、纯顶点色**的 quad 画左上 4×4 橙色；
`render_bad=16` 恰是那 16 个 quad 像素错、清屏的 48 个对 ⇒ **draw 本身（顶点/片元/颜色写入）不产出像素**，
与 CA 的黑一致，且与纹理采样、格式无关。这是整条链上最后一个断点的**最小复现**。
（`import` 步失败的 HostMemory 是另一条独立问题，见 diag669 的 `no-copy buffer refused`。）

**重编 bridge 的隐患（重要）**：为在 render 步打印实际像素值，我在本机重编了 Rust bridge
（`build-bridge.sh`）。原 1.98.0 rustup 工具链已损坏（manifest 缺失），改用默认 1.100.0 构建；
`.env` 也丢失、按现有环境重建。重编后 **673 的 render_bad 从 16 变成 64**（连清屏都坏），
可能是 1.98→1.100、fixture 的 `llvm-as`（系统只有 18/19，原注释要求 21+）或重编本身引入的差异。
⇒ **重编后的 selftest 结果不可作为判据**；修复回归前，draw 的最小复现可信数据只有 diag672 的
`render_bad=16`（那时还是原 bridge）。恢复原 1.98 工具链或确认 1.100 无回归前，不要再重编 bridge。

**★ v9 draw 路径的静态分析（设备挂起期间离线完成，待真机验证）**
本板的 arch 9 在 `panfrost/vulkan/jm/panvk_vX_cmd_draw.c` 里有**自成一体的 ~733 行 draw 实现**
（`#else /* PAN_ARCH == 9 */`，1929–2662 行），不是空桩：`v9_cmd_draw` 会准备 fb/TLS/tiler/
描述符/驱动集/push 常量，并以一个 **MALLOC_VERTEX 作业**（Valhall 统一的 vertex→tiler→fragment
单作业）下发，带齐 VS/FS 的 shader、blend/zsd、tiler 描述符、scissor、render target mask 等。
所以 draw 是**完整下发**的，问题在其内部某个判据让片元被丢弃。

头号嫌疑：`cfg.flags_1.render_target_mask = color_attachment_written_mask(fs, &cal)`
（`panvk_vX_cmd_draw.c:2350`）。它用「着色器的 `outputs_written` 经 `cal.color_map[]` 映射」算出
本作业的 RT 写掩码——**若为 0，所有片元被掩掉**：load 清屏照常（所以 630/631 与 667 的清屏一直正常），
draw 却什么都不写（正是全部现象）。注意这与 663 的 `pipe-c c0 mask=15` 是**两套**：后者是 Vulkan
管线的写掩码（插件读的），前者是 v9 作业自己算的掩码，二者可以不一致。

**（自定更正）掩码假设基本排除**：本树 `shader_enums.h:1028` 是 **`FRAG_RESULT_DATA0 = 4`**（不是 16），
故日志里的 `v9 nir stage=4 out=10` 正是 bit4＝DATA0 已写，`(0x10>>4)&0xFF = 1`，
`render_target_mask` 应为 1（正常）。

**作业结构（v9.xml 源码）**：v9 有两种渲染作业——**`Malloc Vertex`**（aggregate 384B：Header/
Primitive/InstanceCount/Allocation/Tiler/Scissor/PrimitiveSize/Indices/Draw/Position/Varying，
`Draw` 段带 flags、vertex array、blend/zsd/occlusion 地址、**FS 的 Shader Environment**——即一个
"顶点+分块+片元"的统一作业，**但没有 RT/FB 地址段**）与 **`Fragment`**（Payload 带
`Framebuffer`，其 `Render Target` 结构才有 RT 地址/stride/format）。
- draw 侧（`v9_emit_malloc_vertex_job`）只发 **MALLOC_VERTEX**（每个 draw 一个）；
- **Fragment job 在 batch 关闭时**发（`jm/panvk_vX_cmd_buffer.c:220` → `panvk_cmd_prepare_fragment_job`），
  条件是 `batch->fb.desc.cpu && (vtc_jc.first_tiler || render.fb.needs_store)`，fb 描述符由
  `pan_emit_fb_desc` 生成（含 RT 地址）。
- 清屏（630/631/667 的红/绿/蓝）走的应是这条 pass 级 Fragment job（`needs_store` 为真）；而
  **draw 的片元若依赖 MALLOC_VERTEX 内的 FS 路径**，断点就在：该统一作业是否真的按 v9 硬件期望
  执行了片元、`fb.desc` 是否为 NULL、`vtc_jc.first_tiler` 是否因 MALLOC_VERTEX 未被当作 "tiler"
  而为 0（`pan_jc_add_job` 的 first_tiler 只认 TILER 类型）、以及 MALLOC_VERTEX 与 Fragment job
  是否重复/互斥地消费同一 tiler 列表。

⇒ **真机验证顺序**：① 打印 `batch->fb.desc.cpu`、`vtc_jc.first_tiler`、`needs_store`（batch 关闭处）；
② 打印 v9 rtmask 行（已加）；③ 若 `first_tiler=0`，查 `pan_jc_add_job` 对 MALLOC_VERTEX 的
`first_tiler` 记账是否漏了该类型——这正好符合"清屏有、draw 无"。次要候选：fb.bo 追踪
（`panvk_vX_cmd_buffer.c:254` 的 "TODO(v9): fb.bo_count/bos tracking not implemented"）。

**★ 内核侧现成诊断（`d2r` 行，证明 v9 draw 作业无故障完成）**
`NativeMali.cpp` 的 `submit()` 对非 fragment 链打印
`d2r slot=… ty=… cfg=… raw=… st1=… ch=…`，其中 `raw` 是 JOB_INT(0x1000)：
`raw=2` = slot 1 的 DONE 位（无 fault，fault 位是 bit17=0x20000），`ch` 是链状态字（1=完成）。
最近各轮（664/669）CA 的 draw 链全部是：
```
d2r slot=1 ty=11 cfg=85b00 raw=2 st1=5 ch=1     ← MALLOC_VERTEX 完成、无 fault、链完成
```
673（重编 bridge 的 selftest）里有一条 `raw=20000 st1=5 ch=58` —— **fault**，对应那个坏掉的
最小复现，进一步说明重编 bridge 不可信。
⇒ 结合"作业结构/提交顺序/跨链依赖/掩码"都已核实正确：**v9 draw 作业完整、无故障地跑完了**。
剩余唯一可能是**静默丢几何**：VS 产出退化/NaN 位置（被 tiler 静默剔除、不报 fault）→ tile 列表为空
→ Fragment job 只做清屏；或 tiler 列表未被 Fragment job 消费。这类问题需上真机取 tiler 列表/VS 输出
（或在有人看屏时用最小三角形复现），不能靠静态分析再推。

**diag675（已构建，ICD `f1783daa`，待设备恢复后跑）**：两处日志：
① v9 路径的 `v9 rtmask mask=%x out=%llx cm=%x,%x,%x,%x rtc=%u`（作业掩码、着色器
outputs_written、cal.color_map 前 4 项、rt_count）；
② batch 关闭处的 `v9 close fb=%d first_tiler=%d needs_store=%d needs_load=%d vtc_jobs=%u frag_jobs=%u`
（fragment job 的门：`fb.desc` 是否为 NULL、是否分过块、是否要 store、两条 job 链的作业数）。
判据：`mask=0` ⇒ 掩码问题（虽按 `FRAG_RESULT_DATA0=4` 推算应为 1，仍需实测）；`mask!=0` 但
`fb=0` 或 `first_tiler=0 且 needs_store=0` ⇒ Fragment job 没发，画出的 tile 无人着色；
`mask!=0` 且 `fb=1/first_tiler=1` ⇒ tiler 列表为空或 FBD 与作业不匹配——接着在
`v9_emit_malloc_vertex_job` 里打印 `spds.pos_triangles` 的分配、`tiler.ctx.valhall.desc`、
`vary_stride/vertex_packet_stride`、`cfg.draw_mode`、`index_count`，并（在有人看屏时）用
一个已知的三角形最小复现核对。

**diag674 事故（设备挂起，自动复位未触发）**：674 用重编后的 bridge（加了像素值直写内核日志）
启动后设备再未回 fastboot，USB 层完全无设备（adb/fastboot/Windows PnP 都没有），已 >50 分钟。
`auto-bcb-delay` 是内核线程（`MtTouchSpi.cpp` 的 `lateLoop`，`IOSleep(10000)` 计到 600s 调
`systemReset()`）——**内核活着就必复位**；未复位说明内核已停在（很可能：self-test 的真实 GPU draw
触发作业超时，`ml-timeout-lock-panic-scale=40` 把它变成 panic，panic 停住全部 CPU，复位线程随之停止）。
⇒ **事故性质**：复位机制本身没坏（内核线程），是 GPU 硬挂 + panic 把它停住了；需要**长按电源手动重启**。
⇒ **安全教训（写死）**：**不要在生产/无人值守轮次里跑会真实绘制到 GPU 且无人监管的 self-test**
（`mali-selftest=1`）；它可能挂 GPU。最小复现的调试应放在有人看屏的窗口，或用 `mali-skip-draws` 之类
不提交真实几何的路径。

**★ 674 事故的现场复盘（用户手动重启后回读 t≈110→18522 的持久化日志）**
关键纠正：**内核没有 panic、也没挂死**——会话活了 **5.1 小时**（`uptime_s=18522`，t=18516 仍有触控
事件，`TSP p dn/upf`）。真正失效的是**复位线程本身停了**：
```
（末条心跳）TSP ev t=110 up=114 … uc=124/27
d2sub fail pid=147 raw=20000 jsst=80000005 st0=5 st1=5 ch=58   ← GPU 提交故障（slot1 fault 位 0x20000）
d2cfault pid=147 0 head=1bf4580
cpu_signal failed in DebuggerXCallEnter   ×3                  ← 内核调试器入口（其他 CPU 同步失败）
（此后 TSP ev 心跳再无出现；触控线程照常到 t=18516）
```
因果链：pid 147（一个走插件 GPU 栈的客户端）的 draw 在 t≈110 **GPU 故障** → 内核调试器陷阱 →
`lateLoop`（兼做触控/心跳/复位的那个线程）停摆 → 永远走不到 t=600 的 `systemReset()` →
5.1 小时不重启。用户看到的"一排压扁苹果 logo"是冻结/错位的开机画面（显示侧）。
⇒ **失效原因钉死**：**复位逻辑寄生在一个还会做 kprintf/触控/心跳的线程里，任何让该线程停摆的
内核事件（这里是 GPU 故障 + 调试器陷阱）都会连带废掉自动复位**。
⇒ **处置**：① 立即移除 `mali-selftest` 的 bundle-加载自检（本文件 0.33 已记录，插件已改，
自检仅留给有人看屏时的 usertest/gpu_test）；② diag675 用**普通会话**（只带 `sheng-fb-gpu=1`）验证
`auto-bcb` 到 600s 能正常复位；③ 中期：把复位挪到一个**极简单独线程**（只 IOSleep + 时间判断 +
写 BCB + systemReset，不做 kprintf/触控/Mali 调用）——需要内核重建，作为恢复可靠性的正解排入。

**diag675 验收：① 复位确认恢复** —— 普通会话 08:05 启动、**08:16:26 自动回 fastboot**（≈600s），
复位链路完好。**② v9 诊断把最后几个假设全部钉死**：
```
v9 rtmask mask=1 out=10 cm=0,1,2,3 rtc=1            ← 作业的渲染目标掩码=1，正确
v9 close fb=1 first_tiler=1 needs_store=1 vtc_jobs=1 ← draw pass：fb 在、分块链在
d2r slot=1 ty=11 cfg=85b00 raw=2 st1=5 ch=1          ← MALLOC_VERTEX 完成、无 fault
pass-end id=2 draws=2                                 ← 显示 pass 确有 2 个 draw
（另一组 `v9 close fb=0 vtc_jobs=1` 是 compute 批次 ty=4，与显示 pass 无关）
```
⇒ 掩码 / fb 描述符 / 分块链 / 提交顺序 / 作业完成——**全部已是正确值**。唯一剩余环节：
**几何 → tiler 列表 → 片元**（VS 位置输出退化使 tiler 列表为空，或 tiler 列表未被片元 job 消费）。
下一步探针：在 ICD 提交完成后读 tiler heap 的头部（tile list 指针）与/或 POSITION 变体的
`spds.pos_triangles` 内容，区分这两者。

**diag676 探针（ICD `7b912e6c`）**：`jm/panvk_vX_gpu_queue.c` 在 **vtc 链同步提交完成之后、
frag 提交之前**，`panvk_priv_bo_invalidate(dev->tiler_heap,0,64)` 后读 tiler heap 的前 8 个字
（`v9 heap …`）。内核提交是同步的（`submitAndWait`），此刻 tiler 已跑完、tile 列表已写入堆：
- 有 draw 的批次后 `v9 heap` 非零 ⇒ 几何确实进了 tiler，断点在片元 job 的消费/FBD；
- 全零 ⇒ VS 没产出有效图元（位置退化），断点在顶点/POSITION 变体。

**676 结果：探针没打出来，但顺带排除了"tiler heap 无后备"这个假设。**
- `v9 heap` 缺失的原因：tiler heap 以 `NO_MMAP|ALLOC_ON_FAULT` 分配，`priv_bo.addr.host` 为 NULL，
  探针条件不成立。但 shim 早已处理：`PANFROST_BO_HEAP` 且 ≤8 MiB 走 `mali_bo_alloc_direct`（真实内存）；
  日志确认 **`md heap real 4194304 va=200000`**：本板 4 MiB 的 tiler heap 是**真实后备、有 PTEs**。
- 也就是说 shim 注释里"lazy backing is the next kernel ABI step"对 4 MiB 堆**已经兑现**，
  "tiler 写不进 tile 列表"不成立。
- 676 同时复核：`v9 rtmask mask=1`、`v9 close fb=1 first_tiler=1`、`draws=2` 全部正常。

**diag677（ICD `a3d2ecc3`，待跑）**：在 `v9_emit_malloc_vertex_job` 打印顶点阶段自身的数值
`v9 vs nopsiz=%u sec=%d wreg=%u sreg=%u gsize=%u slots=%u secvary=%u pos=%llx var=%llx`
（POSITION 变体在二进制里的偏移 `no_psiz_offset`、IDVS 拆分开关、寄存器数、varying 布局字节数/
槽数、两个 SPD 的设备地址）。判据：`nopsiz=0` 或 varying 布局与 `secvary` 明显不符 ⇒ 位置/IDVS
变体是错的（这正是参考注释里"vkcube-only hardcoded guess"所在），断点钉在顶点阶段。

**677 结果：顶点阶段的数值自洽，且解释了 sec=0 不是 bug。**
```
v9 vs nopsiz=0 sec=0 wreg=32 sreg=32 gsize=0 slots=2 secvary=0 pos=869040 var=0
```
- `sec=0`/`gsize=0`/`var=0` 三者一致：Valhall 的**扩展 FIFO**（`VALHAL_EX_FIFO_VARYING_BITS`）
  机制下，VS 写的 varying 若全部落在 position + FIFO 位内，编译器就不生成 secondary varying
  着色器（`bifrost_compile.c:4599` 的判定），varying 由硬件 FIFO 承载——所以包步长 16（仅位置）
  也是这类配置的正确值（参考实现 `pan_jm.c` 同样处理）。
- 位置着色器 SPD 有效（`pos=869040`）、`nopsiz=0` 正常、寄存器数 32 正常。
⇒ 顶点阶段**信息不是错的**，断点在更细的硬件执行层（IDVS/FIFO 的实际行为）。
下一步：`PANVK_DEBUG=trace` 让解码器把**实际提交的 MALLOC_VERTEX 作业**完整打印出来
（pandecode，含 tiler 描述符/primitive/shaders/attributes 的真实字段），与参考配置逐项对照。

**678 的静态补充**：v9 分支**并非缺属性路径**——`v9_emit_vs_attrib` + `v9_prepare_vs_driver_set_ex`
会为每个有效属性下发 ATTRIBUTE 描述符，并为每个顶点缓冲下发 `BUFFER` 描述符
（`cfg.address = vb->address; cfg.size = vb->size`）。所以关键收窄为：**顶点缓冲地址本身是否为 0/未绑定**。
**diag678（ICD 待跑）**：在 `v9_prepare_vs_driver_set_ex` 里打印
`v9 vb n=%u av=%x bv=%x b0=%llx/%llu b1=%llx/%llu`（顶点缓冲数、`attributes_valid`、
`bindings_valid`、前两个绑定缓冲的地址/大小）。判据：`b0=0` 或 `bv=0` ⇒ 顶点数据没绑定，
VS 读垃圾 → 无图元（断点在绑定/描述符链）；地址非零 ⇒ 断点在更下游的硬件读取。

**678 结果：顶点缓冲已绑定，但规模可疑。**
```
v9 vb n=1 av=1 bv=1 b0=89d000/96 b1=0/0
```
- `bv=1`、地址 `0x89d000` 非零 ⇒ 顶点缓冲**确实绑定**；
- 但 `av=1`（只有 1 个属性）而 CA 的 Metal 描述符有 4 个（Float4@0/Float2@16/Float2@24/Half4@32）；
- 缓冲仅 **96 字节 = 6 顶点 × 16**，而 Metal 的 stride 是 48（6 顶点需 288 字节）。
  ⇒ Vulkan 层的顶点输入（stride/属性）与 Metal 描述符可能不一致——若 stride 被译成 16，
    VS 按错误步长取位置（把 texcoord 当位置），几何退化、tiler 收不到图元。
**diag679（ICD `060c8067`，待跑）**：打印 `v9 vi stride0/a0_fmt/a0_off/a0_bind/a1_fmt/a1_off`
（管线顶点输入的步长与头两个属性的格式/偏移/绑定）。判据：`stride0=16`（或 `a0_bind` 指向错缓冲）
⇒ 运行时/管线把 Metal 顶点描述符译错，修顶点输入映射即可；`stride0=48` ⇒ 转向硬件属性读取。

**679 结果：stride 16 / UINT4 / 单属性是"顶点拉取"的哑元，不是翻译错误。**
```
v9 vi stride0=16 rate0=0 a0_fmt=107 a0_off=0 a0_bind=0 a1_fmt=0 a1_off=0
```
- `a0_fmt=107` = `VK_FORMAT_R32G32B32A32_UINT`（16 字节），**单属性、stride 16**：运行时的
  Vulkan 顶点输入只挂一个 UINT4 哑元，真正的 Metal 顶点描述符（Float4@0/Float2@16/Float2@24/
  Half4@32、stride 48）编译进着色器，由**着色器自己经描述符抓顶点**（vertex pulling）。
- 所以"96 字节/stride16/1 属性"并不等于翻译错误；633 的 dump 里真正的顶点数据是
  `vertex buffer 262144+320`（Metal 侧 256 KB 池）。
⇒ **最后的对账点**：运行时把 Metal 顶点缓冲塞进 v9 的 dyn bufs（动态缓冲描述符）时，
地址/大小/绑定槽是否与着色器里顶点拉取期望的槽位一致。下一探针：打印 v9 驱动集的 dyn bufs
（`cmd_fill_dyn_bufs` 后的 BUFFER 描述符的 address/size）与 `vs_desc_info->dyn_bufs` 的槽位表。

**顶点拉取已确认是运行时设计，不是 bug**：`metal2vulkan` 里有
`pulled_vertex_buffers`/`PulledAttribute`/`vertex_fetch_projection_for`（`pipeline/compile.rs`），
Vulkan 顶点输入的 UINT4/stride16 哑元是它的"顶点拉取"方案的一部分——顶点数据由着色器经
描述符读取。`cmd_prepare_shader_res_table` 的结构也已核对正确（entry 0 = 驱动集——含属性描述符/
哑采样器/dyn bufs/顶点缓冲；entry 1..N = 运行时的描述符集）。静态层面已无可疑项。
**diag680（`mali-panvk-debug=trace`，待跑）**：让 PanVK 的 pandecode 把**实际提交的
MALLOC_VERTEX / FRAGMENT 作业**完整解码（tiler 描述符、primitive、FBD、shaders 的真实字段），
与 `pan_jm.c` 参考配置逐项对照。注意 trace 的输出较大（日志环有限），且它会让提交走
`drmSyncobjWait` 慢路径。

**680 结果：trace 从未生效——`PANVK_DEBUG` 被插件覆盖。**
- 插件在设备打开处强制 `setenv("PANVK_DEBUG","startup",1)`（为避开非一致缓存导致的
  sync-bit abort），**覆盖**了 `startDumpFromBootArgs` 先设置的 `trace`，所以解码器没有输出。
- **diag681**：插件改为把已有的 `PANVK_DEBUG` 与 `startup` **合并**（`prev,startup`），trace 真正生效。

**构建纪律（再次踩到，写死）**：`ninja … | grep -i "error\|Linking"` 的 **grep 退出码恒为 0**，
即使编译报错，`&&` 链和 mk 脚本也会继续、用**旧 dylib 打包**。以后构建判据必须是
**ICD hash 变化**（`sha256sum`）或 `ninja … | tail` 里出现 `Linking target`，并在打包前核对。

## 0.34 ★★★ diag681→682：v9 实现与上游参考（zenithblue jm-v9 002 补丁）逐行对比——实现一致，转向 tiler heap 读回

**参考来源**：GitHub `zenithblue-oss/panvk-kbase-android` 的 `patches/jm-v9/`（31 个补丁，
Mesa 26.3 基线上的 v9 Valhall JM 后端；002 补丁即本树 v9 draw 实现的移植来源，连
`panvk_skip_fs`/`PANVK_TESS_NOCULL` 诊断开关都相同）。逐行对比结论：

- `v9_translate_prim` / `v9_emit_vs_attrib` / `v9_prepare_vs_driver_set_ex` /
  `v9_prepare_blend_zsd` / `v9_emit_scissor` / `v9_emit_malloc_vertex_job` / `v9_cmd_draw`：
  **字段级完全一致**（PRIMITIVE/INSTANCE_COUNT/ALLOCATION/TILER/SCISSOR/PRIMITIVE_SIZE/
  INDICES/DRAW/POSITION/VARYING 及 `vertex_array.packet=true`），无移植丢失。
- 002 的 `cmd_prepare_fragment_job` bbox clamp、`cmd_prepare_tiler_context` 的
  `first_provoking_vertex`（PAN_ARCH≥9）本树均已具备；`panvk_macros.h` case 9、
  `panvk_physical_device.c` case 9 均已修。
- **本树与 002 的实质差异只在 UAPI 层**：002 是 kbase（job atoms、CS|T|V core_req、
  CPU 侧 wait 依赖性），本树是 panfrost DRM（syncobj，内核 NativeMali.cpp 同步
  submitAndWait）。d2r 已验证 vtc 链 `raw=2 st1=5 ch=1`（done、无 fault）⇒ 作业被消费。
- 已知未移植、但**不是首帧黑屏原因**：007（重提交时重置 DRAW.vertex_array 的 GPU 回写
  指针——只影响同一 batch 的第二次重放）、023（GROW_ON_GPF 的 top 只到 2MiB 步长——本树
  是 4MiB 固定真内存 heap，不 grow）。
- 其余 002 内容（compute/dispatch、event、precomp、frame_shaders）与 draw 无关。

**⇒ 结论**：C 代码字段打包已无可疑。剩余的未知被压缩为两处：**tiler 是否往 heap 写了
tile list**（VS/IDVS 执行）与 **fragment job 是否消费了 tile list**（FBD/tile 边界）。
diag676 的 heap 探针因 `NO_MMAP`（addr.host=NULL）从未生效；shim 的 `mmap()` 走
`IOConnectMapMemory64` 对真 BO 是有效映射（`sample_positions` 同路径已工作）。

**diag682 改动（三处）**：
1. `panvk_vX_device.c`：tiler heap 去掉 `PAN_KMOD_BO_FLAG_NO_MMAP`（保留
   `ALLOC_ON_FAULT`）⇒ `pan_kmod_bo_mmap` 映射 4MiB 真 heap，探针可读。
2. `jm/panvk_vX_gpu_queue.c`：vtc 提交后同步读回三块并打日志——
   `v9 heap`（heap 本体前 32 字节：非零 = tiler 写了 tile list）、
   `v9 heapdesc`（TILER_HEAP 描述符，GPU 回写 base/top/bottom）、
   `v9 tctx`（TILER_CONTEXT 描述符：hierarchy_mask/fb 尺寸/heap 指针）。
3. 插件清理（Step 0）：回退 diag669 的 `case 500: return 80;` 实验残留（恢复上游
   narrowXR 行为）；删除 diag666 的 `pre` 探针块（每帧 400 次读 surface + dcache flush，
   证据已归档）；`kSurfaceFlush=true` 保留（631 能出图的配置）。

**判据**：`v9 heap` 全零 ⇒ VS 没产出有效图元（位置/IDVS 执行层，最深处）；
非零 ⇒ tiler 有数据，断点在 fragment job 消费（FBD/tile 列表/提交依赖）。
`v9 heapdesc` 的 top 回写与否同样指示 tiler 是否启动。

**diag682 结果（探针首次生效）**：
```
v9 heap ff00ff00 ×8                                  ← heap 开头 32 字节 = 未初始化 DRAM 残留
v9 heapdesc 00000329 00400000 00200000 00000000 00210400 00000000 003fff00 00000000
             [0]type|buf [1]size=4M [2-3]base=0x200000 [4-5]bottom      [6-7]top
  后续快照：bottom 0x210400→0x212400（+8KB，tile list 在分配）；top 0x3fff00/0x3fb680/0x3cab80（在动）
d2r slot=1 ty=11 cfg=85b00 raw=2 st1=5 ch=1  ×13   ← MALLOC_VERTEX 链全部 done、无 fault
d2r slot=1 ty=4  cfg=85400 raw=2 st1=5 ch=1  ×11   ← COMPUTE 链（m2v 的合并作业）
d2sub ok raw=1 jsst=5  ×N                            ← FRAGMENT 链（type 9 走 d2sub 路径）
wb #4 id=10 nz=66065/66065 mid=ff000000              ← surface 全是黑色 BGRA（alpha 计入 nz）
gop frame nz=0/64；dswap xfer=0                      ← 显示路径仍未传输
```
- **tiler 活着**：bottom/top 由 GPU 回写且持续变化（每次 draw 分配 tile list）。
- **但 heap 开头 32 字节是 0xff00ff00 未初始化图案**——tile list 数据不在此处（polygon list 空 entry 或
  数据在 bottom 附近）。shim 的 mmap 是 non-cacheable，读数可信（priv_bo_invalidate 的 no-op 无碍）。
- 注意 v9 的 fragment job type = **9**（内核 d2jt fallback `slot==0 ? 9 : 4` 证实），MALLOC_VERTEX = 11。
- **diag683 探针**：扫描 heap 前 128 KiB 统计非 0xff00ff00 字（定位真实 tile 数据）；打印 fragment job
  的 `bnd`（tile 窗口）与 `fb`（FBD 标签指针）；打印 FBD 首 RT 的地址（应是 surface 的 GPU VA）。

**diag683 结果**：
```
v9 frag bnd 0,0 48,1 fb=855005 area=0,0 783,31   ← tile 窗口从 tiling_area 正确推导（一个 783x31 的小 pass）
v9 frag bnd 0,0 0,0 fb=89d081 area=0,0 15,15     ← 16x16 的 glyph/图标 pass
v9 hscan nz=0/32768                               ← heap 前 128 KiB 无一非填充字
v9 rt fbd=... rt0=04000000 06888c99 00002801 00000000   ← 这些是格式字；地址在 [8-9]（writeback_buffer.base）
```
- **tile 窗口**：`bound = tiling_area_px >> MALI_TILE_SHIFT` 与 area 完全一致 ⇒ 不是 bound 退化。
- **FBD tag** = `FRAMEBUFFER_POINTER { zs_crc_extension_present, render_target_count }`（pan_fb.c:792），
  `fb=855005` ⇒ 5 个 RT，`89d081` ⇒ 1 个 RT —— 正常。
- **v9 RENDER_TARGET 布局**（v9_pack.h）：[0] internal_format/flags、[1] writeback_format/block/msaa/swizzle、
  **[8-9] writeback_buffer.base（渲染地址）**、[10-11] stride、[12-15] clear color。
- **top 的语义**：读到的 top = chunk_end − 已用（0x600000 初值 → 0x3fff00 → 0x3fb680 → 0x3cab80，分别为
  0x100/18 KiB/218 KiB），**tile list 从 chunk 顶向下写**，所以数据在 `[0x3cab80, 0x400000)`——前 128 KiB
  的扫描区域看不到它。
- **diag684 探针**：heap 双区域扫描（底部 128 KiB + 顶部 256 KiB，统计 0xff00ff00 填充 / 0 / 有内容）；
  RT 打印扩展到 writeback base 与 clear color；打印 VS 的 dyn bufs 描述符（vertex pulling 的顶点缓冲）。

**diag684 结果——决定性：tiler 从未写入 tile 数据，断点在 VS/IDVS。**
```
v9 hscan lo=0/32768 hi=65536/65536 z=0        ← 顶部 256 KiB 全是 0xff00ffff（另一种未初始化图案）
v9 hzhi 3932160: ff00ffff（整段同一值）
v9 rt ... wb=0000000001510000 row=0x310 surf=0x680 clr=ff000000 ...   ← RT 地址/步长/clear 全部正常
v9 dyn n=0                                    ← VS 无动态缓冲（顶点数据走普通描述符集）
```
- `fb=855000` pass 的 clear 颜色 = `ff000000`（黑色 BGRA）——**屏幕黑的第一层原因就是 clear 自身是黑的**；
  `wb` 地址（0x1510000 起的多块小 surface）与 FBD/RT 一致，**fragment 的写目标没有问题**。
- **top 的移动（0x3fff00→0x3cab80）只是固件的 chunk 记账，不是数据写入**：整个 4 MiB heap
  （含 top 下方区域）都是未初始化 DRAM 图案 ⇒ **没有一个三角形到达 tiler**（polygon list 全空）。
- FBD tag 解析（pan_fb.c）：`FRAMEBUFFER_POINTER { zs_crc_extension_present, render_target_count }`。
- v9 RENDER_TARGET（v9_pack.h）：[0-1] 格式/开关，[2-3] 保留，**[8-9] writeback_buffer.base**，
  [10-11] row/surface stride，[12-15] clear colour —— diag683 打印的 [0-3] 不含地址。
- **⇒ 下一步聚焦 VS**：diag685 打印 push uniforms（sysval 布局：blend[0-3]、push_uniforms[4-5]、
  printf[6-7]、viewport scale[8-10]/offset[11-13]、first_vertex[14]/base_instance[15]）与
  `vs->info.vs.idvs`、`outputs_written`、`fau.total_count`、`tls_size`。
  已知：VS 写 POSITION（outputs_written bit0）、inputs_read 的 0x8000（location 15）是**编译前** NIR
  位图（`nir_assign_io_var_locations` 会压到 location 0，与 av=1 一致，不是矛盾）。
  顶点拉取的真实数据走普通描述符集（dyn bufs n=0 不是问题）。

**diag685–687：VS 输入侧全部排除，最终锁定「tiler 是否执行了 position shader」。**
```
diag685  v9 push idvs=1 out=400001 fau=5 tls=0: 41000000 41000000 3f800000 ...   ← FAU 5 个 u64，float 常量合理
         后续 draw 的常量按 256→128→64→32 递减（mip 链），非零且随 pass 变化
diag686  v9 b0v 00000000 3f800000 00000000 ...                                  ← 顶点 0 = (0, 1.0)，真实 quad 坐标
         （后续 b0v 读取失败是 shim 读取接口对未映射 sub-BO 的限制，前两次成功足够）
diag687  v9 cull cf=0 cb=0 ccw=1 zmin=0 zmax=1                                  ← 剔除本来就关（强制无剔除实验无效）
         v9 scissor 0,0 511,15 vp=512x16 ...                                     ← scissor 为有效矩形
         hscan 仍全填充、surface 仍全黑                                           ← 与排除项吻合
```
⇒ VS 的配置（idvs/SPD/FAU）、输入（顶点数据/push 常量）、光栅状态（cull/scissor/z）全部正常，
但 tiler 里没有一个三角形。**diag688**：读 position shader 的 SPD（stage 编码在 word0 bits 4-7、
binary 地址在 words 2-3）与代码头 16 字节——确认 tiler 侧到底有没有可执行的 VS 代码。

**diag688–692：VS 侧完成排除；卡点收缩到「MALLOC_VERTEX 的固件执行」。**
```
diag688  v9 spd 869040: w0=80000138 (type=8|stage=3=VERTEX|ra=2) bin=865180
         v9 bin: 30003d7c 08668008 0000437d 00a8c300              ← 有效 Mali ISA 头
diag689  v9 dset0 n=2: desc0 type=2(TEXTURE), desc1=0x869080 类 VA   ← 描述符集已填充
diag690  v9 asm: LD_ATTR_IMM.v4 @r0:r1:r2:r3, r60,r61 → IADD r3,r61 → 3×FMA（u0/u1/u2 常量）
         → LEA_BUF_IMM table:0xD → 5× STORE.i32.istream（位置 x/y/z/w=1.0 与 1 个 varying）
         ← 合法的 malloc_idvs position shader：输入→变换→istream 输出
diag691  023 的 top 修正（base+2MiB）无效；固件仍把 top 改成 chunk_end-0x100
diag692  heap 顶部 8 KiB（polygon list 区）清零有效（z=2048），tiler 仍不覆盖任何 entry
         tctx: polygon_list=0x3fff80 由 tiler 回写、hierarchy_mask=0xff、heap 指针有效
```
- **上游对照（zenithblue 001）**：kbase 的 atom 提交就是「jc + core_req」交给内核，无额外
  tiler 初始化；我们的 jscfg = 0x85000|type<<8（vendor 逆推，frag 已验证）与上游语义等价。
- **结论**：从描述符、shader 代码、输入到光栅状态，panvk 侧已无任何可疑字段；tiler 处理
  job（回写 polygon_list/top）但从不执行 malloc-vertex 的 VS 也不写 tile。**diag693**：只给
  vtc 链的 JS_CONFIG 加 START_MMU（bit 15，panfrost 在 HW_ISSUE_10649 下设置的值）；
  frag 链保持原值，fault 不会波及已验证的 clear 路径。

**diag693 结果：START_MMU 有害，已回退。** `d2r cfg=8db00` 生效、st1=5（done），但链头异常字
`ch=0`（正常时硬件写 1）且 binning 仍空、画面仍黑。内核已恢复 0x85000 并重建（kernel.macho
14:18，sha 74746fb2）。

**参考项目调试史（FristOneRR-Panvk-Source，47 commits）带来的新线索：**
- 他们的 tiler heap 是 **128–512 MiB grow-on-fault**，并在日志里见过 **0x60 OUT_OF_MEMORY**
  （低于 128 MiB 时）——我们的固定 4 MiB 可能太小，让 tiler 在 bin 之前就失败。
- 其它修复（首个 vtc 链被 warmup 分支丢弃、atom 表满丢 job、tiler heap 串行化）都对应
  kbase 用户态实现，panfrost uapi 的我们无此问题。
- **diag694**：tiler heap 4 MiB → **8 MiB**（shim 真内存 BO 的窗口上限）；heap 扫描窗口改到
  top=base+2 MiB 的 chunk 尾部 [base+0x1c0000, base+0x200000)（数据应在此处）。若 8 MiB 仍空，
  下一层是「扩内核的 GPU VA 窗口以容纳 ≥32 MiB 的真内存 heap」。

**diag694/695 结果：heap 大小与 hierarchy 均非根因；软件侧正交实验已穷尽。**
```
diag694  heap 8 MiB：chunk 尾部 [0x1c0000,0x200000) 仍是 DRAM 图案（tiler 连 polygon list header
         都不写）、画面黑。heapdesc size=0x800000、bottom/top 仍被回写（0x210400/0x3fff00）。
diag695  hierarchy_mask=0（v12+ 的「交给硬件」值）：tiler 连 heap 描述符都不再回写
         （bottom=base、top=base+2M 原样）——比 0xff 更糟，回退。
```
d2qp 确认：ShaderPresent=5（双核）、TilerFeatures=0x809（512B bins、8 级）——tiler 存在且合理。
`pan_select_tiler_hierarchy_mask` 对小 FB 返回 0xff 是算法正常输出，非 bug。

**★★★ 卡点（2026-12-12 14:50）**：panvk 侧每一个软件可见的字段都已对照可工作的参考实现并
实测排除；tiler 收到 MALLOC_VERTEX job 并报完成（st1=5、raw=2、异常字=1），mask=0xff 时回写
描述符（polygon_list=0x3fff80、bottom/top），但**从不执行 VS、从不写 heap 任何位置**
（8 MiB 全量扫描只有 DRAM 图案）。位置输出走 istream（硬件内部流），驱动侧无需填表；SPD/描述符/
汇编均已验证合法。**剩余未知超出用户态可观测范围**：(a) GPU 固件对该 job 的调度条件（真机 kbase
下的 job dump 才能对照）；(b) 内核提交层尚缺的隐含初始化（kbase 源码不可得）；(c) 硬件/固件版本
组合的特殊行为。设备已刷回干净状态（diag696：全部探针、配置恢复）。

**diag697 结果——决定性：GPU 从未到达 VS。** `v9 va packet=1 w2=00000001 w3=00000000 w4=00000000`
（DRAW.vertex_array 的 packet 位始终为 1、pointer/stride 始终为 0）。007 补丁证实首次提交 CPU 只设
Packet，**GPU 负责分配顶点数组并回写 pointer**——packet 未消耗说明 GPU **从未分配顶点数组、VS
从未启动**。tiler 核心确实工作（回写 polygon_list/top/bottom、分配 heap 空间），但停在「顶点数组
分配」之前。内核电源审查：`gpuPowerOn` 开启了 L2/shader/tiler 核心，电源非根因。

**diag698**：实现 002 的冷启动重试（首次 vtc 链提交后再提交一次，注释明确「cold GPU power domain
vs job-slot watchdog」会导致首个 vtc 链「假 done」）。判据：`v9 va afterretry` 的 packet 是否被消耗、
pointer 是否非零——若仍为 1 则冷启动非根因。

**JS_CONFIG 位定义的最终澄清（panfrost_regs.h，源自 ARM regmap）**：Linux panfrost 的布局是
bits 8-9 START_FLUSH、bit10 START_MMU、bit11 JOB_CHAIN_FLAG、12-13 END_FLUSH、14 flush-reduction、
15 DISABLE_DESCRIPTOR_WR_BK、16-19 THREAD_PRI。**diag693 的「START_MMU=bit15」实际设成了
DISABLE_DESCRIPTOR_WR_BK——这正是链异常字=0 的原因**；真正的 START_MMU（bit10）在 vendor 布局里
是 job-type 字段的高位，不能单独设置。而 vendor 真机抓到的 0x5300/0x5B00 证实 **iPadOS 固件的
bits 8-11 就是「job 头 type」字段**（CACHE_FLUSH=3、MALLOC_VERTEX=0xB），我们的 jscfg 构造与
vendor 一致。⇒ JS_CONFIG 层再无差异嫌疑。

**★★★ 关键参照项目（2026-12-12 调研）：`Dracen-W/MaliMetal` + `Dracen-W/Mali-G52`**——与我们是
同一套栈（Metal→metal2vulkan→PanVK→自研 XNU 内核驱动 NativeMali→Mali），**已在 iOS 16.7.16 真机
跑通完整 UI 渲染**（SpringBoard/backboardd/QuartzCore）。区别仅 GPU：它是 Bifrost v7（PanVK v7），
我们是 Valhall v9，但内核提交层与踩坑高度可比。其 `docs/IOS16_BRINGUP_PITFALLS.md` 与
`docs/ARCHITECTURE_AND_BRINGUP.md` 的要点：
- **Mali-G52 的 `NativeMaliJobSlot::configValue` 与我们内核的 jscfg 逐位对照**：它设
  `JS_CONFIG_THREAD_PRI(8) | START_FLUSH_CLEAN_INVALIDATE | END_FLUSH_CLEAN_INVALIDATE |
  ENABLE_FLUSH_REDUCTION`，**并且每次提交都写 `JS_FLUSH_ID_NEXT`**；它不设 START_MMU（v7 无
  HW_ISSUE_10649）。我们内核的 0x85000 含 ENABLE_FLUSH_REDUCTION（bit14）却**从未写 flush id**。
- **diag699（依据此差异）**：jscfg 0x85000 → **0x81000**（仅清 bit14），让每个 job 做完整
  start/end cache clean+invalidate，排除「flush reduction 未配套 flush id 导致 VS 读到旧顶点数据」。
- 其它已验证要点：提交前 flush BO（我们 storeAll() 已做）、新 BO 清零并 clean+invalidate 到 PoC、
  JS0=fragment/JS1=vertex+tiler（我们一致）、作业头/链式 Next 指针打包（我们一致）。

**★★★ diag699 结果：修正了「VS 从未运行」的旧结论——GPU 确实为部分 draw 运行了 VS！**
```
d2r slot=1 ty=11 cfg=81b00 raw=2 st1=5 ch=1        ← flush reduction 已关闭，链仍正常完成
v9 va packet=1 w2=00000001 ×8                       ← pointer=0（这 8 次未处理）
v9 va packet=1 w2=00210001 ×2                       ← pointer=0x210000（GPU 回写了顶点数组！）
v9 va packet=1 w2=00211001 ×4                       ← pointer=0x211000（同上）
```
DRAW.vertex_array 编码为 `packet(bit0) | pointer>>6`（v9_pack.h）：`w2=0x00210001` ⇒ pointer=0x210000
（tiler heap 内 base+0x10000），`w4=0x10` 是 stride。**14 次提交中 6 次 GPU 分配了顶点数组、写了
pointer/stride——即 VS 至少对这些 draw 执行过。** 这推翻了 diag697 的「GPU 从未到达 VS」判断
（当时只看首条 `w2=00000001` 的日志被 head 截断误导）。
- 但 heap 扫描仍全是 DRAM 图案、surface 仍全黑——矛盾指向：**tile 数据不在被扫窗口**，或
  **GPU 写入的顶点数组内容为空/退化**（VS 运行了但产出退化三角形）。
- **diag700**：用 shim 的全新映射（`native_mali_read_gpu_va`，绕开 CPU 缓存）读 GPU 回写的顶点数组
  内容（pointer=0x210000/0x211000 处）——直接看 VS 输出的顶点 packet 是否含有效位置。

**diag700/701 结果 + 根因：GPU 写了顶点数组指针，但数组内容从未落盘——非一致总线的脏行覆盖。**
```
diag700  v9 vabuf unreadable va=210000/211000      ← 旧读取函数只匹配 BO 基址（tiler heap 内偏移读不到）
diag701  v9 vabuf 210000: ff00ff00 ff00ff00 ...    ← 修好包含查找 + DC CIVAC 后：仍是未初始化 DRAM！
```
- `0x210000` = tiler heap base(0x200000)+0x10000：**MALLOC_VERTEX 从 tiler heap 分配顶点数组**
  （底部向上），tile list 从顶部向下——这解释了 bottom 的持续增长。
- **GPU 回写了 pointer（说明它确实处理了 job、分配了顶点数组），但该内存一个字节都没被写**：
  读回是未初始化 DRAM。而 fragment 的 clear 能落进 host-import 的 surface——差异在于
  **BoAlloc 的 BO 与 host-import 的 BO 物理页来源不同**。
- **根因（对照 MaliMetal/Mali-G52 文档「非一致总线」章节）**：`boAlloc` 里 `bzero` 后
  **没有 clean+invalidate 到 PoC**。CPU 的 bzero 在 D-cache 留下脏零行；GPU 写入同一物理内存后，
  CPU 的脏行在后续写回时**覆盖了 GPU 的写入**，所以读回是零/DRAM 图案。参考驱动对每个新 BO
  都做 clean+invalidate。
- **diag702**：`boAlloc` 的 bzero 后加 `performOperation(kIOMemoryIncoherentIOFlush)`（clean+
  invalidate 到 PoC）。这是本轮最有依据的根因修复——若成立，顶点数组、tile list 将真正落盘，
  画面应出现。

**★★★ diag702–705：找到真正的根因——内核 BO 的 `getBytesNoCopy()` CPU 视图与用户态/GPU 的
物理页是两份不同的内存。**
```
diag702  clean+invalidate 后 vabuf 仍 ff00ff00               ← 缓存假设证伪
diag703  d2boz: 内核 bzero 整个 8MB 后 cpu0=00000000 cpu16k=00000000（内核 CPU 视图确实是零）
         但 v9 vabuf 210000 仍是 ff00ff00（用户态读同一 heap 是 DRAM）
diag704  d2boz 打印 pa0/pa16：物理页地址合理、非连续（scatter-gather），PTE 映射正确
diag705  v9 heapcmp（同一 heap 起点 0x200000，双视图并排）：
         host=ff00ff00 ff00ff00 | gpuva=200000 rc=0 ff00ff00 ff00ff00   ← CPU 映射与 GPU-VA 读取一致（都是 DRAM）
         另一 heap b110000: host=00000000 | gpuva=00000000               ← 这个才是零
```
- **决定性矛盾**：内核 `d2boz` 用 `getBytesNoCopy()` 读自己 bzero 的内存 = 零；但用户态经
  `clientMemoryForType`+`IOConnectMapMemory64` 映射同一 BO、以及 shim 经 GPU-VA 读，都是
  `ff00ff00`（DRAM 图案）。**同一 BO 的 kernel CPU 视图与 user/GPU 物理页不是同一份内存。**
- 这解释了此前的全部矛盾：heap 扫描永远全 DRAM、GPU 回写顶点数组指针但内容为空、tile 全空、
  画面全黑——**GPU 和用户态一直在读一块从未被内核初始化过的物理内存，而内核的 bzero 写到了
  另一份 kernel 私有视图。**
- **diag706**：`boAlloc` 改用 `IOMemoryDescriptor::writeBytes()` 逐页清零（走 descriptor 的真实
  页路径，而非 `getBytesNoCopy` 的 kernel 视图），再 clean+invalidate。这正是 MaliMetal 文档的
  「zero-initialization hygiene」做法。**若此修复成立，顶点数组/tile list 将首次真正落盘。**

**diag706–710：逐层排除「清零方式/显式 cache/prepare」，最终精确定位到「kernel 视图 vs
user 视图的映射不一致」。**
```
diag706  writeBytes 清零      → heap 0x200000 仍 ff00ff00（无效）
diag707  PTE 探针（位置在 mapRangePages 前，读到上次残留）
diag708  EL1 clean_dcache64/flush_dcache64 显式刷 PoC → 仍 ff00ff00（无效）
diag709  allocGpuMemPages 补 desc->prepare() → 仍 ff00ff00（但 PTE 探针证明 prepare 后 pte&~0xfff==pa）
diag710  v9 heapcmp 打印 hostptr=0x105f11000（panvk 对 heap 的 mmap 地址）
         第二次客户端初始化：d2boz pa=0x1917d3000 pte0=0x20068c2c1（PTE 指向**上一客户端**的物理页，
         因 d2boz 打印在 mapRangePages 之前，是残留；真实 PTE 随后被覆盖）
```
- **精确定位**：内核 `boAlloc` 用 `getBytesNoCopy()` 清零（内核 `kIOMemoryKernelUserShared` 的
  **kernel 私有映射**），而用户态经 `clientMemoryForType`+`IOConnectMapMemory64` 映射的是
  **user 视图**；在非一致总线上这两者是**不同的物理页**（kernel 有 shadow 副本）。所以内核把零
  写进 shadow，GPU/用户态读真实页的 DRAM（ff00ff00）。这与 host-import 的 surface 能工作不矛盾：
  host-import 直接映射调用者的 IOSurface 页，没有 kernel shadow。
- **下一步（diag711）**：内核清零改为经 `IOMemoryDescriptor::createMappingInTask(kernel_task, ...)`
  映射到与用户态相同的页（或直接对 `getPhysicalSegment` 的 pa 用物理地址写零），绕开
  `getBytesNoCopy` 的 kernel shadow。

**★★★ diag711–713：根因确认——`getBytesNoCopy()` 是 kernel shadow；`map(kIOMapInhibitCache)`
才是与 GPU/用户态共享的真实页。**
```
diag711  内核经 getBytesNoCopy 写 0xDEADBEEF → 用户/GPU 读 ff00ff00（写不到真实页）
diag712  改用 desc->map(kIOMapInhibitCache) 映射 + magic，但残留的 writeBytes 循环把 magic 覆盖了
diag713  删掉 writeBytes 覆盖；magic 经 map() 映射写入：
         d2boz cpu0=deadbeef（内核 map 视图有 magic）
         heapcmp va=12610000: host=deadbeef gpuva=deadbeef  ← 真实页映射成功！
         heapcmp va=200000:   host=ff00ff00（第一个进程的 heap 仍不一致）
```
- **根因确认**：`getBytesNoCopy()` 给的是内核私有 shadow，与 `IOConnectMapMemory64` 的
  user 映射、以及 GPU 页表的物理页都不同；`desc->map(kIOMapAnywhere|kIOMapInhibitCache)`
  拿到的是**真实物理页的 uncached 映射**（与 `mapWindow()` 映射 MMIO 同一机制），三者一致。
- **残留问题**：第一个进程的 heap（va=0x200000，`dev->tiler_heap`）用户态仍读 ff00ff00，而后续进程
  的 heap（va=0x12610000）三者一致（deadbeef）。说明「map 真实页」方向正确，但**第一个 heap 的
  `IOConnectMapMemory64` 映射仍指向别处**——需查 `clientMemoryForType` 对该 client 的 handle/type
  解析，或 shim `mmap` 的 `bo->map` 缓存复用了错误指针。
- **下一步（diag714）**：在 `clientMemoryForType` 里对返回的 `mem.desc` 也用
  `map(kIOMapInhibitCache)` 显式建映射核对；并查第一个 heap 为何与其他进程不一致（handle 复用 /
  mmap 缓存）。

**★★★ diag714 决定性结果：`ff00ff00` 是 GPU tiler 真实写入，不是 DRAM 图案！**
```
内核把整个 8MB BO 填满 0xDEADBEEF；GPU 作业后 ICD 扫描 heap 底部 128KB：
  heap 0x200000（被 draw 用的）: hstat magic=0 ff=32768 zero=0 other=0   ← 整个 128KB 全被 GPU 改成 ff00ff00
  heap b110000（没被 draw 用）:  hstat magic=32768 ff=0                  ← magic 完整保留，GPU 没碰
同时抓到：d2sub fail pid=56 raw=20000 jsst=5 ch=10258   ← fragment 作业失败！
```
- **结论**：tiler 确实在写 heap（把 magic 全改成 ff00ff00），但写的是「整片 ff00ff00 填充」这种
  异常内容，而非正常 tile list；且 fragment 作业随后失败（`ch=10258`）。`ff00ff00` 不是未初始化
  DRAM，是 GPU 的（异常）输出——之前所有「映射 bug」的怀疑都被 diag713/714 排除。
- **diag698 的 vtc 重试是元凶之一**：`d2sub fail` 紧跟一次重试；diag714 证明首次提交已运行 GPU，
  重试既多余又导致 fault + 可能涂写 heap。**diag715 已移除该重试。**
- **下一步**：移除重试后看 `d2sub fail` 是否消失、heap 是否仍是整片 ff00ff00；若仍整片填充，查
  tiler 为何把所有 bin 写同一填充值（可能 hierarchy_mask / tile 尺寸 / FB 尺寸的 tiler 配置问题）。

**diag715–717 结果：fragment 失败消失（重试是元凶），但 tiler 仍把整个 heap 写 ff00ff00。**
```
diag715  移除 diag698 重试 → d2sub fail 消失（0 次），但 hstat magic=0 ff=32768（整片 ff）
diag716  恢复干净 bzero（去 magic 污染）；va packet=1 w2=00210001 w4=00000010（GPU 回写顶点数组
         指针 0x210000、stride 16），但 vabuf 0x210000 读回仍 ff00ff00
diag717  d2map：tiler_heap 8MB 的 map(kIOMapInhibitCache) 成功（mapOk=1），bzero 到该 map 读零
         （cpu0=0），但用户/GPU 读 heap 仍是 ff=32768
```
- **矛盾未解**：内核 `map()` 成功、bzero 写到它、内核读零；用户态 `IOConnectMapMemory64` 读 ff。
  `kIOMemoryKernelUserShared` 的 kernel map 与 user map 仍分离——**diag713 第二个进程的 heap 却一致
  （deadbeef 被用户读到）**。差异只在「第一个 heap（backboardd）vs 后续」。
- **最可能**：第一个 heap 的 VA（0x200000）在 `panvk_priv_bo_create` 后被 shim 的 `boMap`/重映射
  覆盖，或 `clientMemoryForType` 对第一个 client 的 handle 解析到别的 BO。
- **下一步（diag718）**：内核在 bzero 后、首个 draw 前后各读一次 map 映射，确认「draw 前是零、
  draw 后变 ff」→ 则 ff 是 GPU tiler 真实输出（回到 tiler 配置问题，而非映射）；若 draw 前已是 ff
  → 映射问题。

**diag718–723：映射分离最终确认，物理直写尝试导致设备卡死（已回退）。**
```
diag718  d2hp pre/post 均为零（内核 map 视图），但 heapcmp 用户态 ff → 映射分离坐实
diag719  d2cm（clientMemoryForType 时刻）也全零 → 内核 map 与 IOConnectMapMemory64 不同页
diag720  *options=kIOMapWriteCombineCache → 仍 ff（无效）
diag721  boMap 从未调用（d2bm 无输出）→ 排除 VA 复用
diag722  改用 ml_io_map 逐页（2048 次/8MiB BO）物理直写零 → 设备启动后离线 30+ 分钟、auto-bcb
         未触发（BO 分配路径在 lateLoop 复位线程之前卡死）
diag723  已回退 diag722（删除逐页 ml_io_map），恢复 diag721 行为；内核构建中
```
- **教训（写死）**：**绝不在 BO 分配路径里做逐页 `ml_io_map`（8MiB = 2048 次）**——它会卡死 XNU
  且跑不到 auto-bcb 复位，违反「别把复位搞没」。任何大 BO 的物理操作必须先验证映射数上限。
- **映射分离的结论未变**：内核 `getBytesNoCopy`/`map()` 与用户态 `IOConnectMapMemory64` 是不同
  物理页；但「逐页物理直写」是错误的方向（会卡死）。若继续，应查 `IOBufferMemoryDescriptor` 的
  正确共享映射构造（参考实现的 `NativeMaliXnuBuffers::descriptor()` 自定义 descriptor），而非
  逐页 ml_io_map。

**diag724：复位已修复（彻底回退 + 墙钟加固），设备恢复正常。**
- **复位失效的完整根因**：diag712 起在 `boAlloc` 每 BO 调 `buf->map()`，diag719 又在
  `clientMemoryForType` 加 `desc->map()`，diag722 每 BO 2048 次 `ml_io_map`。多客户端 × 大 BO
  (8–37MB) → 大量内核映射建立/泄漏 → pmap 锁争用；`lateLoop` 复位线程的 `systemReset()` 又要
  `ml_io_map` → 撞同一锁 → 线程饿死 → 复位停摆（diag722 卡 90 分钟、diag723 纯回退也卡，因
  diag712/719 映射仍在）。
- **diag724 修复**：(1) 彻底回退 diag712/719/720/722 所有 per-BO 内核映射，回到 diag713 的
  `getBytesNoCopy` + `*options=0`；(2) 复位延迟改用**墙钟**判断（`MtTouchSpi.cpp` lateLoop），
  即使某次 `IOSleep(10000)` 因内核卡顿超时，复位也按真实经过时间立即触发。
- **验证**：diag724 于 08:44:35 启动，**08:55 自动复位回 fastboot**（约 10 分钟，delay=600），
  复位恢复正常。`d2map`/`d2cm` 探针已全部移除。
- **教训（写死）**：① 绝不在 BO 分配/`clientMemoryForType` 路径建内核映射（`buf->map`/
  `desc->map`/`ml_io_map`）；② 复位延迟必须用墙钟，不能只靠 tick 计数；③ 检测设备在线用
  `adb -s <serial> get-state`（`adb devices` 输出行尾是 `\r`，`grep "device$"` 会漏判）。
- **渲染仍未解**：heap 仍整片 ff00ff00（回退只恢复复位，不解决渲染）。映射分离的根因仍在，需
  按参考实现构造正确的共享 descriptor（下一步方向）。

**diag725：按硬件验证参考（Dracen-W/Mali-G52）重做 BO 分配——去掉内核 shadow。**
- **参照来源**：`Dracen-W/Mali-G52` @ `b78af2e`（同栈 Metal→metal2vulkan→PanVK→自研 XNU NativeMali，G52 上
  完整 iOS UI 渲染跑通）。关键文件 `xnu/NativeMaliXnuSupport.cpp` 的
  `NativeMaliXnuBuffers::allocBounded` + `flushSpansPhysical`，`xnu/NativeMaliGpuService.cpp` 的
  `clientMemoryForType`。
- **参考的 BO 分配**：`IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
  kIODirectionInOut|kIOMemoryMapperNone, bytes, (1<<40-1)&~4095)`——**没有**
  `kIOMemoryKernelUserShared`。这样 `getBytesNoCopy()` 映射的就是 GPU 页表与客户端
  `IOConnectMapMemory64` 同一批 wired 物理页，内核 bzero 落到 GPU 真正读的地方，无 kernel shadow
  （即 diag705/711 的「视图分裂」根因）。清零后按**物理地址** `flush_dcache64(pa,n,1)` 刷到 PoC；
  客户端 `clientMemoryForType` 返回同一 descriptor + `kIOMapAnywhere|kIOMapWriteCombineCache`。
- **我们的差异（diag725 修复）**：`allocGpuMemPages` 原用
  `withOptions(kIOMemoryKernelUserShared,...)` → `getBytesNoCopy` 是 kernel shadow；diag708 的
  clean/flush 用的是**虚拟地址**（只刷 CPU 映射）。改为参考的 `inTaskWithPhysicalMask(...)`
  （失败回退旧分配，保证不 OOM）+ 新增 `flushGpuMemPhysical()` 按 PA 刷 PoC；`clientMemoryForType`
  改 `kIOMapAnywhere|kIOMapWriteCombineCache`。**不新增 per-BO map()/ml_io_map**，所以不触发
  diag722 的 pmap 风暴、不破坏复位。
- **PTE 已核对一致**：参考 `encodeLeaf` 的 leaf 标志 `kTypeBlock|kHapRead|kHapWrite|kShareOuter`
  = `0x2c1`，与我们内核 `mapRangePages` 写的 `0x2c1` **完全相同**，页表编码不是问题。
- **判据**：`v9 heapcmp` 的 `host`（内核侧应已不再存在，只有 GPU/用户视图）与 `v9 hstat`
  是否从「整片 ff00ff00」变为「0（bzero 真正落盘）/真实 tile 数据」；`v9 vabuf 210000` 是否
  从 ff00ff00 变成 VS 真实输出的顶点 packet；surface 是否出现非黑内容。若 heap 变 0 但仍黑，
  则映射已修、断点回到 tiler 消费/VS 执行层。
- **diag725 内核已构建**：`kernel.macho` sha256 `6ed9250a…`（archive=0、kernel=0）。**复位链路不变**
  （`auto-bcb-delay=600` 保留）。已刷 b 槽，09:51:23 启动。

**★★★ diag725 结果：映射/shadow 理论被彻底推翻（决定性否定）。**
```
v9 heapcmp host=ff00ff00 ff00ff00 | gpuva=200000 rc=0 ff00ff00 ff00ff00   ← 在用 heap（第一个）
v9 heapcmp host=00000000 00000000 | gpuva=b110000 rc=0 00000000 00000000  ← 未用 heap：用户态读零！
d2boz va=200000 cpu0=00000000 ...（内核视图零，全部 BO 均如此）
v9 hstat（0x200000）ff=32768；v9 hstat（b110000）zero=32768
```
- **关键推论**：**未用的 heap `b110000` 用户态读零**——若 `getBytesNoCopy()` 是私有 kernel
  shadow，内核 bzero 就写不到用户/GPU 的真实页，未用 heap 的用户视图应是 DRAM 垃圾而非零。
  它是零 ⇒ **内核 bzero 确实到达了真实物理页，kernel/user/GPU 共享同一批页，不存在 shadow 分裂**。
  结合 diag714（整 BO 填 DEADBEEF 后，未用 heap 的用户读仍是 magic）⇒ 分裂理论自相矛盾、已被证伪。
- **`ff00ff00` 是用在的 heap 上 GPU 的真实（异常）输出**，不是内存问题。diag711 所谓「分裂」是
  只在被 GPU 覆盖的那块 heap 写了 8 个字造成的假象。
- **diag725 的分配改动（参考式 inTaskWithPhysicalMask）本身正确但无关**：症状与 diag724 逐位相同
  （heapcmp/hstat/vabuf 全一样）。保留该改动（它与硬件验证参考一致、无害），但**它不是根因**。
- **真正断点在渲染输出**（回到 diag668/672 的结论）：壁纸纹理 id=7（'420f' 3416×3416）**有内容**
  （`wb copy nz=52822 rgb=52807`），而显示面 id=8（BGRA8 1600×2560）被写满却**不透明黑**
  （`wb get nz=66065 rgb=0 mid=ff000000`）。⇒ draw 执行、写了黑，不是没写。
- **管线写掩码分布（diag725 pipe-rast 统计）**：绝大多数管线 `c0 mask=15 / c1 mask=0`（正常，
  写表面）；只有 3+2 条 `c0 mask=0 / c1 mask=15`（写 memoryless 第二附件）。所以掩码方向整体正常，
  不是「全部写到 c1」。
- **下一步方向**：断点=draw 的片元输出为黑。已知源纹理有内容、掩码/光栅/顶点/格式均已排除（diag655-672）。
  最可能的剩余：**v9 的 fragment 阶段实际未消费 tiler 列表**（MALLOC_VERTEX 只跑了 binning/清屏，
  tile 列表空），或**片元着色器采样返回 0**（diag668 曾见采样 XR/BGRA 都采成 0，但 selftest 又显示
  顶点色 quad 也画不出——需最小复现）。建议在有人看屏时用已知三角形的最小复现（usertest/gpu_test）
  直接判定片元/采样哪一层坏，而不是继续在 CA 黑屏上盲调。

**diag726：厂商真机 jscfg（bit14 开）+ 写 JS_FLUSH_ID_NEXT——从未测过的组合。**
- **权威 v9 参考已取到**：`zenithblue-oss/panvk-kbase-android` 的 `patches/jm-v9/`（002 是本树 v9 draw
  的来源），且其 `Tested GPU: Mali-G57 MC2, gpu_id 0x90930010` —— **与本板完全同款**。逐段比对 002 的
  `v9_emit_malloc_vertex_job`：PRIMITIVE/ALLOCATION/TILER/DRAW/POSITION/VARYING 的打包与本树**逐字一致**，
  所以 userspace 的 MALLOC_VERTEX 字段无遗漏。差异只可能在**内核提交层**（kbase 侧，参考不在 userspace 里）。
- **jscfg 的位分析**：厂商真机 MALLOC_VERTEX 抓到 `0x5B00` = bit12(END_FLUSH_CLEAN) +
  **bit14(ENABLE_FLUSH_REDUCTION)** + type(0xB)<<8。参考驱动（v7 硬件验证）**开 bit14 时必写
  `JS_FLUSH_ID_NEXT`（值需变化，reduction 才生效）**。
- **历史矛盾**：diag697 开 bit14（0x85000）但**不写 flush id** → VS 不跑；diag699 干脆清 bit14
  （0x81000）。**「bit14 开 + 写 flush id」（厂商真机原配置）从未测过。**
- **diag726 改动**：`jscfg` 恢复厂商精确值 `0x5000|type<<8`；`submitAndWait` 在写 CONFIG 后、COMMAND=1
  前写 `JS_FLUSH_ID_NEXT`（slot base + 0x30，递增 id）。判据：`v9 va packet` 的 pointer 是否非零且
  `v9 vabuf` 出现 VS 真实顶点 packet；heap 是否出现结构化 tile 数据（非整片 ff00ff00）；surface 是否非黑。
- **flush id 的精确契约（参考 NativeMaliGpuCore::latestFlushId）**：上游读 `GPU_LATEST_FLUSH_ID`
  （reg `0x38`）快照作为 flush id，而非盲增。diag726 先用递增计数——关键是「与上次不同」（reduction
  只在 id 变化时生效），足以区分 diag697（bit14 但无 id）。若 diag726 有变化，下一步改成读 reg 0x38。
- **若 diag726 仍黑**：v9 的 flush-id 握手非根因，转最小三角形复现（有人看屏时）直接判定片元/采样层。

- **提交层已逐项核对参考（无差异）**：job-slot 提交序列——我们的 `submitAndWait` 写
  `base+0x00/0x04`（HEAD_NEXT）、`base+0x10`（AFFINITY_NEXT，值=SHADER_PRESENT_LO）、
  `base+0x18`（CONFIG_NEXT）、`base+0x20`（COMMAND=1），与参考 `writeSequence`
  （JS_HEAD_NEXT/JS_AFFINITY_NEXT=shaderPresent_/JS_CONFIG_NEXT/JS_COMMAND_NEXT=START）**顺序与
  偏移完全一致**（slot 0=0x1840、slot 1=0x18c0，stride 0x80）。唯一差异是 jscfg bits 8-11：v7 是
  flush 标志、v9 是 job-type 字段（vendor 真机 0x5B00/0x5300 已验证），属架构差异非 bug。
  （diag726 补上了此前缺的 JS_FLUSH_ID_NEXT 写：base+0x30。）

**★★★ 原厂 kbase 反汇编（`mali_kbase_mt6835.ko`，not stripped）——直接回答「原厂 GPU 提交怎么做」。**
- **来源**：Android vendor 分区提取的 `mali_kbase_mt6835.ko`（2.1MB，**未 strip**，带完整符号表），
  `aarch64-linux-gnu-objdump` 直接反汇编。这是原厂联发科 iPadOS/Android 用的 Mali kbase 驱动。
- **`kbase_job_hw_submit`（0x624b8）逐寄存器确认**（slot n，base=0x1840+n*0x80，`w27=slot<<7`）：
  - `0x1840/0x1844` = JS_HEAD_NEXT_LO/HI（写 job->jc）
  - `0x1850/0x1854` = JS_AFFINITY_NEXT_LO/HI（写 shader_present 掩码）
  - `0x1858` = JS_CONFIG_NEXT
  - `0x1860` = JS_COMMAND_NEXT = START
  - `0x1870` = **JS_FLUSH_ID_NEXT**（写 job->flush_id，`[x22+432]`）
- **JS_CONFIG 位**（0x1858，由 orr 构造）：`0x300`=START_FLUSH_CLEAN_INVALIDATE(bit8-9)、
  `0x3000`=END_FLUSH_CLEAN_INVALIDATE(bit12-13)、**`0x4000`=ENABLE_FLUSH_REDUCTION(bit14)**、
  `0x800`=JOB_CHAIN(bit11)、`0x80000`=THREAD_PRI(bit19)。**不含 START_MMU(bit10)**。
- **flush id 来源**：`kbase_backend_get_current_flush_id`（0x6484c）读 `[gpu+0x38]` =
  **GPU_LATEST_FLUSH_ID**，作为 job->flush_id。**JS_FLUSH_ID_NEXT 仅在 HW_FEATURE_FLUSH_REDUCTION
  置位时写**（`[x19+9240]` bit0）。
- **⇒ 结论**：厂商原厂就是「bit14 开 + 写 GPU_LATEST_FLUSH_ID 作为 flush id」——**与 diag727 一致**。
  diag697（bit14 无 id）、diag699（关 bit14）都不是原厂配置。diag726 的"上屏"是假阳性（设备
  OutOfMemory 未创建），diag727 用可靠分配 + 此配置才是首次真正复现原厂提交。
- **GPU 型号**：本板 G57（gpu_id 0x90930010）= kbase 的 **tNAx** 模型；特性表 `base_hw_features_tNAx`
  （0x13d00）= 特性 ID 列表 {0,1,4,5,9,11}；issues 表 `base_hw_issues_tNAx_r0p0/r0p1`。
- **后续可挖**（都在这个 not-stripped .ko 里）：`kbase_job_done`（0x62ea8）、`kbase_job_irq_handler`
  （0x544d8）、`kbase_jd_done_worker`（0x436b0）、`kbasep_kinstr_jm_atom_hw_submit`（0x4c140）——
  若 diag727 仍黑，可从 `kbase_job_done` 看原厂如何判定 job 完成/异常、以及 tiler 相关处理。

**★★★ 反汇编推翻「JS_CONFIG bits 8-11 = job type」的旧结论（高置信）。**
- **旧结论**（本文件 0.34 与 diag682-693）：厂商真机抓到 0x5300/0x5B00，推断 bits 8-11 是 job-type
  字段（CACHE_FLUSH=3、MALLOC_VERTEX=0xB）。我们因此用 `jscfg = 0x5000 | type<<8`。
- **反汇编实际**：`kbase_job_hw_submit` 的 config(0x1858) 由 **per-atom 指针 `[atom+72]+0x29f54`
  的常量** 逐步 OR 出：`0x300`(bit8-9 START_FLUSH_CLEAN_INVALIDATE)、`0x3000`(bit12-13
  END_FLUSH_CLEAN_INVALIDATE)、`0x4000`(bit14 ENABLE_FLUSH_REDUCTION)、`0x800`(bit11 JOB_CHAIN，
  链式时)、`0x80000`(bit19 THREAD_PRI)。**bits 8-11 是 flush/chain 标志，不是 job type**；
  job type 在**作业头 word4 bits 1-7**（我们已正确设置）。`atom->core_req`([x22+284] &0x7) 只用于
  affinity/coherence 判定，**不进 config**。
- **为何 type<<8 看似对**：`0xB<<8 = 0x800+0x300` 恰好 = JOB_CHAIN+START_FLUSH，所以
  **MALLOC_VERTEX(11) 碰巧得到 0x5B00（正确）**；但 **compute(4) → 0x400 = bit10 = START_MMU**
  （厂商在 tNAx 上不设，需 HW_ISSUE_10649）——正是 diag693 `ch=0` 异常的那个位；fragment(9) →
  0x900 = bit8+bit11，缺 bit9、误设 chain。**⇒ `type<<8` 是逆向误判，只在 type 11 上偶然正确。**
- **修正方向（diag728 待做）**：jscfg 改为纯标志：`0x5000 | (chained?0x800:0) | (start?0x300:0)`，
  去掉 `type<<8`。MALLOC_VERTEX 链式下 = 0x5B00（不变）；compute 不再误设 bit10。
- **config base 的常量**（`[atom+72]+0x29f54`）尚未完全解出，可能是 `as_nr | thread_pri`；
  需时再追（我们的 as=0，thread_pri 可选）。

**diag726 假阳性更正**：diag726 日志的 `dswap xfer=18`/变化 dscan **不是我们的 GPU**——
所有设备创建 `OutOfMemory(Host)`（`device ready=0`），画面来自非 GPU 路径。
**diag727 已回退到 diag713-724 的可靠 `kIOMemoryKernelUserShared` 分配**，只保留 flush-id 改动。

**★★★ diag727 结果：`OutOfMemory(Host)` 的真因是 8 MiB heap 的 mmap 失败，元凶是 `kIOMapWriteCombineCache`。**
```
diag727（回退分配 + 保留 WriteCombineCache options）: cd tiler rc=-1 ×N
  mesa error: mmap(size=8388608, prot=3, flags=0x1) failed: Cannot allocate memory   ← IOConnectMapMemory64 ENOMEM
  device refused: OutOfMemory(Host) ×9, device ready=0
diag724（*options=0 + kIOMemoryKernelUserShared）: cd tiler rc=0 ×3, 0 mmap 错误, device ready ×3 ✅
diag725（WriteCombineCache + inTaskWithPhysicalMask）: cd tiler rc=0（侥幸一次）
```
- **根因**：`clientMemoryForType` 返回 `kIOMapAnywhere | kIOMapWriteCombineCache`（diag725 引入）让
  用户态 `IOConnectMapMemory64` 映射 **8 MiB tiler heap** 时 **间歇性 ENOMEM**（`mmap ... Cannot
  allocate memory`）→ panvk `panvk_priv_bo_create` 返回 -1（`cd tiler rc=-1`）→ 整个设备 OutOfMemory。
  **不是分配代码（inTaskWithPhysicalMask vs KernelUserShared）的问题**——diag726 用 inTaskWithPhysicalMask
  也失败，diag725 用它侥幸成功；真正的变量是 **WriteCombineCache 让 8 MiB 映射不稳定**。
- **diag728 修复**：`clientMemoryForType` 回到 `*options = 0`（diag724 状态），保留 diag726 的
  flush-id/jscfg。这是「可靠设备 + flush-id」的干净测试。
- **★★ diag728 结果：`*options=0` 也没救——仍 8 MiB mmap ENOMEM。** 所以 **WriteCombineCache 不是元凶**
  （我先前的判断错了）。diag728 与 diag724 的 kernel 分配/options **代码相同**，却失败。
  跨轮统计：**diag724/725 成功（device_ready=6, mmap_fail=0），diag726/727/728 全失败
  （device_ready=0, oom=9, mmap_fail=4）**。ICD（`1f9e17c0`）与 shim 在 724-728 间**未变**；boot args 相同。
  ⇒ 变量是 **8 MiB 固定 heap 的 `IOConnectMapMemory64` 在本板随开机内存状态间歇 ENOMEM**，
  与 kernel 代码无关（diag724 侥幸成功、diag726-728 连续失败是环境漂移）。
- **教训（写死）**：本板 **8 MiB 一次性 mmap 不稳定**；不要依赖它。diag726/727/728 的"上屏"都是
  假阳性（无设备）。
- **★★ diag729：4 MiB heap 也 mmap ENOMEM（`mmap size=4194304 failed`）**。⇒ **不是 heap 大小问题**。
  连 4 MiB 都 `Cannot allocate memory`。跨轮：724/725 成功、726/727/728/729 全失败，ICD/shim/boot args 均同。
- **★★★ 关键区分（diag729 日志）：内核 BO 分配成功，`IOConnectMapMemory64` 失败。**
  `d2bo ok bytes=4194304`（内核物理内存分配成功、PTE 已设）但紧随 `mmap ... failed: Cannot allocate memory`。
  ⇒ **不是物理内存不足**（内核能分配），而是 **`IOConnectMapMemory64` 用户映射失败**。
- **diag724 重刷实验无效**：重刷 diag724 镜像 + 当前 addon → 全部 `LoaderNotFound`（shim 未加载，
  信任包不匹配），不是 OOM。⇒ 此实验不能区分内核回归 vs 环境；需配套 addon 才能测旧内核。
- **代码对比确认**：diag725(e31e53a) vs diag726(753d174) 源码唯一差异是 submitAndWait 加
  `w32(g, base+0x30, ++flushIdSeq)`（flush-id）+ jscfg `0x81000`→`0x5000`。**均在提交路径，不可能影响
  设备创建时的 BO mmap**。⇒ diag725 成功 / diag726 失败 **不是此改动**，只能是开机内存/映射状态漂移。
- **diag730：tiler heap 降到 1 MiB**（ICD `a36e3fe6`，mesa-git `645b63c`）。判据：若 1 MiB 能
  `IOConnectMapMemory64` 成功（`cd tiler rc=0`、`device ready`）⇒ 是映射/内存上限，可按上限调大；
  若 1 MiB 仍 ENOMEM ⇒ 与大小无关，是 `IOConnectMapMemory64` 本身的映射数/端口限制，需查 shim/kernel 映射路径。
- **★★★ diag730 结果：1 MiB 也 mmap ENOMEM（`mmap size=1048576 failed`）。⇒ 与大小无关。**
  结合"内核 d2bo 分配成功"，锁定为 **`IOConnectMapMemory64` 对同一 BO 的映射机制问题**。
- **★★★ 定位到回归：`flushGpuMemPhysical`（diag725 引入）破坏了 BO 的后续 mmap。**
  三方对比：
  | diag | 分配 | boAlloc 刷法 | 结果 |
  |---|---|---|---|
  | 724 | KernelUserShared | `clean_dcache64(VA)+flush_dcache64(VA)` | ✅ mmap 全成功 |
  | 725 | inTaskWithPhysicalMask | `flushGpuMemPhysical`（`getPhysicalSegment` 循环） | ✅（不同分配容忍） |
  | 728/730 | KernelUserShared | `flushGpuMemPhysical`（`getPhysicalSegment` 循环） | ❌ mmap ENOMEM |
  **唯一共同变量**：`flushGpuMemPhysical` 在 **kIOMemoryKernelUserShared 的 descriptor** 上循环调
  `getPhysicalSegment`，之后该 BO 的 `IOConnectMapMemory64` 就 ENOMEM。diag724 不调它 → 全成功；
  diag725 用 inTaskWithPhysicalMask（descriptor 类型不同）→ 容忍；diag728/730 用 KernelUserShared + 调它 → 失败。
  （注：先前"724/725 成功=侥幸"的判断错误——其实是 **flushGpuMemPhysical 的回归**。）
- **diag731 修复**：boAlloc 刷法回退到 diag724 的 VA 版 `clean_dcache64/flush_dcache64`（不循环
  `getPhysicalSegment`），删除 `flushGpuMemPhysical`；保留 KernelUserShared 分配、flush-id、`*options=0`。
  ICD 仍 1 MiB（隔离变量），设备能起来后再把 heap 调回 8 MiB。
- **★★★ diag731 结果：仍失败（cd tiler rc=-1 ×5，4 次 mmap 失败，device ready=0）。**
  ⇒ **`flushGpuMemPhysical` 也不是根因**（上面的三方对比理论被证伪）。
  **决定性代码核对**：`git diff e5b12bb(diag724) 51e5390(diag731) -- package/NativeMali.cpp` 的
  **创建路径只有注释差异**——bzero / `clean_dcache64+flush_dcache64`(VA) / `withOptions(KernelUserShared)`
  / `prepare` / `clientMemoryForType`(返回 desc+retain) **逐行相同**。而 diag724 成功、diag731 失败。
  ⇒ **设备创建代码与 diag724 完全一致却失败 ⇒ 是设备运行状态（wired 内存 / IOKit 映射池）在多轮重启后
  退化，非代码回归。** diag724/725 是较早、状态较干净时的成功。
- **diag732：探针 `d2cm type/h/len/pa0/sl/opt`**（clientMemoryForType 返回前打印 descriptor 的
  length 与 physical segment 0）——判定 map 失败时 descriptor 是否有效：len/pa0 正常但 map ENOMEM
  ⇒ IOKit/mach 映射资源问题（需清状态/全断电或改 shim 映射方式）；len/pa0 异常 ⇒ descriptor 损坏。
- **环境假说的验证手段（待做）**：完整断电（非重启）后再刷 diag724 同款，或重启后先跑一次 diag724 观察
  是否恢复——若断电/冷启后 diag731 也能起来，坐实状态退化。

**★★★★★ diag732 探针定位到真正的根因：scanout type 与 BO handle=1 冲突（决定性）。**
- **diag732 探针 `d2cm` 一次都没打印**，但 mmap 仍 ENOMEM。⇒ `clientMemoryForType` **根本没被
  当成 BO 请求**——它命中了**别的分支**。
- **调用序列**：`sel=2`(BoAlloc) → `d2bo ok`(1MB) → `md heap real` → **`sel=4`(BoFree)** →
  `cd tiler rc=-1` → `mmap 1MB ENOMEM`。第一个 BO 分配成功，随后 mmap 失败并释放。
- **根因**：BO handle = `index+1`，**第一个 BO（tiler heap）handle = 1**。shim 用
  `IOConnectMapMemory64(type = handle = 1)` 映射。而内核 `clientMemoryForType` 有
  `if (type == 0x40000000u || type == 1)` 的 **scanout 分支**——**type=1 撞上了！**
  - 于是 handle=1 的 heap mmap 被路由到 **scanout 描述符**（`native_gop_handoff_memory()`），
    而不是 heap BO。
  - **display 未就绪**时该函数返回 NULL → `kIOReturnNotReady` → mmap ENOMEM → 设备 OutOfMemory
    （diag726-732 全是这个）。
  - **display 就绪**时（diag724/725）返回显示表面描述符 → mmap "成功"但 heap **映射到了显示表面**
    而非真实内存 → **渲染必黑**！
- **⇒ 这一个 bug 同时解释了「设备 OOM」和「渲染黑屏」**——之前追的 shadow/大小/分配/flush 全是旁支。
- **为何 diag724/725"成功"**：display 先就绪，heap 映射到 scanout 表面（16MB），设备能起来、GPU 能提交，
  但 tiler heap 用的是显示表面内存 → tile list 写进显示表面 → 画面被覆盖/黑。diag725 的 `gop: scanout
  mapped` 正是这个时刻。
- **插件确认**：`NativeMaliMetalPlugin.mm` 用 `MALI_MAP_SCANOUT = 0x40000000`（`mali_uapi.h`）映射
  scanout，**从不用 type=1**。所以 `|| type == 1` 是纯错误别名。
- **diag733 修复**：`clientMemoryForType` 的 scanout 分支去掉 `|| type == 1`，只认 `0x40000000`。
  ⇒ type=1 现在明确是 BO handle 1，heap mmap 落到真实 BO。这是**第一个同时针对 OOM 和黑屏的修复**。

**★★★★★ diag733 结果：修复完全成功——设备创建恢复 + GPU 真正渲染出顶点数据（历史性突破）。**
```
device ready = 6   OutOfMemory = 0   cd tiler rc=0 ×3   mmap fail = 0     ← 之前: 0 / 9 / rc=-1 / 4
d2cm type=1 h=0 len=1048576 pa0=1ffb2d000 sl=4096 opt=0   ← type=1 正确解析为 BO handle 0 (tiler heap)!
d2cm type=3 h=2 ... type=8 h=7 ...                        ← 所有 6 个 BO 都正确映射到真实物理页
d2r slot=1 ty=11 cfg=5b00 raw=2 st1=5 ch=1 ×24           ← MALLOC_VERTEX 全部完成无 fault
d2sub ok ×4                                              ← fragment 完成
v9 hstat magic=0 ff=0 zero=32730 other=38 of 32768       ← heap 真实数据（之前 ff=32768 垃圾!）
v9 hother 4: 40800000 (4.0)  12: 3f800000 (1.0)          ← 顶点坐标
v9 vabuf 210000: 00000000 3f800000 00000000 3f800000 ... ← VS 真实输出的顶点 packet（之前 ff00ff00!）
```
- **对比 diag725**（type=1 冲突未修）：`v9 hstat ff=32768`、`v9 vabuf ff00ff00`——heap 映射到显示表面，
  全是垃圾。diag733 后 heap 是真实内存，**VS 真正执行、tiler 产出有效顶点数组**。
- **⇒ 证实 type=1 冲突是「设备 OOM」+「渲染黑屏」的同一个根因。修复后两者都解除。**
- **剩余（显示/合成层，独立问题）**：`dswap sub=28890 rej=28890 rs=4 xfer=0`（合成提交全被
  `validateSwap` 以 reason=4 拒绝）、`dscan` 仍是陈旧绿帧 `ff00ff00`。这是**送显/合成**层问题
  （583 轮已定位 `validateSwap reason=4`），与 GPU 渲染无关——GPU 侧现已真正出图。
- **下一步**：① 把 tiler heap 从 1 MiB 调回 8 MiB（type=1 已修，真实 mmap 不再受 handle 冲突影响，
  8 MiB 应能映射，给 tiler 足够空间）；② 攻显示层 `validateSwap reason=4`（让渲染结果真正上屏）。
- **显示层 `validateSwap reason=4` 的根因（583/584 已定位，diag733 复现）**：CA 提交的显示表面
  `w=1600 h=2560 fmt='&BGA' stride=1600`，但**实际行宽是 width×4=6400**（`alloc=16449536=6400×2560+64KiB`）。
  '&BGA' 对象把**像素宽当行宽**报告，原始 NativeLegacyDisplay 的 `native_legacy_surface_bounds`
  因 `stride(1600) < width×4(6400)` 拒绝 → 45k+ 帧全 reason=4 → 面板不更新。
  - **`validateSwap`/`surface_bounds` 在冻结的原始 NativeLegacyDisplay 二进制里**，不是我们的源码，
    改源码无效。**正解**：让插件（Metal 侧）报告/创建**正确行宽 6400 的显示表面**，使原始驱动的检查通过。
    这是插件 IOSurface 创建/行宽上报的修正，属插件层工作。
- **diag734**：tiler heap 1 MiB → 8 MiB（ICD `6afaef2c`，mesa-git `0300594`），验证 type=1 修复后
  8 MiB 也能映射、渲染仍正常，给 tiler 8 级 hierarchy 足够空间。
- **diag734 结果：8 MiB heap 完全正常，渲染更充分。**
  ```
  device ready=6  OutOfMemory=0  cd tiler rc=0 ×3  mmap fail=0
  d2cm type=1 h=0 len=8388608 pa0=2021bc000   ← 8 MiB heap 映射真实物理内存
  d2r ty=11 cfg=5b00 raw=2 ch=1 ×24
  v9 hstat other=38 → 56 → 74（递增，真实 tile 数据增多）
  v9 vabuf 211000: 43fa0000(500.0) 44750000(980.0) 44898000(1100.0)  ← 真实几何坐标
  ```
  ⇒ **GPU 渲染管线现已完全正常**（设备创建 6/6、8 MiB 真实 heap、VS 执行、tiler 产出递增 tile 数据）。
  **唯一剩余 = 显示层** `dswap rej rs=4`（stride=1600 vs 6400，原始驱动拒绝），与 GPU 渲染无关。
- **当前稳定状态**：内核 `diag733`/`diag734`（type=1 修复）+ ICD 8 MiB heap。**复位正常、设备稳定**。
- **显示层深入分析（diag734）**：
  - `gop: no GPU hand-off in the display driver (0xe00002d8=Unsupported)` —— 即使 diag725 带
    `sheng-fb-gpu=1` 也是 Unsupported，**GOP GPU 直送显路径在本内核不可用**，走 CPU 拷贝。
    （另：diag732-734 的 mk 脚本误引用不存在的 `args73X.txt`，`sheng-fb-gpu=1`/`mali-panvk-debug=trace`
    实际未插入——已补 `args734.txt`；但不影响本结论，因为 handoff 本就 Unsupported。）
  - `drej ... fmt=641877825('&BGA') stride=1600 alloc=16449536(=6400×2560+64KiB)` —— CA 提交的显示表面
    **把像素宽 1600 当行宽**，原始 `validateSwap` 因 `stride<width×4` 拒绝。这个表面是 **CA 自己的
    IOMobileFramebuffer 显示面**，不是我们插件创建/控制的。
  - **插件现状**：`presentDrawable`/`surfaceWriteBackDrawable` **已实现**（把 GPU 纹理写回 drawable 的
    surface 再 present），但 **`nextDrawable`/`CAMetalLayer` 未实现**（插件不创建 drawable）。
    所以 CA 的显示合成走的是**原始 IOMobileFramebuffer 路径**，其 `&BGA` 表面行宽错误 → 被拒。
  - **⇒ 显示层是 CA↔原始显示驱动的行宽问题，独立于我们的 GPU 渲染栈，且插件无法直接控制 CA 的显示面。**
    后续可选方向：① 实现 CAMetalLayer/drawable 让 CA 走我们的合成；② 在原始驱动的表面创建处修正行宽
    （需 hook IOMobileFramebuffer 的 surface 创建）；③ 用 GOP 直送显（本内核 Unsupported）。
  - **重要**：这不影响「GPU 渲染管线已验证打通」这一结论——diag733/734 已实证 GPU 设备创建、heap 映射、
    VS 执行、tiler 产出真实几何全部正常。

**★★★ diag735：修正 `validateSwap` 的 '&BGA' 行宽（送显上屏的关键修复）。**
- **`validateSwap` 在我们的源码里**（`UniXNU/drivers/GopFramebuffer/NativeLegacyDisplay.cpp:662`），
  **不是冻结二进制**！`reason=4` 由 line 684 设：`native_legacy_surface_bounds(width,height,stride,...)`
  里 `stride < width*4` 返回 0（`NativeLegacyRequest.h:35`）。
- **根因**：CA 的 '&BGA'（0x26424741）压缩拼写**把像素宽当行宽报告**——1600 宽 BGRA 表面
  `native_legacy_surface_stride` 读回 **1600**，但 allocation=16449536=**6400×2560+64KiB** 证明真实
  行宽是 **6400**。插件渲染时已修正（`NativeBridgeMetalFrontend.mm:3544`
  `if(!row||row<w*4)row=w*4; // the compressed spelling reports the pixel width in its row field`），
  但内核 `validateSwap`/copy 用原始 1600 → `stride<width*4` → 全部 reason=4 拒绝。
- **diag735 修复**（GopFramebuffer `687a2f5`）：新增 `native_legacy_effective_stride()`——当
  `reportedStride < width*4` 且 `allocation >= width*4*height` 时，真实 stride = `width*4`。在
  `validateSwap` 的接受判定和 transfer 路径的 `sourceStride` 都用它，使边界检查、copy 与 GPU 实际写入一致。
- **构建注意**：`build-xnu-4k-baseline.sh` 有 **source-hash 门**（`build-report.json` 的
  `source_sha256` 必须匹配）；改了 `NativeLegacyDisplay.cpp` 必须**先重跑 `build-display-archive.py`**
  更新 report，再 `unixnu build kernel`，否则报 "Rebuild the owned Legacy archive after changing ..."。
- **参考项目（用户提供，均已克隆到 tmp/）**：
  - `open-mapple/mapple_gpu_mali`（= viva-gpu 衍生）：**同款 Mali Valhall on XNU**，`docs/uapi.md` 明确
    "frames go through IOSurface and AppleCLCD"（与我们同架构）；`driver/metal/VMLayer.m` 是 CAMetalLayer
    调优（drawable 数/displaySync），靠系统 CAMetalDrawable。其 `IOSurfaceGetBytesPerRow` 直接信任
    真实 bpr（没碰到 '&BGA' 1600 bug）。
  - `Dracen-W/UniXNU-merlinx`（MT6768）：**OVL0 硬件双缓冲** + `gpuWrote()` GPU fence（`FME_CPL`），
    其 `native_legacy_surface_bounds` 同样有 `stride<width*4` 拒绝——但 MT6768 CA 表面行宽正确，不触发。
  - `Nik300/ios-viva`（SM7150，无 GPU 纯 CPU 渲染）：**自建 `IOCoreSurfaceRoot`+`AppleCLCD`** 显示栈，
    `SweetSurface` 信任 `IOSurfaceBytesPerRow`，绕过原始驱动。是我们若走"自建显示栈"路线的参考。
- **结论**：我们的情形（CA 的 '&BGA' 报 1600）用 diag735 的 stride 归一是最小、正确的修复。若 diag735
  能让 `dswap acc` 增长、面板出画面，则送显打通；否则考虑自建 CAMetalLayer（参考 mapple/ios-viva）。

**★★★ diag735 踩坑：`unixnu build` 把 GopFramebuffer submodule 重置回 pinned 467a298，修复丢失。**
- **现象**：diag735 仍 `dswap rej rs=4`、`drej stride=1600`。反汇编 kernel 里的 `validateSwap` 证实
  跑的是**旧代码**（`cmp stride, width<<2` 直接拒绝）。
- **根因**：`scripts/unixnu/feeds.py` 的 `update_submodules()` 执行
  `git submodule update --init --recursive`，把 `drivers/GopFramebuffer` 重置到**超级项目记录的 commit**
  `467a298`。我在 submodule 里的 `687a2f5`（stride 修复）是 detached commit，被重置掉。
- **之前会话也踩过**：reflog 显示 `ac842d8`（12-11 "take the surface stride the compositor really uses"）
  是同样的修复，同样被 reset；而且那个实现有 bug（`nativeSurfaceStride` 两个分支都 `return stride`，
  实际没改）。
- **持久化修复**：在 **UniXNU 超级项目**里 `git add drivers/GopFramebuffer && commit`，把记录的 submodule
  pointer 推进到 `687a2f5`（超级项目 `8155390`）。之后 `git submodule update` 会保留 `687a2f5`。
  （superproject 有 `fork` 远程 = 我们自己的。）
- **教训（写死）**：改 submodule（GopFramebuffer/Mali 等）后，**必须在超级项目 UniXNU 里提交 pointer
  更新**，否则每次 `unixnu build`/`fetch` 都会重置回 pinned commit，改动静默丢失。
- **diag736**：submodule pointer 已更新到 `687a2f5`，重编 archive + kernel，验证 `dswap acc` 是否增长。

**★★★★ diag736 结果：stride 修复生效——`dswap` 从 100% 拒绝变为 100% 接受！显示层核心阻塞解除。**
```
dswap sub=3 acc=3 rej=0 rs=0    ← 3 帧全接受（之前 rej=28000+ rs=4）
drej = 0                         ← 零拒绝
gop: scanout mapped ... the GPU copies the frames
gop: 1 frames, 0 failed          ← GPU 成功拷贝 1 帧到 scanout！
device ready = 6                 ← 设备全创建
```
- **显示链路现已打通**：`validateSwap` 接受 → GPU hand-off 拷贝到 scanout，不再被 stride 拒绝。
- **但帧内容仍是黑**，且极慢：
  - `pass-target id=9 1600x2560 fmt=42475241('BGRA') row=6400`（**行宽正确**！）但 `wb #3 get id=9 nz=66065 rgb=0 mid=ff000000` —— **渲染结果全不透明黑**。
  - `pass-target id=1/2 fmt=26424741('&BGA') row=1600`，wb 全零。
  - `gop frame 1: px0=00000000 nz=0/64` —— 拷进 scanout 的帧全黑。
  - **每帧极慢**：`gop per frame: copy+wait 2779553us（2.8s）、commit 2646946us、total 3.5s/帧` ⇒ 10 分钟只 1-3 帧。
- **⇒ 两个新的具体卡点**（都在 stride 之后）：
  1. **渲染内容是黑**（回到 diag668-672 的「draw 输出不透明黑」）——GPU 的 fragment 输出黑，不是 stride/swap 问题。
     `id=9` 是正确 row=6400 BGRA 表面、draws=2、rtmask=1、first_tiler=1，但结果 `ff000000`。
  2. **GPU 拷贝极慢**（2.8s/帧）——可能每次拷贝全 16MB + import/cache 维护开销，或 GPU 提交同步。
- **进度定性**：GPU 渲染管线（diag733）+ 显示 swap 接受（diag736）都已打通；**剩余是「渲染出的像素为什么是黑」+「拷贝太慢」**。
  这两个是合成内容/性能问题，不再是设备创建或送显链路的阻塞。

**★★★ diag736 深挖：黑帧的真因是 backboardd 卡死（GPU 提交 2.7s 太慢），不是渲染逻辑黑。**
- **时间线**：4 个 commit 全在 **t=132–134s**（启动早期），之后 uptime 到 632s **再无任何 GPU 提交**。
  每个 commit `rp1 dr2 kpx4000`（仅 1 pass / 2 draw / 4000 像素）；K3 是 `bl1`（blit）`ctc=2704278us`（2.7s）。
- **`shim STUCK pid=56`**（backboardd 的渲染服务器）卡在 `libsystem_kernel(等待) → CoreFoundation → backboardd`。
  ⇒ **backboardd 在第一次合成/等待后被 2.7s 的 GPU 提交卡死**，渲染循环停摆 → 只出 2–3 帧 → 黑屏。
  所以「黑」不是 CA 合成逻辑错，而是 **backboardd 来不及画完就卡住**（`gpu=0us`、`kpx4000` 说明这是启动 logo/清屏级别的极简帧）。
- **慢的分解**：`status: J surface cache n=8 bytes=137101312 us=13511 max=5979`（每次提交对 8 个表面整幅
  `dc civac`，单面 6ms、累计 13.5s）；`vkpipe n=26 total=1887ms cache miss 52`（管线创建一次性）。
  `ctc=2.7s` 主要在 GPU 提交/同步路径（`md qsub waits=0 signals=1`，fence 同步），不是 surface flush 单独。
- **⇒ 当前头号问题 = 性能**：GPU 提交/同步 2.7s/帧 → backboardd 卡死 → 黑屏。修好性能（降到 ~16ms/帧）后
  backboardd 才能完成合成、画面才会出。方向：① 降 `flushSurfaces` 开销（只 flush 写目标/脏区，不整幅 137MB）；
  ② 查 GPU 提交 2.7s 的构成（fence wait、同步、每帧状态重建）；③ 参考 mapple `VMLayer.m` 的 drawable 复用
  （3 drawable、displaySync 控制）减少每帧等待。
- **参考 mapple_gpu_mali `VMLayer.m`**：`TSMTL_DRAWABLES`（默认 3 drawable）+ `TSMTL_DISPLAY_SYNC=0` 可让
  `nextDrawable` 不阻塞等 vblank、drawable 更快回收——正是 backboardd 卡在 `nextDrawable/commit` 的对症参考。

- **原厂 tiler heap 是 GROW_ON_GPF（按需增长）**：`mali_kbase_mt6835.ko` 字符串含
  `BASE_MEM_GROW_ON_GPF`、`KBASE_JD_TILER_HEAP_CHUNK_ALLOC`、`GPU allocation attempted with
  BASE_MEM_GROW_ON_GPF but extension == 0`，符号 `mali_mmu_page_fault_grow`/`kbase_mem_grow_gpu_mapping`。
  原厂 heap **不一次性映射大块**，而是按 page-fault 分块增长。⇒ **diag729：tiler heap 8 MiB → 4 MiB**
  （ICD `f2688173`，mesa-git 提交 `ab51a3a`），让 mmap 可靠成功；kernel 不变（diag728 的可靠分配 +
  flush-id）。若 4 MiB 仍 ENOMEM，再降到 2 MiB；若 4 MiB 能建设备但 tiler 因太小不分块，则实现 growable。

**★★★★★ diag737：找到并修复「黑屏 + 2.6s/帧」的共同真因——PanVK 谎报 host 内存不可导入。**
- **黑屏与慢是同一个根因**：diag736 的 55 条 `no-copy buffer refused: Unsupported{HostMemory,
  NotRepresentable}` 说明 metal2vulkan 的 host-memory 能力查询认为设备不能导入宿主页。于是**每一块
  CA 表面、乃至 GopFramebuffer 的扫描输出缓冲本身**（`0x109c80000`，16 MiB）都被降级为 shadow 拷贝：
  - **黑屏**：GPU blit 写进 shadow，永远到不了面板真实内存 → 面板读到的仍是黑；
  - **2.6s commit**：`refreshLazyCopies` 每帧 memcpy 16 MiB（`commit 2646946us`，而 `GPU wait` 仅
    60 ms、`d2r raw=2` 说明 GPU 作业瞬时完成）。所以慢在 CPU 侧的 shadow 拷贝，不在 GPU。
- **真因（PanVK 侧）**：`panvk_GetPhysicalDeviceExternalBufferProperties`
  （`panvk_physical_device.c:1613`）只把 `OPAQUE_FD`+`DMA_BUF` 报为可导入，**漏了
  `HOST_ALLOCATION_EXT`**。可是扩展本身早已 advertise（`panvk_vX_physical_device.c` 的
  `.EXT_external_memory_host = true`）、导入链路也早已实现（`panvk_AllocateMemory` →
  `pan_kmod_bo_import_host` → `native_mali_import_host` → 内核 `kMaliAbiMethodBoImport` 钉页并映射进
  GPU VA 窗口）、`panvk_GetMemoryHostPointerPropertiesEXT` 也回 `0xff`。**只有能力查询在说谎。**
- **为何一直没修**：malimetal 的 `mesa-patches/0005-panvk-host-allocation-external-buffer.patch`（buffer）
  与 `0009-panvk-host-allocation-external-image.patch`（image）**早已存在，但从没打进构建树**——和
  GopFramebuffer submodule 被重置是同一类「改动丢失」。diag736 因此仍跑在没有 host 导入的 ICD 上。
- **修复**（mesa-git 提交 `62c3290` buffer、`e3faea4` image）：在 buffer 与 image 两个 external-properties
  查询里，把 `HOST_ALLOCATION_EXT` 报为 **IMPORTABLE（非 EXPORTABLE、非 DEDICATED_ONLY）**；image 侧
  仅接受 linear 2D 布局（`VK_IMAGE_TILING_LINEAR` 或 `DRM_FORMAT_MOD_LINEAR` + 显式 plane layout）。
  **纯用户态 ICD 改动，内核零改动、复位流程不受影响。**
- **diag737 实测（只有 buffer 修复）**：
  ```
  no-copy refused: 0                      （diag736 为 55）
  d2ih ok × 8 表面真实导入            （va=1110000/30b0000/… 真实页）
  gop per frame: import 127us, copy+wait 27615us   （diag736 copy+wait 2779553us —— 快 100 倍）
  wb #5 copy id=9 nz=52822 rgb=52807      （id=9 渲染出真实内容，不再是全黑）
  dswap sub=3 acc=3 rej=0                 （显示 swap 接受）
  ```
  ⇒ **性能与「渲染出内容」都大幅前进**：gop 拷贝从 2.7s 降到 27ms，`id=9` 有真实像素。
- **diag737 残留**：`id=10`（BGRA 显示面 `42475241`）仍 `ff000000`，backboardd 主线程卡在
  `metal2vulkan_runtime::device::create::Device::system_default_with`（每轮重建设备？），帧仍稀疏
  （K1–K5，t=130–266s，约 1 帧/130s），commit 仍 ~2s。**因为 diag737 只带 buffer 修复**：
  CA 要把内容**画进**一块 host 导入的显示纹理，还需要 image 侧的 host 导入（`e3faea4`）→ **diag738**。

**★★★ diag738（buffer+image 双修复）：host 导入完全生效，但黑屏/停摆的下一层根因浮现——不是性能，是「无 vsync 驱动渲染循环」。**
- **host 导入**：`no-copy refused: 0`（55→0），8 个表面真实导入，`gop copy+wait 44ms`（2.7s→44ms）。
- **image 导入（关键新证据）**：只剩 **1 个 600×600 表面**因 **行距对齐**被 shadow——runtime 要 `rows 2400 bytes`，
  但 PanVK 的 linear image 把行对齐到 `2432 bytes`（64B 对齐），`DRM_FORMAT_MOD_LINEAR` 显式 2400 行被
  `ERROR_INITIALIZATION_FAILED` 拒。**其余表面（含 1600×2560 row=6400=64 对齐的显示面）现在应可原地渲染。**
  这是 diag739 可继续改 PanVK 让显式 plane 行距不被强制的点，但**不是主因**（只有一个 600×600 小资产）。
- **主因（推翻「性能」结论）**：GPU 提交已降到 44ms，但 backboardd **仍在 3–4 个极简帧后停摆**
  （K1–K4，`rp1 dr2 kpx4000` = 1 pass/2 draw/4000 px，是启动清屏而非真实合成），commit 仍 ~1.7s 但
  `raw=2`（作业瞬时完成）。**主导栈（101/120 采样）：backboardd 主线程停在
  `libsystem_kernel(mach_msg wait) → CoreFoundation+50a6c/500dc/4f7d0 → backboardd` = `CFRunLoopRun` 空闲等待**，
  不是死锁，是**渲染循环没有被 tick 驱动**。
- **对症根因**：显示驱动 `NativeLegacyDisplay.cpp:95` 明确写道——原厂由平台子类在面板 vblank 调
  `native_legacy_vsync_notify`（type 5 的合成器 vsync 消息），**「the subclass is not part of this port:
  without it the render server never saw a vsync」**。而 `sheng-vsync=<Hz>`（`startVsync` 的门控）
  **默认关**、diag737/738 都**没传**，日志里 `vsync` 计数=0。⇒ **diag739 = diag738 + `sheng-vsync=60`**（纯 boot-arg，
  零代码、不碰复位），验证 backboardd 是否开始按 vsync 持续合成。
- **注意**（int-210 记录）：即使无 vsync 客户端，渲染服务器本应有 1/60s 心跳；但当前它在 3 帧后 `CFRunLoopRun` 空闲，
  说明心跳/display-link 确实没驱动合成——`sheng-vsync=60` 正是补这条消息路径的最小实验。

**★★ diag739（+ `sheng-vsync=60`）：vsync 假设被否证；真正的新瓶颈浮出——28 个管线全 miss 编译 2.6s + 合成只出 4 个极小帧。**
- **vsync 无效**：加 `sheng-vsync=60` 后结果与 diag738 完全一致——仍 K1–K4（t=131–266s），backboardd 主线程仍
  100/120 采样停在 `CFRunLoopRun`（mach_msg 空闲），`vsync` 事件计数仍 0，gop 仍只拷 1 帧。⇒ **vsync/display-link 不是本层卡点**
  （或 `native_legacy_vsync_observed` 不走 sheng ring 看不到，但行为无变化即可判定无效）。
- **CA 其实在跑完整壁纸模糊图**：日志里 CA 创建了整条壁纸模糊链——`downsample_blur_vert_lph` + `downsample_4/8_frag_lph` +
  `narrow_blur_11/15/19/23/27_frag_lph` + `variable_blur_downsample` + `luma_boost` + `apply_apl_dimming` + `attachment_clear`，
  共 **28 个 pipeline**。所以合成器**不是没内容**，而是在跑真实壁纸管线。
- **真正的瓶颈（性能，非黑屏逻辑）**：
  - **28 个 pipeline 全部 cache miss 编译**，总 **2.6s**（avg 93ms，max 290ms/个）。根因：CA 的预编译
    `QuartzCore/default.metallib` 二元归档被拒（`BinaryArchive(InvalidFile { path: ".../default.metallib" })`），
    于是每个 pipeline 都现场 AIR→SPIR-V 翻译，**shader cache 命中 0 / miss 52**。这正是 handover「推荐下一步 #1」
    （CA 管线库/变体，HackiOS 的 `ca-metallib.py` 路径）。
  - **每帧只执行 `rp1 dr2 kpx4000`**（1 pass/2 draw/4000 px），远小于全屏 4M px；`M4000` 是模糊降采样小目标。
    即 CA 建了整条图，但**实际提交的合成帧极小**，帧间还夹着 1.7s 的 `J scheduled wait`（`nmb_command_buffer_on_scheduled`
    迟到），帧率被压到 ~1 帧/130s。
- **★★★ 更正（diag739 复核代码）：`kpx` 是「千像素」（`pixels>>10`，NativeBridgeMetalFrontend.mm:3998），不是像素！
  `kpx4000` = 4000×1024 ≈ **410 万像素 ≈ 整屏 1600×2560**。所以 `rp1 dr2 kpx4000` 是「1 pass / 2 draw / **全屏**」，
  是**真正的全屏 2-draw 合成**，不是极小帧。之前把它当「启动清屏小帧」是误读，作废。**
- **★★★ 黑屏的真正定位（diag739 采样证据）**：
  - 三个显示面 `id=1/2`（'&BGA' 压缩拼写，plugin 已把 row 归一为 6400）和 `id=9`（纯 BGRA row=6400）都
    `pass-end ... draws=2 clear=00000000`——**全屏清黑 + 2 draw，输出不透明黑**。
  - 合成 pass 采样 `samp tex 3416x3416 fmt=500 nz=403 rgb=403 lbl=J120.HEIC`（壁纸 HEIC **有内容**）+
    `scissor 0,0 1600x2560` + 片段函数 `fixed_frag_lph_cph`（CA 的固定函数合成 uber-shader）。
  - 另一路 `samp tex 600x600 fmt=80 nz=0 lbl=image-client-storage`（**空**，因 2400 行距 vs PanVK 64B 对齐被
    shadow，见 diag738）喂 `id=1/2` 的 `pass-end draws=2 clear=0`——这是空中间层，不是主因。
  - **⇒ 主因收敛到：metal2vulkan 对 CA 的 `fixed_frag_lph_cph` uber-shader 的翻译/函数常量特化产出黑输出**。
    该 shader 的 `fc_*` 是 Metal 函数常量（`fc_image_function0=1 fc_image_function1=9 fc_has_image_0A=1
    fc_color_inputs0/1=0 fc_has_premultiply=0` 等），由运行时特化。壁纸源（J120.HEIC）有内容、被采样，但合成结果黑
    ⇒ 特化/opcode 选择把颜色通道关掉了。**这是 handover 第 5 节 #1（CA 管线库/uber 变体，HackiOS `ca-metallib.py`）
    要解决的核心，不是 PanVK 显示层问题。**
- **⇒ 修正后的头号方向**（按性价比）：① **修 metal2vulkan 对 CA `fixed_*_lph_*` uber-shader 的函数常量特化**
  （`fc_image_function*` / `fc_color_inputs*` / `fc_has_premultiply`），让合成输出壁纸颜色而非黑；这是出画面的直接钥匙。
  ② **打通 shader/pipeline 缓存**（28 pipeline 全 miss 2.6s；CA 的 default.metallib 二元归档被拒，研究改用已提取的 QC uber 变体）。
  ③ 查 `J scheduled wait 1.7s`（scheduled 回调迟到）。④ 600×600 空源的行距 shadow（2400 vs 64B）——次要，可让 PanVK
  对显式 plane 行距放宽，但只是小资产。
- **复位正常**：diag739 于 18:49:06 启动、18:59:59 自动回 fastboot（~11 min，auto-bcb-delay=600），未破坏。

**★★★ diag740：按 mapple `VMLayer.m` 禁用 CA 的 generic uber 管线（`CA_DISABLE_GENERIC_SHADERS` + `CA_DISABLE_DETACHED`）。**
- **依据**：mapple `driver/metal/VMLayer.m`（TeraScale 同问题）发现 CA 的**generic `fixed_frag_*` uber**（运行时 switch 所有采样/
  颜色 opcode，巨大、编译极慢）是问题源；其 `CA_DISABLE_GENERIC_SHADERS` debug option（经 `CAGetDebugOptionEnvVariableName`/
  `CASetDebugOption` 找到索引置位）强制 CA 只用**小的 specialized pipeline**。另有 `CA_DISABLE_DETACHED`：静态内容作为独立 plane
  交给显示（我们的 GOP 扫描输出不做 plane 合成，会变黑）。这与 diag739 定位的 `fixed_frag_lph_cph`（全开 fc_*）黑输出完全吻合。
- **实现**（malimetal 提交 `703f281`，`NativeMaliMetalPlugin.mm`）：`disableCAGenericShaders()` 遍历 debug option 索引（0..0x200）
  置 `CA_DISABLE_GENERIC_SHADERS`/`CA_DISABLE_DETACHED`；`bundleLoaded` 里先 setenv 两个环境变量（CA init 时读），
  再用 `earlyCADebugThread` 轮询 `CASetDebugOption` 出现后调用（QuartzCore 可能晚于构造器映射）。纯用户态插件改动，内核/复位不动。
- **预期观察点**：日志 `metal: CA generic shaders disabled=1 detached disabled=1`；`fixed_frag_lph_cph` 消失或减少；
  id=9 合成输出非黑（`wb # get ... rgb>0`）；`dscan bright>0`；gop 帧 >1。
- **已备材料**：`ipsw/qc-air-slice.mtlb`（1.2MB，从 `QuartzCore-default.metallib` 提取的 QC uber-shader AIR slice）——
  若禁 generic 后 CA 仍需要 specialized 变体，可走 handover 第 5 节 #1 的预特化路径。

**★★ diag740 结果：generic-shader 禁用生效，但【更糟】——反证此路不通，已回退。**
- `metal: CA generic shaders disabled=1 detached disabled=1` 在所有进程出现（backboardd/SpringBoard/WidgetRenderer/CollectionsPoster/PhotosPosterProvider），
  证明 debug-option API 有效。
- **但 `fixed_frag_lph_cph` 的特化被改坏**：diag739 是 `fc_image_function0=1 fc_image_function1=9 fc_image_count=2`
  （正确的采样选择），diag740 变成 `fc_image_function0=0 fc_image_function1=0 fc_image_count=0`——**采样函数被关掉**，
  于是 id=10 合成输出更彻底的黑。⇒ **禁 generic 让 CA 走了一条退化/占位的合成路径，反证此路不通**（至少不能这样用）。
- 且 `surf-tex-made id=9 buf=0 handle=0`（id=9 的 IOSurface 纹理 buffer 属性为空，但 `samp tex nz=403` 证明纹理本身有内容，
  buffer 字段只是没回填，非根因）。
- **⇒ 真正的 bug 仍是：在正确特化（diag739 的 image_function=1/9）下，metal2vulkan 对 `fixed_frag_lph_cph`
  采样+颜色 opcode 的 SPIR-V 翻译产出黑**。禁 generic 只是换了个坏法。已 `git revert 703f281`（malimetal `af6e0bb`），
  恢复 diag739 行为。
- **下一步聚焦**：深入 metal2vulkan 对 CA `fixed_frag_lph_cph` 的翻译——`fc_image_function0=1`（采样）`fc_image_function1=9`
  （某种颜色/滤镜函数）对应 SPIR-V 里哪段；对比 `qc-air-slice.mtlb` 的原始 AIR 语义。这是出画面的最后一道关卡。
- **复位正常**：diag740 于 19:16:30 启动、19:27:22 自动回 fastboot（~11 min），未破坏。

**★★ diag740 补充定位：全屏合成 draw 确实在 GPU 上跑了（不是没提交），但输出黑——坐实是「片元着色器翻译算错」。**
- m2v 层：4 个全屏 pass（id=1/2/3/10，各 `draws=2`，scissor 1600×2560）。v9 层：`v9 draw go`/`v9 scissor` 日志**上限 8 条**
  （`v9GoTotal<8`、`v9ScLogged<8`），前 8 条都是小模糊目标（16×16/512×16/256×8/128×4/64×2），但**不能据此判定全屏 draw 没跑**。
- 关键反证：`v9 comp stage=5 bin=23296/17536/9216`（stage 5 = fragment 作业，bin 数达 2 万+）——**这正是全屏合成在 GPU 上分箱执行**，
  不是被丢弃。⇒ 全屏合成 draw 执行了、分了很多 bin，但写出的 id=10 仍是 `ff000000`。
- **⇒ 最终定性：不是「draw 没提交」，而是「片元着色器 `fixed_frag_lph_cph` 在正确特化下把采到的壁纸算成了黑」。**
  这是 metal2vulkan 的 SPIR-V 翻译缺陷（某个 image function / 颜色 opcode / 精度路径）。要真正定位需反汇编该 pipeline 的 SPIR-V
  与 `qc-air-slice.mtlb` 原始 AIR 对比（可在 metal2vulkan 侧对 `fixed_frag_lph_cph` 加 SPIR-V dump，或按其 FAST-PATHS 台账查
  该 opcode 的降级路径）。**这不是 PanVK 显示层、也不是调度/性能问题，是翻译正确性。**
- **复位/安全**：diag740 19:16:30 启动、19:27:22 自动回 fastboot；插件已 revert（malimetal `af6e0bb`）并重编；Android a 槽完好。

**★★ diag740 后追加：黑屏头号新嫌疑锁定「10-bit 壁纸纹理的 GPU 采样路径（BGR10_XR = R32_UINT + 位解包）」。**
- 被采样的壁纸 `J120.HEIC` 是 **`fmt=500` = Metal `BGR10_XR`（10-bit 扩展范围）**。
- metal2vulkan 对 `BGR10_XR` 的处理（`crates/metal2vulkan/src/metal/format/mod.rs:232-306`）：**不映射成原生 10-bit 格式，而是当作
  `R32_UINT` 原始字**，在着色器里按 `(code-384)/510` 解包 10-10-10 位。即 GPU 采样的是 `R32_UINT` 纹理 + 片元里位运算解包。
- **CPU 回读 `nz=403`（R32_UINT 原始字有内容），但若 GPU 上这个 R32_UINT 纹理视图/位解包在某处出错，采样就返回 0 → 合成黑**。
  这与「全屏合成在 GPU 上跑了（bin 2 万+）却输出黑」完全吻合：不是没画，是采样到的 10-bit 纹理在 GPU 侧算成 0。
- **下一步（最直接）**：验证 GPU 采样 `BGR10_XR`(R32_UINT) 是否正确——① 可让 CA 走 8-bit 壁纸（若某路径能把壁纸降到 BGRA8）做 A/B；
  ② 或在 metal2vulkan 对该采样加 SPIR-V/纹理描述符 dump；③ 对比 host 端 `metal2vulkan` CLI 编译 `fixed_frag_lph_cph`
  （需按 AIR 函数常量**索引** 0..N 传 `--constant N:TYPE:VAL`，插件日志给的是 `fc_*` 名不是索引，需从 AIR 元数据取 name→index 映射）。
- **host 端已备**：`metal2vulkan` CLI 能读 `qc-air-slice.mtlb`（含全部 56 函数含 `fixed_frag_lph_cph`），`vk12-floor` profile 可编译；
  卡在函数常量索引映射。`ipsw/qc-air-slice.mtlb` 是完整 QC uber-shader AIR，可用于 host 复现。

**★★★ diag741/742：壁纸是「两平面 YCbCr 420f」surface，经 metal2vulkan 的 YCbCr 转换模块；黑屏锁定在转换/采样链。**
- **决定性解码**：`samp tex 3416x3416 fmt=500` 的 `fmt=500` 是 metal2vulkan 的 **YCbCr 420 两平面**枚举（非 BGR10_XR 早前误判）；
  `wb copy id=9 fmt=34323066` = fourCC `'420f'`（kCVPixelFormatType_420YpCbCr8BiPlanarFullRange）= **YUV 420 双平面**。
  `samp tex` 的 `nz=403/8429`(5%) 是探针按 R32 字误读 YUV 内存的**假象**；真实内容在 `wb copy nz=52822/8429`(80%)，surface 有内容。
- **转换链**：`crates/metal2vulkan/src/bind/ycbcr_convert.rs` 的 `YCbCrConvertModule`——一个**独立 compute**，读两平面字节
  （`BYTES_BINDING`，把 surface 字节当 storage buffer）→ 写 RGB storage image（Rgba16f/R32ui）→ 合成 pass 采样该 RGB。
  所以黑屏不是合成 shader 采样错，而是**转换模块把 YUV 读成 0/黑**（或未运行）。
- **关键嫌疑（cache 方向）**：内核 `storeAll()` 对**每个** used BO 调 `performOperation(kIOMemoryIncoherentIOStore)`，
  但 host 导入的 BO 若以 `kIODirectionIn` prepare（`sBoImport` 先试 InOut，失败退 In/Out），`IncoherentIOStore` 可能对
  只读范围是 no-op ⇒ **CPU 解出的 YUV 数据没 clean 到 GPU，转换 compute 读到 0 → 黑**。
- **diag741 A/B 失败**：`NATIVE_METAL_NO_HOST_IMPORT` marker 经 ngpu-init(PID1) 建在 `/private/var/ngpu/debug/`，
  但 PID1 时 `/private/var/ngpu` 可能是**只读 addon union 挂载**，mkdir/creat 失败 ⇒ `d2ih ok=4`（host 导入仍开）。
  **diag742** 改为同时试 `/private/var/ngpu/debug/`、`/var/tmp/`、`/tmp/` 三处并打印到 console，验证哪条可写。
- **判定矩阵（diag742）**：若 `d2ih=0`（导入关）且 `dscan bright>0`（壁纸出）⇒ host 导入破坏 YUV（修方向/cache）；
  若 `d2ih=0` 仍黑 ⇒ 转换模块本身在 Mali v9 上错（修 metal2vulkan ycbcr_convert）；若 `d2ih>0` ⇒ marker 仍未生效（换机制）。

**★★★★ diag742 结果：A/B 仍无效（marker 三处都写不进，`d2ih=4`），但日志暴露了真正的直接错误——4 个图像创建失败。**
- **决定性证据**：`[panvk_image.c:497] VK_ERROR_INITIALIZATION_FAILED` **×4**，紧接 msg 33 解释：**600×600 BGRA、行宽 2400 字节**
  的 no-copy 表面，「driver refuses a DRM_FORMAT_MOD_LINEAR image for host allocations with rows 2400 bytes」。即 PanVK 的
  `pan_mod_linear_init_slice_layout` 要求显式行宽 **64 字节对齐**（2400 不是，2432 才是），4 个 600×600 表面因此创建失败。
- **这 4 个 600×600 正是壁纸的中间层**（`image-client-storage`），它们黑 ⇒ 最终合成黑。所以黑屏的**直接根因是行宽 64 对齐过严**，
  不是 YCbCr 转换、也不是 host 导入 cache（那些是次要/未证实）。
- **修复**（mesa-git `0b47c65`，`src/panfrost/lib/pan_mod.c`）：显式（caller）行宽只要求**块大小对齐**（BGRA=4，2400 满足），
  不再要求 64 字节。GPU 采样线性纹理本就支持任意块对齐行距；64 字节是 DRM-modifier/WSI 约束，不是硬件约束。
  ICD 重编 `ee237d64`。纯用户态，内核/复位不动。
- **diag743** 验证：`panvk_image.c:497` 是否消失、`dscan bright` 是否 >4121（壁纸出）、600×600 shadow 是否减少。
- **marker 机制**：ngpu-init(PID1) 三处路径都写不进（/private/var/ngpu 只读挂载，/var/tmp /tmp 可能 tmpfs 未挂载或 sandbox 隔）。
  但**不再需要 A/B**——直接错误已定位，行宽修复是正解。

**★★ diag743 结果：行宽修复生效（`panvk_image.c:497` 从 ×4 → 0），但 id=10 仍黑——600×600 不是黑屏根因。**
- `panvk_image.c:497` 失败 **0**（修复确认，mesa-git `0b47c65` 有效）；600×600 图像创建成功。
- 但 `dscan bright` 仍 4121（绿色测试图案），`wb #5 id=10 ff000000` 仍黑。**关键**：`wb #1/2/3 id=1/2/3 nz=0` 全零——
  这 3 个空中间层**本来就没有内容**（采样 600×600 空 `image-client-storage` 的合理结果），不是"失败变黑"。所以修好 600×600 图像
  并没有让任何东西出内容，**它们不是黑屏根因**。
- 唯一有内容的源是 `wb #4 id=9 J120.HEIC nz=52822`（YCbCr 壁纸，有内容）。id=10 合成采样它却黑 ⇒ **黑在 YCbCr 420 转换**：
  metal2vulkan 的 `YCbCrConvertModule`（owned compute kernel，读两平面 storage buffer → 写 Rgba16f/R32ui storage image）在 Mali-G57 v9
  上产出黑。`panvk_device_memory.c:238 failed to map VkMemory for dump or trace` 是 **trace 模式 debug 专用**（导入 BO 不能 mmap 供 dump），
  **非功能性**，红鲱鱼。
- **⇒ 最终定位**：黑屏 = **metal2vulkan YCbCr 420→RGB 的 owned compute kernel 在 Mali v9 上算成黑**（或该 kernel 未正确执行）。
  这是纯 metal2vulkan 用户态问题，与 PanVK 显示层、内核、调度都无关。下一步需 dump 该 convert kernel 的 SPIR-V / 结果
  （`owned_kernel.rs` 的 ycbcr 路径），或对比 Apple 的 YCbCr 语义。
- **已确证的正向改进**（均保留）：host 导入（no-copy 55→0、gop 拷贝 2.7s→27ms）、行宽块对齐（4 图像失败→0）、GPU 提交（raw=2 瞬时）。
- **复位/安全**：diag743 于 20:31:54 启动、20:42:50 自动回 fastboot；内核零改动，Android a 槽完好。

**★★★★ diag744 决定性 A/B（内核 boot-arg `mali-no-host-import=1`）：host 导入【不是】黑屏根因——copy 模式壁纸同样黑。**
- **A/B 可靠生效**：`d2ih skip=4, d2ih ok=0`（sBoImport 被 boot-arg 强制失败，4 个表面走 copy），`no-copy refused=55`（回到 diag736 的 copy 模式）。
- **结果**：`dscan bright` 仍 **4121**（非壁纸），`wb id=10 ff000000` 仍黑，`wb id=9 ff000000`（J120 采样面也黑）。
  ⇒ **copy 路径与 host 导入路径【同样黑】**，**彻底排除 host 导入/coherency 假设**。黑屏与表面导入方式无关。
- **直接坐实**：黑屏 = **metal2vulkan 的 YCbCr 420→RGB 转换链本身**在 Mali-G57 v9 上产出黑（转换 compute 或转换后的采样）。
  与 PanVK 显示层、内核、调度、host 导入、行宽全部无关。
- **compute 证据**：`v9 dispatch count=13x10/4x20/2x10`（LOCAL_SIZE=8，是模糊降采样 kernel；J120 的 3416/8≈427×427 转换 dispatch 在
  total≥8 才打印，日志上限 8 看不到）。所以无法从日志断定转换 dispatch 是否跑对，但两模式皆黑 ⇒ 转换产出黑。
- **下一步（纯 metal2vulkan 深挖）**：① 在 `ycbcr_convert.rs`/`owned_kernel.rs` 的 YCbCrConvert 路径加转换结果回读（读 storage image
  几个 texel，看是否 0）；② dump 该 compute 的 SPIR-V（host 端 `metal2vulkan` CLI 可编译 `qc-air-slice.mtlb`，但转换 kernel 是 metal2vulkan
  自生成，不在 QC metallib 里，需从 `bind::ycbcr_convert_module` 生成处导出）；③ 对比 Apple 语义（`ycbcr.rs` 有详尽 M4/M3 实测）。
- **复位/安全**：diag744 于 22:24:33 启动、22:35:26 自动回 fastboot；boot-arg 只读诊断，不碰复位；Android a 槽完好。

**★★★ diag745：YCbCr 转换确实以全尺寸 427×427 dispatch 执行了（不是没跑/尺寸错），但仍黑——收敛到转换执行/同步层。**
- 把 PanVK `v9 dispatch` 日志上限从「前 8 条」改为「前 8 条 + 任一大 dispatch（groupCount≥64）」，日志出现
  **`v9 dispatch total=22 count=427x427x1`**（= 3416/8，正是 3416×3416 壁纸的 YCbCr 转换全尺寸 dispatch）。
  同批还有 `16000x1x1 / 18522x1x1 / 4096x1x1 / 2139x1x1`（APL/亮度分析等 compute）。
- **转换命令序列正确**（`ycbcr.rs:564-592`）：`cmd_update_buffer`(shape) → `cmd_copy_buffer`(两平面→staging) →
  `word_fill`(zeros) → **`Barrier::everything().record`** → bind pipeline → bind sets → `cmd_dispatch(427,427,1)`。
  即 **copy→compute 之间确有全屏障**，转换按全尺寸执行、输入已拷贝。
- **但壁纸仍黑**（`wb id=9/id=10 ff000000`，dscan bright 4121）。⇒ 黑屏在**转换执行本身**：① PanVK v9 的
  storage-image 写入或 transfer→compute / compute→fragment 的屏障在硬件上未真正生效（compute 读到 0 staging 或合成采样到 0）；
  ② 或转换 math 用真实字节算出 0（但 math 已逐行核对正确，且 Apple 实测通过，可能性低）。
- **⇒ 下一步（二选一）**：**(A)** 在 metal2vulkan 的 YCbCrConvert 路径加 GPU 回读（`vkCmdCopyImageToBuffer` 转换后的
  storage image 几个 texel），确认是 0 还是有色——区分「转换产出黑」vs「合成采样黑」；**(B)** 若确为 PanVK v9 屏障问题，
  在 PanVK compute 路径加更重的 `vkCmdPipelineBarrier`（STORAGE_WRITE→SHADER_READ）验证。这需要重建 Rust bridge（A）或再改 ICD（B）。
- **复位/安全**：diag745 于 22:55:45 启动、23:06:41 自动回 fastboot；只改 ICD 日志，不碰复位；Android a 槽完好。

**★★★★ diag745 收尾（host CPU 解释器测试）：YCbCr 转换【逻辑 100% 正确】——17 个测试全过（对比 Apple 实测），黑屏是 Mali v9 GPU 执行/缓存一致性 bug。**
- 在 host 上跑 `cargo test -p metal2vulkan --lib ycbcr_convert`（临时补 `PaddedReadsPolicy::AliasWrites` 让快照测试编译，跑完已还原）：
  **17 passed**，含 `random_surfaces_convert_as_the_model_does`、`subsampled_random_surfaces_convert_as_the_model_does`、
  `every_luma_code_converts_as_the_model_does`、`the_kernel_reads_a_surface_as_metal_does` 等——全部对比 Apple Metal 实测值。
  ⇒ **转换 kernel 的数学/字节读取/色域矩阵在 CPU 解释器上完全正确。**
- **⇒ 铁证结论**：转换逻辑对 + 全尺寸 427×427 dispatch 执行 + 全屏障记录（`Barrier::everything()`）**但 GPU 产出黑**
  ⇒ **黑屏是 PanVK v9 的 GPU 执行/缓存一致性问题**：convert 的 compute storage-image 写入，或 transfer→compute /
  compute→fragment 的 L2/纹理缓存 flush 在 Mali v9 上未真正生效（`CmdPipelineBarrier2` 注释称「靠 batch 边界 flush 缓存」，
  若 convert 与 composite 落在同一 batch 或 submit 未 flush 纹理缓存，则 fragment 采样到旧/零值）。
- **⇒ 下一步聚焦 PanVK v9 缓存**：在 `panvk_vX_cmd_buffer.c` 的 batch close/submit 或 compute job 后，加显式 L2 clean+invalidate
  （参考 kbase 的 CACHE_FLUSH job / flush_id），确保 convert 的 storage image 写入对 fragment 纹理采样可见。这是纯 ICD 改动。
  或（备选）在插件对静态壁纸做一次 CPU YCbCr→BGRA 解码缓存，绕过转换——但那是绕行，不是修根因。

**★★ diag746（关 flush reduction）：壁纸仍黑——flush reduction 不是原因。**
- 内核 boot-arg `mali-no-flush-reduction=1`（jscfg 0x5000→0x1000，清 ENABLE_FLUSH_REDUCTION bit14）后，`dscan bright` 仍 **4121**，
  `wb id=10 ff000000` 仍黑，`wb id=9 J120 nz=52822`（源有内容）。`427x427` dispatch 仍执行。
- ⇒ 排除 flush reduction。至此 YCbCr 转换的 **逻辑（CPU 17 测试过）、dispatch（427×427）、屏障记录（Barrier::everything）、
  flush reduction（关掉仍黑）全部排除**，仍黑。剩下最可能：**转换读的 staging 字节是 0**（`cmd_copy_buffer` surface→staging
  在 Mali v9 上没真正把数据拷进 private staging，或 compute 读到错的 staging 地址），或 **compute storage-image 写入对 fragment
  纹理采样不可见（纹理缓存未 invalidate，且 flush reduction 关也不够，需显式 texture-cache invalidate）**。
- **⇒ 决定性下一步（需 Rust bridge 重建）**：在 metal2vulkan `YCbCrConvert` 路径加 GPU 回读——转换后 `vkCmdCopyImageToBuffer`
  该 storage image 几个 texel 到 host buffer 打印。若为 0 ⇒ staging/转换输入问题；若有色 ⇒ 合成采样/可见性问题。这是唯一能区分
  二者的方法，需重建 `libnative_metal_bridge.a`（`build-bridge-mali.sh`）。**或**直接在设备上对静态壁纸做 CPU YCbCr→BGRA 解码绕过。

**★★★★ 关键参考发现（上网找同硬件开源项目）：`Noysz/panvk-g99-jm`（FourFectVK）——Mali-G57 MC2 / MTK / Valhall v9 / Job Manager 的成熟 panvk 移植。**
- 与我们**同 GPU（Mali-G57 MC2）、同架构（Valhall v9）、同调度模式（JM）**。README 明确「cache and memory fixes are included」。
  它的 patches 覆盖我们踩过的每一步：`0011-v9-jm-compute-dispatch`、`0012-v9-jm-queue-submit`、`0035-v9-job-dependency`、
  `0041-v9-kbase-fence-signal` 等（`patches/` 下 40+ 个补丁）。
- **对黑屏的直接启发**：它把 job 分 `vtc_jc`（vertex/tiler/**compute**，core_req 0x16）和 `frag_jc`（fragment，0x01）**分两次
  submit_and_wait**，compute 完成后才跑 fragment；不额外手动 flush，靠 **job 的 END_FLUSH_CLEAN_INVALIDATE**（G52 参考
  `NativeMaliJobSlot::configValue` 设 `(3<<12)`=bit12+bit13）。而我们的内核 `0x5000` 只有 **END_FLUSH_CLEAN（bit12，只 clean 不
  invalidate）**——compute 写的 storage image 写回了但纹理缓存没 invalidate，fragment 采样到旧/零 ⇒ 黑。
- **⇒ diag747 修复**（内核 boot-arg `mali-flush-invalidate=1`）：END 升级为 **CLEAN_INVALIDATE（加 bit13，0x2000）**，
  与 type<<8（bits 8-11）不冲突。这是对齐硬件验证参考的直接修复，纯内核 jscfg 位。
- **更深可参考**：该仓的 `0005/0012` submit、`0035` job dependency、`0041` fence signal 与我们自研内核逐项对应，可作为后续
  自研内核 vs kbase 的差异对照表（它跑在 stock kbase 上；我们自研 driver 需自己设 JS_CONFIG 缓存位，正是本处）。

**★★ diag747 结果：END_FLUSH_CLEAN_INVALIDATE 也无效——壁纸仍黑。结合参考仓文档，锁定「v9 storage-image 写 + compute→fragment 可见性」是未验证的坑。**
- diag747（END 加 bit13 invalidate）后 `dscan bright` 仍 4121，`wb id=10 ff000000`，`wb id=9 nz=52822`（源有内容）。转换仍全尺寸执行。
  ⇒ **END invalidate 也不是原因**。
- **参考仓 `docs/v9-compute-dispatch-validated.md` / `compute-progress.md` 的决定性情报**：
  - v9 compute **写 storage buffer** 已验证正确（SPIR-V→ISA→执行→读回，3 次一致）。**所以 v9 compute 本身能正确写回内存。**
  - **明确 UNTESTED**：「workgroup shared memory, **barriers, atomics**, multiple descriptor sets」「workloads larger than a single
    storage buffer」「compute queue concurrency」。**storage image 写入 + barrier + 多 descriptor 正是我们 YCbCr convert 的用法，全是他们没验证的区域。**
  - 我们的 mesa-git v9 compute dispatch 已用正确 `COMPUTE_JOB/PAYLOAD`（与参考 `0011` 一致，行 191-240），所以**打包格式没问题**。
- **⇒ 最终精确结论**：黑屏 = **v9 JM 上「compute 写 storage image（Rgba16f）→ barrier → fragment 采样该 image」这条跨阶段/带格式写入路径
  在硬件上不可见**（参考仓也没测过这条）。compute 写 storage buffer 行，写 storage image 不行/不 flush。
- **下一步（有据可依）**：① 对照参考仓是否用 `VK_IMAGE_TILING_LINEAR`/特殊 storage image 配置；② 让 metal2vulkan 的 YCbCr convert
  **改写 storage buffer 而非 storage image**（storage buffer 已验证可用！），再由 fragment 从 buffer 采样（texel buffer）；
  ③ 或加显式 `vkCmdPipelineBarrier(STORAGE_WRITE→SHADER_READ)` 后的 CACHE_FLUSH job（参考 0035/0041）。
  **方向②（convert 写 buffer 而非 image）最可能绕开这个 v9 未验证的 image 写入坑，且 storage buffer 已被同硬件验证可行。**

**diag748（M2V_DUMP_CONVERTED 探针）：探针工具本身对 YCbCr 转换图像不可靠，需注意。**
- 加了 `M2V_DUMP_CONVERTED=1`（boot-arg `mali-dump-converted=1`）：让 YCbCr 的 get_bytes 走 `read_region` 读**转换后图像**。
  但发现：① YCbCr 的 `planes = Storage::Image && two_planes::holds_planes`，`holds_planes` 是 **b3a8** 的判定，YCbCr 为 false
  ⇒ YCbCr 的 get_bytes **本就走 read_region（读转换图）**，不是 raw words（之前 `samp tex nz=403` 我误判为 raw）。
  ② 但 `samp tex` 探针按 `fmt==500` 用 **4 字节/texel** 读，而转换图是 **Rgba16f 8 字节** ⇒ 探针**读错尺寸**，`nz=403` 是假象，
  不能作为「转换图黑」的证据。**要可信读回，探针对 YCbCr 须用 8 字节 texel，或加独立 GPU 回读。**
- **结论不变**：黑屏 = v9 compute-convert（写 storage image）→ fragment 采样 这条未验证路径；工具限制使得"转换图到底黑不黑"仍
  未能从设备日志可信判定，但 CPU 17 测试证明逻辑正确 ⇒ 只可能是 v9 GPU 写/可见性。
- **下一步（明确）**：实现 **convert 写 storage buffer**（参考仓验证可行），或把 `samp tex` 探针对 YCbCr 改 8 字节先取可信读数再定。
  （按用户要求，本轮起重大突破只本地 git 存档，不推 GitHub。）

**★★★★★ diag749 决定性读数（8 字节 texel 读转换图）：YCbCr convert 在 v9 上把 80% 有内容的源转成 2.4% 有内容的黑图。**
- `samp tex 3416x3416 fmt=500 nz=200/8250`（**2.4% 非零**，rgb=200）= 转换后图像**几乎全黑**。
  对照源 surface `wb #5 copy id=9 nz=52822/65858`（**80% 非零**，有真实壁纸内容）。
- ⇒ **铁证**：convert 逻辑对（CPU 17 测试过）、全尺寸执行、屏障有，但 **v9 GPU 上把有内容的输入写成几乎全黑的 storage image**。
  2.4% 非零 = 只有少数 texel 写对/边缘，绝大部分写成 0。
- **⇒ 黑屏根因锁定**：**v9 compute 写 R16G16B16A16_SFLOAT storage image 大面积产出 0**（格式/descriptor/写路径在 v9 上不可靠）。
  这是纯 GPU 栈（metal2vulkan convert + PanVK v9 storage image）问题，与显示/内核/复位无关。
- **修复方向（按可行性）**：
  - **A（最可能）**：convert 输出改 **R32G32B32A32_SFLOAT**（Rgba32f，Vulkan 核心存储格式，v9 必支持）或改 **storage buffer**——
    参考仓证明 v9 compute 写 storage buffer 可行。改 metal2vulkan `image_formats`/`ycbcr_convert` 的 Converted 输出格式，重建 bridge。
  - **B**：查 v9 `pan_storage_texture_emit` 对 R16G16B16A16_SFLOAT 的 descriptor 是否写错（PAN_BIND_STORAGE_IMAGE 虽标了但 v9 后端可能不支持该 storage 格式）。
  - **C**：走 PanVK 原生 `KHR_sampler_ycbcr_conversion`（硬件 YUV 单元，避开 compute），但 metal2vulkan 未用此路径，改动大。

**★★★★ diag750（convert 输出改 Rgba32f 试验）：更糟——Rgba32f storage image 让 GPU 作业 fault。已回退。**
- 把 Converted 输出 R16G16B16A16_SFLOAT→R32G32B32A32_SFLOAT（`ycbcr_image::image_formats` + `ycbcr_convert` 输出格式），重建 bridge。
- 结果：`d2sub fail pid=56 raw=10000 jsst=5 ch=48`（**GPU 作业 fault**，raw bit16=fault）；`pass-end id=10 draws=0`（合成 draw 全没执行）；
  `wb id=10 nz=0`（全零，连不透明黑都没了）；`dscan bright=0 px0=0`（连绿色 clear 都没了，比之前更黑）。
- **⇒ 铁证**：**v9 的 storage image 写入整体不可靠**——Rgba16f 写黑（2.4%），Rgba32f **fault**。两者都不行。
  已 `git revert bb2d7a353`（metal2vulkan-ref 本地）。**唯一已验证可行的是 compute 写 storage buffer**（参考仓 3 次一致）。
- **⇒ 最终方案锁定**：把 YCbCr convert 的输出从 **storage image 改为 storage buffer**（参考仓 `v9-compute-dispatch-validated` 证明可行），
  fragment 用 **texel buffer**（`VkBufferView` + sampled image over buffer）采样。这是 metal2vulkan 的结构性改动（`ycbcr_convert.rs`
  的 IMAGE_BINDING 从 storage image 改 storage buffer；`ycbcr_image.rs` 的 converted image 改 buffer-backed texture）。
  **这是唯一剩余可行路径**，工作量中等偏大但方向确定、有同硬件参考背书。
- **本地存档**：按用户要求，diag748-750 重大进展只本地 git 提交（metal2vulkan-ref `261f34585`/`18418f5b4`、board `173549d`/`4c6af23`），**未推 GitHub**。

**★★ diag751（linear-tiled storage 试验）：linear storage image 也 fault，已回退。三种 storage image 变体全不可行。**
- `M2V_LINEAR_STORAGE=1` 让 storage image 用 LINEAR tiling → 仍 `d2sub fail raw=10000 ch=5b`、`bright=0`、wallpaper 黑。已 `git revert 064cac0da`。
- **⇒ storage image 写入三变体全部不可行**：optimal+Rgba16f（写 2.4% 黑）、optimal+Rgba32f（fault）、linear+任何（fault）。
  **唯一出路确定 = storage buffer（参考仓验证可行）。**
- **fault 观察（需注意）**：`d2sub fail raw=10000 ch=5b/48` 在 diag743 起间断出现（0-3 次），diag733/741/742/744 为 0；
  它对应 vertex/tiler 链（`ty=11 cfg=…`, `vabuf 43fa0000 44750000` = 顶点坐标），**不是 convert compute**，且间断 ⇒ 可能是某个特定 draw 的次生 fault，
  非 wallpaper 核心。**不纠结它**，聚焦 storage-buffer 改造（这才是确定可行的正解）。

**⇒ 下一步（唯一确定可行）：YCbCr convert 输出 storage image → storage buffer 的结构性改造。**
- `ycbcr_convert.rs`：`IMAGE_BINDING` 从 2D storage image 改为 storage buffer（`b.resource` → words_buffer，按 x + y*width 索引写 RGBA）；
- `ycbcr_image.rs`：converted 存储从 `Storage::Image` 改为 buffer-backed，composite 采样用 **texel buffer**（`VkBufferView` + 线性 sampled image over buffer）；
- 重建 bridge（已验证可重建）。工作量大但方向确定、有同硬件背书。

**★★ diag752（convert 前对 storage image 做 transfer clear 红色）：红色【没】出现在 composite——连 transfer 写都到不了合成。**
- 用 `M2V_CONVERT_CLEAR=1` 在 convert dispatch 前 `vkCmdClearColorImage(image, GENERAL, red)`。结果 composite 仍全黑，**无红色**。
- **重要澄清**：回看所有 diag（733-752）的 `dscan bright=4121 px0=ff00ff00` **全是内核/显示驱动的绿测试图案**，不是 CA 壁纸。
  `bright=0` 是 CA 接管后。**CA 的壁纸从未真正上屏**（diag733 也只是绿测试图案 + id=4 900x150 小表面有内容）。
- **diag752 事实**：只有 id=8（J120 源 YCbCr 平面）有内容（nz=52822）；三个合成 pass（id=1/2/9）全 `draws=2 clear=0` 输出黑；
  converted image（get_bytes 读）nz=200/8250（2.4%）。
- **⇒ 关键否定**：convert-clear（transfer 写）也不出红 ⇒ 不只是 compute 写坏，而是 **converted image 的「写入→合成采样」整条路不通**，
  甚至 `cmd_clear_color_image` 也可能被 PanVK v9 忽略（和 `CmdPipelineBarrier2` 一样）。指向 **PanVK v9 的 image 写/布局操作整体缺失**（compute imageStore、clear、可能 copy 都不生效）。
- **fault 与回归**：`d2sub fail raw=10000 ch=5b`（vertex/tiler 链，vabuf=顶点坐标）从 diag743 起间断出现，diag733-742 为 0。
  diag743 是 pitch 放宽（`pan_mod.c`）——可能是回归源，但 diag744 又 0，波动大（特定 draw 偶发）。
- **eigenflux 助手建议**（已问，详见对话）：v9 imageStore 已实现但验证少；fault 像 descriptor format/layout 问题；SSBO→Copy→Image 稳。
- **⇒ 下一步二选一**：(A) 深挖 PanVK v9 为何 clear/copy/imageStore 都不生效（查 panvk v9 是否缺 image 写路径、或 descriptor 的 storage_tex 指向错）；
  (B) 彻底走 SSBO：convert 写 SSBO（已验证可行）→ 但若 copy 到 image 也不生效（PanVK v9 image 写整体坏），则需 texel buffer 直接采样 SSBO（不经 image）。
  **B 的 texel-buffer 变体最保险**（完全绕开 image 写），但改动最大。
- **安全**：diag752 于 11:21 启动、11:31:53 自动回 fastboot；内核未改（只 bridge/plugin），复位正常。本地存档，未推 GitHub。

**★★★★★ diag753 决定性突破（clear-only 青色）：GPU 合成链路完全打通！compute 写 storage image 才是 convert 唯一短板；另有独立的「送显表面≠合成表面」问题。**
- 方法（eigenflux 助手建议）：`M2V_CONVERT_CLEAR=2` = 把 converted image **清成青色（`vkCmdClearColorImage`，PanVK 里走 `vk_meta_clear_color_image` = render pass）后跳过 compute**，让 image 是纯青色。
- **结果（铁证）**：`wb id=9/id=10 ... mid=ff00ffff rgb=66065`（**全屏青色**）！
  ⇒ ① **storage image 的 clear（render pass 写）在 v9 上生效**；② **composite 采样的就是这块 converted image（绑定正确）**；
  ③ **convert→composite→id=9/id=10 表面的整条 GPU 合成链路是通的**。
- **⇒ 黑屏真因精确定位**：不是 image 写全废（clear 能写），而是 **compute `imageStore` 写 storage image 在 v9 上不行**（只 2.4% 或 fault）。
  **render pass 写 image 行、compute 写不行** —— 这给修复指明方向：convert 从 compute 改成 **render pass（全屏 quad fragment shader）**，或 SSBO+copy（copy 也走非-compute 路径）。
- **另一独立问题（新）**：dscan 的 scanout 缓冲 `v=fffffff9d1e25000`：swap 前=绿测试图案(`px0=ff00ff00`)、swap 后=黑(`px0=00000000`)；
  而合成的 id=9/id=10 是青色。**⇒ swap 送显的表面不是合成的青色表面**（送的是另一个黑的），这是**送显链路的独立问题**，需查 swap 送的是哪个 surface id。
- **安全**：diag753 于 11:43:41 启动、11:54:36 自动回 fastboot；内核未改，复位正常。本地存档，未推 GitHub。

**★★ diag753 送显时序分析：青色没上屏的真正原因是「backboardd 只 swap 3 次后停摆」，不是送显 bug。**
- 时序（按日志行）：`gop frame 1 px0=00000000`（line 1453，gop 拷第 1 帧=黑）→ 多次 `dswap sub=3`（line 1666-2084，
  **swap 计数始终=3，不再增长**）→ `pass-end id=9`（line 2154，合成）→ `wb id=9 mid=ff00ffff`（line 2237，青色）。
- **⇒ 关键**：CA 只在**早期 swap 了 3 次（此时合成还没完成，内容是黑）**，之后合成出青色但**不再 swap**（sub 一直=3）。
  gop 也只拷 1 帧（且 `GPU wait 303723us`=303ms 慢）。**⇒ 不是送显链路 bug，而是 backboardd 渲染循环在合成 3 帧后停摆**——
  即 handover 反复出现的「backboardd 合成几帧后卡住」性能问题（gop/合成每帧 GPU wait 仍 ~300ms 级）。
- **⇒ 完整问题分解（三个叠加）**：
  1. **convert compute 写 storage image 坏**（2.4%/fault）→ 修：改 render pass 写（已证 render pass 写 image 可行）。
  2. **backboardd 只 swap 3 次后停摆**（性能/同步，gop GPU wait 303ms）→ 这是「青色没上屏」的直接原因，也是历史大头。
  3. 两者叠加 ⇒ 早期 3 帧黑（convert 坏）且之后不再合成（停摆）。
- **⇒ 优先级修正**：**先解决 backboardd 停摆（性能）**比修 convert 更接近「画面出来」——因为即使 convert 坏，只要 backboardd 持续合成，
  gop 就能持续拿到帧（至少能看到非黑/青色帧验证链路）；反之 convert 修好但只 3 帧也上不了屏。
  停摆根因待查：gop presenter 的 `GPU wait 303ms`（等 GPU 队列积压？fence 慢？）、或 backboardd 侧提交慢。
- **安全**：diag753 复位正常；本地存档，未推 GitHub。

**★★ diag754（强制 CAMetalLayer displaySync off + ≥3 drawable，mapple 方案）：无效——backboardd 仍只 swap 3 次。**
- hook 生效（所有进程 `CAMetalLayer displaySync forced off=1, drawables>=3`），但 `dswap sub` 仍停在 3，壁纸仍黑。
- **⇒ displaySync off 只影响 CAMetalLayer 客户端（SpringBoard 等），不影响 backboardd 合成器**——backboardd 是 render server，用 CA 内部路径，不是 CAMetalLayer。
- **驱动 swap 路径分析**：`native_legacy_gpu_offer` 成功 → `sheng-early-retire=1`（默认）→ `retireSwap(request,true)` → **`IOMobileFramebufferLegacy::completeCurrentSwap()` + `native_legacy_retirement_observed`**（这是通知 CA swap 已 retire 的机制）→ `kickSwapQueue`。即 **swap 会提前 retire，CA 应收到 completeCurrentSwap**。但 CA 仍停 3 帧。
- **diag754 无任何 vsync 日志**（无 client 注册、无 `native_legacy_vsync_observed` 事件），且 diag754 未传 `sheng-vsync`（refresh tick 根本没 arm）。
- **⇒ 停摆根因锁定方向**（eigenflux 助手确认）：**backboardd 的 CA 渲染循环靠 Display Link / VSync 驱动；我们的自研显示驱动没让它收到 vsync 脉冲 → CA 判定屏幕无刷新 → 合成几帧后停管线**。`sheng-early-retire` 的 swap 完成通知不够（CA 还要 vsync 来 tick 下一帧）。
- **⇒ 下一步**：查 backboardd 如何向 IOMobileFramebufferLegacy 注册 vsync / display-link（哪个 selector/方法），确保我们的驱动响应它并持续发 vsync（`sheng-vsync` 要传且 client 注册路径要通）。eigenflux 助手答应匹配 2-3 位 IOMFB 链路专家，可对具体 selector。
- **安全**：diag754 于 12:11:51 启动、12:22:46 自动回 fastboot；内核未改（只 plugin），复位正常。本地存档，未推 GitHub。

**★★ diag755（startVsync 在 startHardware 后二次调用 + sheng-vsync=60）：仍无效——dswap 仍 3、vsync 日志仍 0、backboardd 仍空闲在 CFRunLoop。**
- 驱动修复：`startVsync()` 在 `start()` 里调时 `primary/bootMapping` 未就绪（它们在 `startHardware()` 设），guard 直接 return；改为 `startHardware()` 设好后**再调一次 `startVsync()`**（GopFramebuffer 本地提交）。+ 传 `sheng-vsync=60`。
- 结果：`dswap sub` 仍 **3**（不增长），`vsync` 日志仍 **0**，壁纸黑；backboardd 主线程 **99/103 采样仍停在 `CFRunLoopRun`（mach_msg 空闲）**——合成几帧后进入空闲，等一个 tick 事件但它没来。
- **⇒ vsync tick 修复（即使 startVsync 跑了）也没让 backboardd 醒**。可能：(a) backboardd 没注册 vsync client（`vsyncWanted()` 恒 false，tick 空转不发）；(b) backboardd 等的是**别的 mach 消息/端口**，不是我们 `native_legacy_vsync_notify` 发的 type-5；(c) `native_legacy_vsync_observed` 本就不打 sheng 日志（"0 日志"是假阴性）。
- **⇒ 现状定性**：GPU 栈已到「**合成链路完全工作、只差 backboardd 持续出帧**」——这是历史上 handover 反复卡住的同一处。需要 **IOMobileFramebufferLegacy 的 vsync/swap 私有回调准确语义**（backboardd 到底等哪个 mach 消息来 tick 合成），无公开文档，需逆向原厂镜像或懂 IOMFB 的人。
- **安全**：diag755 于 12:33:12 启动、12:44:00 自动回 fastboot；内核只改显示驱动 vsync 启动时机（不碰复位），复位正常。本地存档，未推 GitHub。

**★★★★ diag756（加 vsync 诊断日志 + CADisableFrameTiming）：铁证 `wanted=0`——backboardd 根本没注册 vsync client。**
- 驱动加日志后：`vs start hz=60 pri=1 map=1 tmr=0 wanted=0` / `vs start hz=60 pri=1 map=1 tmr=1 wanted=0`。
  ⇒ startVsync **两次都跑了**（参数全对、tmr 建好），但 **`wanted=0`（+5592 client 队列恒空）** ⇒ `armVsync` 的 `!vsyncWanted()` 直接 return ⇒ **tick 从不 arm、从不发 vsync**（`vs tick` 从未出现）。
- `CADisableFrameTiming=1` 也没让 dswap 增长（仍 sub=3），CA 仍停。
- **⇒ 根因彻底锁定**：**backboardd/CA 没有向我们的显示驱动注册 vsync client（+5592 队列为空）**。family 的 `native_legacy_vsync_notify`（type-5 发送者）依赖这个队列，队列空 → 不发 vsync → CA 无 tick → 停摆。
- **⇒ 下一步**：查 backboardd 为何不注册 client。eigenflux 助手线索：backboardd 可能用 **mach port 上的 `kIOMFBVSyncNotification`** + `setVSyncNotificationsEnabled(true)` 注册，而非 family 的 +5592 队列（我们 `native_legacy_vsync_notify` 走的是后者）。diag757 加 `vs kick` 日志确认 kickSwapQueue（selector-72 注册落点）是否被调用、+5592 是否真的空。
- **安全**：diag756 于 12:54:20 启动、13:05:17 自动回 fastboot；内核只加诊断日志（不碰复位），复位正常。本地存档，未推 GitHub。

## 0.3 历史推导过程（613→627，含被后续实验否证的中间结论；当前结论见 0.0-0.2）

在 `renderCommandEncoderWithDescriptor` 里把显示面 pass 强制 `loadAction=Clear, clearColor=(0,1,0,1)`
并跳过该 pass 的全部 draw 后：
- `pass-end id=1/2 draws=0`（生效）；
- **`wb #96 id=4 lbl=com.apple.coreanimation.framebuffer-surface fmt=42475241 1600x2560 nz=66065/66065
  rgb=66065 mid=ff00ff00`，8×8 网格全 `G`** —— 我们强制的纯绿**确实写进了显示用 framebuffer 表面**。

注意：显示面是一个**多块轮换的池**（日志里出现 id=1/2/4/5/9/10/11…），单看某一块为黑不能说明问题。

**629 否证了 628 的"绿已写入"**：629 把强制绿扩到整段会话后，`pass-end id=1/2 draws=0`（跳过 draw 生效）
但 `wb id=1/2 nz=0/66065`（**连清屏色都没有**）。原因是一个实现错误：
`renderCommandEncoderWithDescriptor` 里 `pass.colors[i].clear` 与 `out.load` 是在
`for(unsigned i=0;i<8;i++) attachment(...)` 循环里从 `MTLRenderPassDescriptor` **拷贝**的，
而我把 `d.colorAttachments[0].loadAction/clearColor` 的改写放在该循环**之后**（`NmbCommandBuffer *handle=_handle;` 附近），
等于从未传给运行时。→ 628 里 id=4 的那块绿来自别的写入路径，不能作为"显示面已带我们的内容"的证据。
630 已把改写移到循环之前（并同时置 `storeAction=MTLStoreActionStore`），另加"命令缓冲完成后把显示尺寸表面
涂绿"（`paintSurfacesGreen`，带 `vm_region_64` 可写判定）作双保险。

**另一条必须记住的事实**：本插件（经 NSBundle 后期加载）里的 `__DATA,__interpose`
对 `MGCopyAnswer` 之外的符号**没有生效** —— `IOSurfaceCreate`、`IOConnectCallStructMethod`、
`IOConnectCallMethod` 三处 interpose 在 626/627/628/629 全程零日志。相关死代码已在 630 删除；
不要再走 interpose 路线去观测 CA 的表面创建或 IOMFB 调用。

生效改动链（逐轮排除）：
1. **616** 写回改走运行时 `nmb_texture_get_bytes`（shadow 的唯一回拷路径）；
2. **617** 证明层树非空（`pass-end draws=39`），但 '&w4a' 表面仍零；
3. **618/619** 8B/px 表面改用 `RGBA16Float(115)` 以精确别名；行距按 `alloc/height` 推断；
4. **620/621** `newBufferWithBytesNoCopy` 被拒不再返回 nil；
5. **622** 打开 PanVK 的 `VK_EXT_external_memory_host`（当年"会崩渲染服务器"实为已修的 CTR_EL0 SIGILL）；
6. **623** 表面导入恢复上游零拷贝语义（`alias`，0 拒绝，0 崩溃）；
7. **624** 把清除 QuartzCore `CADeviceUseCIF10` 深色字节提前到插件加载轮询 → **`dswap rej=0`**，
   显示面固定为 'BGRA' row=6400；
8. **625** `dswap sub=223 acc=223 rej=0`，`pass-end id=1/2 draws=67/39/32/28`，源表面有结构
   （`420f 3416x3416`、`80AL 900x150` 的网格非均匀）；**但 1600x2560 显示面 `mid=ff000000` 全黑**。
9. **626 从未刷入**（`run-diag.sh 626` 当时设备既无 adb 也无 fastboot，脚本直接退出；slot b 仍是 625）。
10. **627** 增加显示面原地 180° 翻转（`rotateFramebuffer180`，仅对 `com.apple.coreanimation.framebuffer-surface`）
    —— 该改动的前提（"画面颠倒"）已被证伪，属无效改动，待有画面后再评估是否保留。

**当前真正的卡点**：合成 pass 确实执行（最多 67 次 draw）、源表面确有结构、swap 全部被接受，
但送显的 1600×2560 表面内容是**不透明黑**（`mid=ff000000`，8×8 网格全 `k`）。
需要区分：(a) 被采样的层纹理在 GPU 里其实是空的（跨进程/跨表面的内容没到位）；
(b) 混合/状态把结果压成黑（如源 alpha=0、writeMask、blend 因子）；
(c) 送显表面与 `wb` 采到的并非同一块（626 的 `id=/lbl=` 探针未上机，尚未排除）。
下一步应做 **626 的两枚探针**（`wb` 带 `id=/lbl=`、枚举 IOMobileFramebuffer user-client selector）
+ **按 pass 回读**（`mali-dumpx`，注意 `mkNNN.sh` 由 `sed s/62x/62y/` 生成时会把 `argsNNN.txt` 文件名一起改掉，
导致注入静默失败——必须显式创建对应 args 文件）。


### 0.1 最重要的参照：本仓库自己的 `drivers/AdrenoMetal`（同前端、已跑通）
不要再去外部项目猜，**UniXNU 的 AdrenoMetal 就是权威参照**（`E:\workspace\Repository\UniXNU\drivers\AdrenoMetal`）：

- `NativeBridgeMetalFrontend.mm:391 surfaceBuffer()`：IOSurface 用
  `nmb_buffer_new_no_copy_releasing(gDevice, base, bytes, Shared, releaseSurface, CFRetain(surface))`
  **零拷贝导入表面自身页**；不是"拷贝快照 + 写回"。
- `NativeBridgeMetalFrontend.mm:1831`（**与我们的症状逐字对应**）：
  *"Extended-range 10-bit (XR10) framebuffers are withheld: this display chain presents 8-bit BGRX scanout only.
  The render server picks its wide-gamut 64-bit (and Apple-compressed) framebuffer when a device offers them, and
  the display driver could not show it (**int-089: the swap's surface was '&w4a', 8 bytes per pixel, and every
  swap was refused**)."* 解法：`if(!strcmp(name,"supportsExtendedXR10Formats")) value=0;`
  （我们的对应行在 `frontend/NativeBridgeMetalFrontend.mm:4992`，对 backboardd 已生效）。
- `GpuScanoutPresenter.h`：呈现是 **GPU blit**——合成器的 IOSurface 页与固件扫描缓冲都用
  `newBufferWithBytesNoCopy:` 导入，"No CPU touches a pixel"，调用返回即 GPU 已完成。
  另有 `GpuScanoutClient.h`（内核在 swap 前等 GPU 完成）。
- 结论：**我们的显示/呈现架构应向它对齐**（零拷贝表面 + GPU 呈现），而不是 CPU 拷贝 + 写回。

### 0.2 本轮已做的改动（全部仅用户态；kernel.macho 仍为 `231e48e2…`，复位 fastboot 链不变）
- **diag616**：写回改走运行时 `nmb_texture_get_bytes`（唯一会把 shadow 像素拷回的路径）+ 只读页保护。
  结果：显示面首次拿到真实像素（`wb … nz=66065/66065 … get`），`dswap acc` 由 2 增至 30+。
- **diag617**：加 `pass-end id=… draws=… clear=…` 与 `wb` 的 8×8 颜色网格。测得 `pass-end id=3 draws=39`
  → **层树不是空的**，CA 确实在画；但 '&w4a' 表面仍回零。
- **diag618/619**：8B/px 表面的纹理不再收窄成 BGRA8，改用同字节数的 `RGBA16Float(115)`（行距 12800=1600×8 可精确别名）；
  表面行距改由 `alloc/height` 推断（修 `RowPitch 6400 vs 12800`）。
- **diag620/621**：`newBufferWithBytesNoCopy` 被拒时不再返回 nil，而是退化为"普通 buffer + 提交时重读调用方内存"。
- **diag622（关键）**：在 PanVK ICD 打开 `VK_EXT_external_memory_host`
  （`src/panfrost/vulkan/panvk_vX_physical_device.c:171`，ninja 目标
  `src/panfrost/vulkan/libvulkan_panfrost.dylib`）。测得 `no-copy buffer refused=0`、`md ih fail=0`、
  无崩溃、无 FAIL —— **当年"host 路径崩渲染服务器"就是已修掉的 CTR_EL0 SIGILL**。
- **diag623**：`surfaceBuffer()` 恢复上游零拷贝语义（no-copy 优先、失败才退回拷贝），
  零拷贝时跳过自我写回（日志标 `alias`）。
- **diag624 候选（已编译，待刷）**：把 `clearDeepFramebuffer()` 提前——插件构造函数里起
  `early-deep-clear` 线程，20ms×300 轮询（QuartzCore 未加载时 dlsym 为空即跳过）。
  依据：614/615/617 是 '&w4a'、616/618/622 是 BGRA，**非确定性正来自这个竞态**。

### 0.3 当前卡点（623 之后需复核）
GPU 执行、表面导入、swap 接受、面板呈现均已通；显示面被写成**不透明黑**（`mid=ff000000`，网格全 `k`）。
注意测量伪象：`samp` 在**编码期**读被采样纹理，若该纹理是同一 command buffer 稍后才渲染的离屏目标，必然读到旧值——
不能据此断言"层是空的"。可信信号是命令缓冲结束后的 `wb` 网格与内核 `dscan`。

- **日志偏移坑**：`cycle614.sh` 把日志窗口写成了 `skip=2614248`（正确的是 **2613248**），读到全零还误报
  "no log header"。已修正；614 日志本身完好（uptime 932s，rounds=95，errors=0）。
- **显示驱动是好的**：开机扫描缓冲有内容（`dscan ... nz=32768/32768 px0=ff00ff00 pxmid=ffffffff`，
  就是用户看到的"白框一闪"），CA 接手后同一地址变全零（`nz=0 dark=32768`）。
- **主显示面格式错配（新根因）**：CA 的显示 swap 面是 `'&w4a'` = `MTLPixelFormatBGRA10_XR (552)`，
  Apple 按 **8 字节/像素** 存储（1600×2560 alloc=32,899,072）。前端因 panvk/metal2vulkan 不支持 552
  作颜色附件，把它**收窄成 BGRA8(80)**；但 4 字节纹理盖在 8 字节表面上会"落到别处"
  （代码注释 diag609：566 次 draw 后 copy buffer 仍全零；614 `wb` 全零印证）。
  而显示驱动只接受 BGRA(4B/px)，因此 `dswap sub=310 acc=6 rej=304`——绝大多数 swap 被拒。
- **不是空 layer tree**：合成确实采样到了有颜色的源（`J120.HEIC` 壁纸、900×150 CA 面），
  但写入的显示面始终为零，所以屏黑。
- 社区对照：HackiOS 的 CA 显示面是**普通 BGRA8 1125×2436**（`Documentation/metal-glass.md`），
  他们也必须把渲染纹理拷回 IOSurface；ios-topaz 用 `SweetSurface`+IOMobileFramebuffer，MDP 直接扫
  iOS surface，双缓冲且做真正的 cache maintenance。
- **diag615 结果：IOSurfaceCreate 改写无效但拿到真因**。interpose 装上（5 个进程都有 `display surfaces interposed`），
  但 `made plain BGRA` **0 次**，显示面仍是 `sf=26773461 reqfmt=552 row=12800`——说明 backboardd 在插件加载后
  根本没再走 `IOSurfaceCreate` 建显示面。615 其余指标与 614 完全一致（`dswap sub=314 acc=2 rej=312`、全零、无崩溃）。
- **真因（diag615 第 783 行运行时通告）**：
  `[metal2vulkan-degrade-shadowed-texture] a 2D BGRA8Unorm texture of 1600x2560 over a buffer at offset 0 with
  rows of 12800 bytes: the device's linear image ... lays its texels out otherwise than Metal ... (rows 6400 bytes
  apart, a subresource of 16384000 bytes, aligned to 4096); its texels are copied into an image before each use
  and back after each write`。
  即：**Metal 的行距(12800) 与 panvk 线性图像的行距(6400) 不一致 → 运行时把纹理 shadow 化**，像素画在运行时私有图像里；
  我们写回时读的是 import 的 copy buffer（渲染前的旧内容）→ 永远全零。这就是"画了却落不到表面"的机制。
  另一条同类通告：`a 2D RG16Float texture of 900x150 over a buffer ... rows of 3616 bytes`（同样被 shadow）。
- **diag616 措施（仅用户态）**：`surfaceWriteBackTexture` 改为走运行时自己的 CPU 读路径
  `nmb_texture_get_bytes(handle, surface_base+offset, row=表面行距, ...)`——只有这条路径会把 shadow 的像素拷回；
  失败才退回读 copy buffer。写回后做 `sys_dcache_flush`；`wb` 日志改为采样**表面本身**并标注走的是 `get` 还是 `copy`。
  另外加只读页保护（`vm_region_64` 判 `VM_PROT_WRITE`），避免踩别的进程映射的只读表面（曾致 SpringBoard SIGSEGV）。
- **diag617 候选（已编译，未刷）**：显示面格式的源头在 IOMobileFramebuffer 的 user-client 应答里。
  在 backboardd 拦截 `IOConnectCallStructMethod` / `IOConnectCallMethod`，把应答结构体里出现的深色 fourcc
  （`&w4a`/`b3a8`/`w30r`/`w4s8`/`w40a`）整字替换成 `BGRA`，让 CA 自己按 8bit 分配显示面（无需内核逐帧转换）；
  同时给 `IOSurfaceCreate` 加观察日志 `surface create %08x WxH`，确定显示面到底由谁创建。
  链接需 `-Wl,-U,_IOConnectCallMethod -Wl,-U,_IOConnectCallStructMethod`（已加进 build-plugin19.sh）。


---

## 1. 一句话结论

**GPU 执行层已经打通**：job slot/配置、MMU 页表与 TLB、并发、内存/BO 管理、host 页导入都修正后，
fragment / compute / MALLOC_VERTEX(顶点瓦片) 三类作业全部成功，`md sub FAIL = 0`（diag553/554）。

**backboardd 的 SIGILL 根因已找到并修复（diag573 起）**：前端自写的 `sys_dcache_flush`
（frontend/NativeBridgeMetalFrontend.mm）第一条指令 `mrs x8, CTR_EL0` 在本内核上被 trap 成
SIGILL（iOS/XNU 对 EL0 的 CTR_EL0 读取会 trap；mesa 的 `cache_ops_aarch64.c` 在 `__APPLE__`
下也是硬编码 128 字节行、从不读 CTR_EL0）。surface 回写第一次调用该函数时渲染服务器就死，
正好对应"约 80–130 次绘制后 st=4"。**修复：行大小固定 64 字节**（Cortex-A76/A55 为 64；
128 字节行的核只是重复冲洗，无害）。diag573/575 中 st=4 风暴消失。

**剩余问题**：backboardd 在会话 t≈260s 起、每个实例存活约 10s 后以 SIGABRT(st=6) 退出。
探针帧回溯 + dladdr 已确认 abort 栈：
`abort ← MALI_PRIMITIVE_print ← pandecode_abort_on_fault ← panvk_v9_gpu_queue_submit ← vk_queue_submit_final ← vk_queue_flush ← vk_common_QueueSubmit`。
即插件硬编码的 `PANVK_DEBUG=startup,sync` 让 panvk 在每次提交后解码作业链，作业头的
`exception_status` 因 CPU 缓存里有提交前的旧值（本板 GPU 与 CPU 不缓存一致）而读到 0 ≠ 0x1，
`pandecode_abort_on_fault` 就 abort()。内核无任何 `md sub FAIL`、fence 正常递增——是调试路径的
缓存一致性伪象，不是真 GPU 故障。**修复：`PANVK_DEBUG=startup`（去掉 sync）**，diag577 验证中。

---

## 2. 本轮改动（按层）

### 2.1 内核 `package/NativeMali.cpp`
- **job slot 布局纠正**：厂商寄存器捕获证明槽位块是 `0x1840 + n*0x80`（slot0=fragment，slot1=顶点/tiler/compute），
  不是常见的 0x40 步进；`JOB_INT` 完成位 bit0/bit1、故障位 bit16/bit17。
- **JS_CONFIG 纠正**：按链首作业类型写 `0x85000 | (type<<8)`（如 `0x85300`/`0x85B00`）；此前固定 `0x3700`(type 7=TILER)
  导致 compute 被按瓦片作业执行并报 `TILE_RANGE_FAULT (0x58)`。
- **槽位选择**：按提交自带的 `PANFROST_JD_REQ_FS` 标志（fragment→slot0，其余→slot1），与 kbase 一致。
- **BO 清零**：新分配 BO 全部 bzero（kbase 语义；panvk 依赖作业头/瓦片堆初始为零）。
- **MMU**：1 GiB VA（496×2 MiB 窗口）；页表为一次非连续分配，每窗口独立 4 KiB L3 表；
  映射按窗口切分并做 **AS LOCK+FLUSH_MEM（TLB 失效）**；修复跨窗口映射越界的老问题。
- **惰性 AS 初始化**：`dev.init` 只上电；页表在**首次用户态 GPU 操作**时建立，避免启动 late-probe 上下文
  IOKit 分配死锁（此前 546/547 引导卡死即此）。
- **全局并发锁**：BO 表/VA 位图/提交共用一把无分配原子锁（OSCompareAndSwap），消除多进程并发导致的
  随机 `TILE_RANGE`/`INSTR_INVALID_ENC`（diag552→553 的 3 次失败→0）。
- **host 页导入**（`VK_EXT_external_memory_host` 内核侧）：新增 `kMaliAbiMethodBoImport`，
  `IOMemoryDescriptor::withAddressRange` + prepare（InOut→In→Out 方向回退，支持只读页），映射进 GPU 窗口。
- BO 表 64→128（ABI 两份头同步：`package/NativeMaliABI.h`、mesa 树副本）。

### 2.2 PanVK v9 ICD（mesa 工作树（`tmp/mesa-git`，未入库））
- `VK_EXT_external_memory_host` 全链路：`panvk_AllocateMemory` 导入分支、`panvk_MapMemory` 返回宿主指针、
  `vkGetMemoryHostPointerPropertiesEXT`、external buffer properties、Properties2 链的
  `minImportedHostPointerAlignment=4096`（`panvk_apple_entrypoints.c`）。
- 现**关闭** `.EXT_external_memory_host`（见第 4 节：运行时 host-memory 路径疑似崩溃源；改走拷贝式表面）。
- `native_drm_darwin.c`：`native_mali_import_host()`（按指针导入），失败作业链转储（`md jc/md jcw`），
  异常返回码在 `MaliAbiSubmitReply` 里带出。

### 2.3 Metal 插件（`MaliMetal/metal-plugin`）
- IOSurface 导入改为**拷贝式**（`nmb_buffer_new`，缓存命中时刷新），`presentDrawable` 完成回调把纹理回写 IOSurface；
  绕开 host-memory 导入路径。
- `narrowXR` 扩展：550/551（BGR10_A2 / sRGB）也窄化为 BGRA8，并且 **默认全局开启**（渲染服务器的设备可能走
  discovery 路径而非 `newDevice`）。
- 崩溃探针（`installAbortProbe`）总是安装（SIGILL/SIGTRAP/SIGABRT/SIGSEGV/SIGBUS），
  裸 klog（`native_bridge_metal_klog_raw`，无 mutex）+ 72 字节崩溃记录写 frames.trace。
- stderr 转发（pipe+线程）**已移除**：会让渲染线程卡死（st=9，0 提交）。

---

## 3. 验证结果（关键 diag）

| diag | 配置 | 结果 |
| --- | --- | --- |
| 543 | 槽位/配置修正、BO 清零、旧 VA | **全部提交成功**；8 次绘制；无 UI 崩溃（但表面被拒，未真正渲染） |
| 550 | host 导入、1 GiB VA、惰性 AS | 用户态起、导入成功；backboardd 崩溃 |
| 551/552 | + TLB/锁 | 提交失败 1/3 次，故障为并发型；553 起归零 |
| 553 | + 全局锁 | **`md sub FAIL=0`；136 次绘制；backboardd 仍 SIGILL** |
| 554 | + 只读导入方向回退 | `md sub FAIL=0`；导入 prep 失败归零；仍 SIGILL |
| 556 | 关闭 host 扩展、拷贝式表面 | 表面导入 0 拒绝；88 次提交；仍 SIGILL |
| 562 | 拷贝式 + gNarrowXR 全局 + 裸 klog 探针 | 109 次提交；仍 SIGILL；探针无输出 |
| 563/564 | 崩溃探针自检（`__builtin_trap` / `raise(SIGILL)`） | 自检进程 st=5 / st=4，**探针没有任何日志**（通道不可靠） |
| 565 | stderr→裸 klog 转发 | 渲染线程卡死（st=9，0 提交）；已回退 |
| 566 | 恢复版（无 stderr 转发） | 回到 562 状态 |
| 567 | `fc_extended_range`/`fc_framebuffer_fetch` 强制 0 | 特化行确认 `53:00`；**仍 SIGILL** → 该路径无罪 |
| 568 | （旧插件误装）验证异常端口 | 无意义，插件未更新 |
| 569 | Mach task 异常端口（构造函数） | backboardd 卡死在 bundle 加载（dladdr 于 dyld 锁内）→ watchdog st=9 |
| 570 | 同上，改在 device ready 安装 | 仍每 10s 卡死：**`task_set_exception_ports` 对 hardened 进程触发 kGUARD_EXC_EXCEPTION_BEHAVIOR_ENFORCE**（内核源码 ipc_tt.c），Mach 端口方案不可行 |
| 571 | 异常端口逐步日志 | 证实卡在 `task_set_exception_ports` 不返回 |
| 572 | sigaction 夺回 + 周期性守卫 + 自检 | 探针首次工作：**CA 在 device ready 前用 0x…83c 覆盖了 SIGILL/ABRT/SEGV/BUS**；自检 trap 有 `native-metal crash: signal 04 …`；随后抓到真实崩溃 **pc 恒为 abortProbe-0x4e4** |
| 573 | 修复 `sys_dcache_flush`（固定 64 字节行，不读 CTR_EL0） | **st=4 风暴消失**；剩余 SIGABRT(st=6) 每实例 ~10s 一次，abort 栈上一帧在 PanVK ICD 内 |
| 574 | 帧回溯探针（240s 复位） | 4 分钟恰在 abort 阈值(t≈260s)前复位，未抓到 |
| 575 | 同上，900s | 拿到 abort 帧链；`shim fps` 证明主线程在 CFRunLoop 空闲，abort 线程帧在 0x108…（ICD 段） |
| 576 | 帧回溯带 dladdr（image+0x…） | abort 栈符号化：`pandecode_abort_on_fault ← panvk_v9_gpu_queue_submit`，调试 SYNC 路径的缓存伪象 |
| 577 | `PANVK_DEBUG=startup`（去 sync） | **整场 0 崩溃、backboardd 单实例存活 15 分钟**；`v9 draw go total=256`、更大着色器（bin=19456）编译成功、fence 到 243。但 t≈320s 一次 **MMU fault @0x0f0325f40**（超出 0x200000–0x40000000 的 GPU VA 窗口）导致该提交永不完成，客户端挂 fence（12 次超时后停止提交；会话本身未崩） |
| 578 | 内核失败路径加链转储（d2cfault/d2cj/d2cp/d2cfa） | 未复现 fault（空闲会话，9 次绘制） |
| 579 | + pid 日志 + 周期 Home 注入 | 未复现（依旧空闲；HID 注入未见效果） |
| 580 | + `mali-cache=cold1` 冷缓存 | 未复现（39 条 S 特化但仅 9 次绘制） |
| 581 | 内核加扫描缓冲采样（dscan：GOP 映射或 PE console 经 ml_io_map；每 30s 打非零字比例+FNV 哈希） | **内核构建失败被 tail 掩盖**（`ml_io_map` 未在 kext 导出头），mk581 打包了旧内核 → 无 dscan；但抓到 1 次 slot1 job fault（raw=0x20000，链头 ty=11 IDVS，payload 地址均在窗口内，d2mmu st=0）——与 577 的 MMU fault 不同型 |
| 582 | 修复 `ml_io_map` 声明（extern 手声明），重建内核（sha 2e5892d3…） | `dscan` 生效：**面板扫描缓冲 1600×2560 整场哈希恒定**（从未更新）；`lfp` 心跳 prepare/retire/transfer 计数全 0（显示驱动交换路径没有帧进入）；又抓到 1 次 slot1 job fault（同 581 型） |
| 583 | dswap 采样 + 链遍历修正（next@0x18）+ 载荷 dump 扩到 0x180 | **黑屏根因锁定**：`dswap sub=7395 acc=0 rej=7395 rs=4` —— CA 提交 7395 帧全部被显示驱动 `validateSwap` 拒绝（reason=4 = 几何通过但表面级检查失败）；面板缓冲 15 分钟零更新 |
| 584 | drej 采样（被拒表面的 w/h/format/planes/stride/alloc/desc + 请求 state/options） | **黑屏根因确定**：CA 表面 `w=1600 h=2560 fmt=0x26424741('&BGA'，驱动本就接受) planes=1 **stride=1600** alloc=desc=16449536`。alloc=6400×2560+64KiB 证明真实行宽是 **width×4=6400**；'&BGA' 对象把像素宽当行宽报告，`native_legacy_surface_bounds` 因 `stride<width*4` 拒绝。45k+ 帧全部 reason=4 |
| 585 | 显示驱动加 `nativeSurfaceStride()`：stride 装不下一行但 allocation 够时用 width×4（校验/拷贝/翻转/GPU 提交全部统一） | **帧开始被接受**：acc 0→18，`ts=0`（传输成功），`dscan` 哈希变化。但接受的是 '&BGA'（全黑 nz=0）；**142 次拒绝变成 'b3a8' 两平面 XR10** |
| 586 | open 时立即清 deep + 状态线程持续清 | deep 在 t=80 即清（open），但 CA 改用 **'x3s8'**（0x26783338，单平面 8B/px）——清 flags 无效；acc 仍只 20+ |
| 587 | interpose `MGCopyAnswer` 让 deep-colour 键答 false | interpose 安装成功（original 解析到），但**该键不再被调用**（CA 已缓存 deep 能力）；仍 'x3s8'。**结论：CA 的 10-bit 决策在 bundle 加载前完成，MG interpose/清 flags 都无效** |
| 588-590 | dsurf 采样（内核物理映射） | 格式 hex 判断写错；**590 物理映射触发内核挂死、设备失联**（已移除 dsurf、手动强制重启恢复） |
| 591-595 | 用户态 10-bit 表面采样（插件 IOSurfaceGetBaseAddress 直读，安全） | **决定性结论**：CA 的 10-bit 显示表面（'&w4a' 1600×2560 8B/px）整场 80 次采样 **nz=0、哈希恒定——完全空**；插件 64 个 PBGRA pass、623 次 draw 都渲染成功，但 `presentDrawable`/`nextDrawable` **从未被调用**（插件无 CAMetalDrawable 实现）。no-copy 请求 127 次全被拒（QuartzCore+0xa13a8，1.4MB/60KB 等） |

| 596-602 | 呈现修复：commit 完成时把渲染目标 surface 写回 | **根因找到并修复**：`NBTexture.buffer` getter 对 surface 纹理返回 nil（`return _surface?nil:_buffer`），所以 `surfaceWriteBackTexture` 的 `t.buffer` 永远 nil → 写回一直是空操作。新增 `importBuffer` 内部访问器绕过。**diag602：扫描缓冲从全零变成 nz=25798/32768（79% 有内容）！黑屏→有画面** |

### 🎉 突破（diag602，2026-12-10）

**屏幕从全黑到有内容画面**：
- 根因：拷贝式 surface import 的写回从不发生（`NBTexture.buffer` getter 对 surface 返回 nil）。
- 修复：`finish` 时用 `importBuffer`（内部 `_buffer`）把渲染目标 surface 的拷贝 buffer 写回 surface。
- 结果：dscan 从 `nz=0`（全黑）→ `nz=25798/32768`（79% 非零），哈希 `35ac2ce9`（新内容），0 崩溃。
- 注意：画面**静态**（22 次采样哈希不变，虽 acc 帧数在增长）；被接受/出画的是 id=2/3 的 '&BGA' 表面，id=1 的 10-bit 表面仍被拒（rej=310）。
- 下一步：确认画面正确性（颜色/布局），以及为何静态（CA 是否只重绘一帧 / 动画未推进）。

### diag603 更正（写回修复后仍黑）
- `dscan` 带颜色统计后看清：最终画面 `px0=ff000000 pxmid=ff000000`（**不透明黑**），`dark=32768/32768 bright=0`。
- 即 nz=25798 只是 alpha=0xFF（不透明黑），**不是彩色内容**。写回修复让 alpha 正确了，但 UI 内容仍是黑。
- 启动帧有彩色（`px0=ff00ff00` 绿、`pxmid=ffffffff` 白）——那是 UEFI 画的 logo，非我们的 GPU。
- CA 把 UI 渲染进 10-bit 目标（c0=550/554）和 BGRA（c0=80）共 69 个 pass、623 draws，全 ok=1；三个显示表面（id=1 10-bit、id=2/3 '&BGA'）都是渲染目标，但写回内容为黑/零。
- **结论**：渲染/写回机制已通（alpha、不透明、进扫描缓冲），但**CA 渲染出的 UI 内容是黑的**——问题在层内容/合成（10-bit 中间纹理的采样/混合，或层本身透明）。
- 下一步：用插件的 dump 框架（`mali-dump-image`/`mali-dump-map`）dump 一个合成 pass 的实际渲染颜色，定位为何是黑（采样源空？混合错？10-bit 目标读取问题？）。

### 🎥 相机复核（2026-12-10，Iriun Webcam，重要更正）

用 Iriun Webcam 实际拍屏幕（`ffmpeg -f dshow -i video="Iriun Webcam"`）：
- 启动早期：彩色条纹 + 内核日志文字（UEFI/内核画的自检画面）。
- 进入 iOS 阶段后：**蓝紫渐变背景，RGB≈(69,67,110)，明显非黑**，静态（相机帧哈希微变=噪声，内容稳定）。
- **更正 dscan 结论**：屏幕**不是全黑**，显示蓝紫渐变。dscan 读到 ff000000 是采到了错误的/非活动的扫描缓冲（或时序错位），不可全信。
- 含义：**显示链路真的在输出渲染画面**（渐变），但缺 UI 元素（锁屏时钟/图标）——即 CA 渲染出了背景层，但没有前景层内容。
- 工具：`ffmpeg -f dshow -i video="Iriun Webcam" -frames:v 1 out.png`，可周期性抓帧看屏幕。

### diag604（相机 + 遥测对齐）

- **显示链路确认在工作**：`lfp c=0 pid=54 pc=4 rg=322 pg=322 rf=2`（retired/presented generation=322）——之前全 0，现在显示驱动**真的在呈现帧**；`dswap acc=36 xfer=36 copy=36`。
- 相机拍 Android 待机=RGB(9,10,11) 近黑，拍 iPadOS=RGB(69,67,110) 蓝紫——**相机可信，iPadOS 确实显示蓝紫渐变**。
- `dscan` 读 `v=fffffff89a998000` 全黑（dark=32768），与相机矛盾 → **dscan 采样的缓冲不是实际扫描/呈现的那个**，不可作为"是否黑屏"的依据。相机是真相。
- 写回采样 `wb #1` 见过彩色源（200×320 ARGB 表面 `d806037f`，S=D 一致）；主表面 1600×2560（fmt w4s8/&BGA）写回后仍黑。
- 604 渲染量：c44/d44、R149、D954 draws，c0 目标 41 个 BGRA8（c0=80）+ 2 个 10-bit（c0=554）。
- **当前精确问题**：显示链路正常输出（蓝紫渐变背景，322 帧呈现），但**缺 UI 前景元素**（锁屏时钟/图标/桌面）——CA 渲染的内容没有合成出完整 UI，或前景层为空。

### 下一步（相机为主验证）

1. 用相机**全程录像**一个渲染充分的会话（设备稳定运行 10+ 分钟），看蓝紫渐变之外是否出现锁屏/桌面元素。
2. 若只有渐变：查 CA 前景层为何空——dump 主显示表面完整内容 vs 相机画面，对齐"渲染的"和"显示的"。
3. `dscan` 需改为采样实际呈现的扫描缓冲地址（从显示驱动 lfp/bootMapping 取），或弃用、以相机为准。

### diag604 相机全程观察（2026-12-10 13:44-13:51，b 槽）

- **重要更正（用户指正）**：相机拍的"蓝紫渐变"是 **Iriun 摄像头低光噪点/偏色**，不是屏幕真实内容。**屏幕是纯黑背光**。dscan 的 `ff000000`/`dark=32768` 才是对的，dscan 可信。
- 相机只能确认：启动早期有彩条/文字（那是亮画面，相机能拍到）；进入 iOS 后屏幕全黑，相机只拍到低光噪声。
- 渲染目标几乎全 **c0=80（BGRA8）**；41 个 BGRA8 pass + 少量 10-bit。
- 写回采样：**1600×2560 主表面源全黑**（wb #0/#2/#6/#7 的 S=00000000 或 ff000000）；**仅 200×320 小表面（id=11）有彩色**（`d806037f`，写回正确）。
- **最终判断**：渲染+写回机制在小表面正常；**全屏主表面的合成输出黑**——CA 的 954 draws 渲染了内容，但全屏合成 pass 结果黑（或主表面被清屏 pass 覆盖 / 主表面纹理是 view 未接对 buffer / 合成采样失败）。
- 下一步定位：插件 dump 主表面（1600×2560）在一次完整帧后的真实内容（已加全图 nz 统计 wb 采样），判断"渲染的就是黑"还是"写回丢失"。
- **经验**：不要用 Iriun 相机判断"是否黑屏"（低光噪点误判）；以 dscan 内核采样（物理读扫描缓冲）为准。相机只在画面足够亮时可用。

### diag605 全图 nz 统计（决定性）

`wb #N fmt=... WxH nz=/ rgb= mid=`（nz=非零 word，rgb=有 RGB 通道的 word）：
- **1600×2560 主表面**（'&w4a' / '&BGA'）：**nz=0/66065 rgb=0 mid=00000000 —— 全零/全黑**
- **900×150 表面**：nz=21525/67500 **rgb=21525 —— 有彩色**
- **200×320 表面**：nz=32000/64000 **rgb=32000 mid=d806037f —— 有彩色**
- **结论**：渲染+写回机制**在小目标上完全正常**（产出真实彩色）；**全屏主表面渲染/写回结果是黑**。这不是写回 bug，是**全屏合成 pass 输出黑**。
- CA 用大量 **10-bit 渲染目标**：c0=550(11)、552(2)、554(7)=20 个 10-bit，c0=80=43 个 BGRA。`Pw30r*`（UI 元素如 apply_apl_dimming/luma_boost/p3_clamp）用 c0=554。
- **最可能根因**：全屏合成 pass 采样各层（10-bit 纹理 c0=550/554）得到黑 → 合成黑。需验证 10-bit 纹理采样/写入在我们设备上是否正确。
- 下一步：dump 一个 c0=554 渲染目标（10-bit 中间纹理）的实际内容，确认 10-bit 目标渲染是否黑；若黑，则 panvk 的 A2B10G10R10 渲染/采样有问题（或 fc 钳位相关）。

### 🎯 diag607 黑屏根因：GPU VA 空间耗尽（决定性）

- 发现多个进程各自渲染：`[AegirPoster]`（calliope 动态壁纸，1650 draws）、`[KaleidoscopePoster]`（41 pass）、backboardd（合成）。
- `[AegirPoster] first problem: surface import refused: buffer: OutOfMemory(Device)` ×181。
- 内核日志：`d2bo va fail bytes=20971520/33554432 used=253892` —— **VA 分配失败**；`md bo fail kr=e00002bd`(kIOReturnNoResources)。
- **used=253892 / kPages=253952（992MB 上限，仅剩 60 页）—— 1 GiB GPU VA 被耗尽**。
- 根因：多个 32 MiB 的 10-bit 扩展表面（'&w4a' 8B/px=32MB、'&BGA' 16MB）由 backboardd + AegirPoster + KaleidoscopePoster 共同分配，1 GiB 窗口用满；backboardd 自己的合成表面分配失败 → 渲染到黑。
- **这是黑屏的真正根因**（不是格式、不是写回、不是 10-bit 渲染）。
- **修复**：MaliAs 从 496 窗口（1 GiB，单 L2 表 512 项封顶）扩到 **1023 窗口（≈2 GiB，两个 L2 表）**；kL3Base 0x3000→0x4000 腾出第二个 L2 表；init 用 l1[l1i]/l1[l1i+1] 挂 L2a/L2b，窗口按 flat=l2i+w 选表。构建中（kbuildC）。

### diag608-611：VA 修复后仍黑，找到格式/布局关键

- **diag608（2 GiB VA）**：`d2bo va fail`/`OutOfMemory` **= 0**，VA 耗尽问题彻底解决（used 21264 页，远低于上限）；0 崩溃。但主表面仍黑。
- **diag609（写回前 dcache invalidate）**：主表面仍全零 → **不是 CPU 缓存问题**，buffer 里真是零。
- **diag610（8B/px 表面不窄化，保持 552）**：`texfmt=552` 生效、管线 ok（panvk 竟接受 552 建管线）；但主表面仍零。
- **diag611（不窄化 + row 修正）**：**关键发现**——
  - 渲染管线 `setRenderPipelineState` 被拒：`Invalid(... AttachmentFormat(Color(0)))`，5 个 commit 失败——**panvk 确实不支持 552/10-bit 作为 color attachment**（不窄化是错误方向，已回退）。
  - **但** `wb #2 fmt=77333072('w4s8') 1600x2560 rgb=23783` —— **一个 4B/px 的 1600×2560 主表面渲染出了真实彩色内容（23783 个彩色像素）！** 今晚第一次在全屏主表面看到彩色。
- **核心区分**：
  - `'&w4a'(26773461)` 8B/px 表面（显示驱动要的那个）：**渲染/写回全零**。
  - `'w4s8'(77333072)` 4B/px 表面：**有彩色内容**。
- **当前精确问题**：CA 渲染进 4B/px 表面能出内容，但**显示驱动要的显示表面是 8B/px '&w4a'，CA 渲染进它全零**。需搞清 '&w4a' 8B/px 的像素布局，让 CA 正确渲染进它（或让显示驱动接受 4B/px 表面 / 做 4B↔8B 转换）。
- **下一步**：dump 一个被 CA 部分写入的 '&w4a' 表面原始字节（确认 8B/px 布局），以及 'w4s8' 有内容表面的原始字节对照。

### diag612（恢复窄化 + 布局诊断）

- '&w4a'(8B/px) 和 '&BGA'(4B/px) 主表面：**first=无（全零）**。
- 'w4s8'(4B/px) 1600×2560：nz=33033 但 rgb=0（只有 alpha 不透明黑）。
- **200×320 小表面：first=0:d806037f，rgb=32000 有彩色**（但 612 这次会话无小表面渲染目标，是别的路径）。
- 612 渲染：c28/0（全成功）、D527 draws、67 pass ok、VA fail=0、0 崩溃。
- **结论修正**：恢复窄化后，**所有 1600×2560 全屏主表面都是黑/零**（4B/8B 都一样）；只有小表面（200×320）有彩色。**不是格式/布局问题，是全屏渲染本身**——527 draws 成功但输出黑，最可能是**全屏合成 pass 采样各层纹理得到黑**（小表面直接画几何不采样层，所以正常）。
- 今晚净进展：崩溃全消（SIGILL/SIGABRT）、写回根因修复（importBuffer）、VA 耗尽修复（1→2 GiB）、排除 cache/格式/窄化；**精确收敛到"全屏合成采样层黑"**。
- **下一步**：验证全屏合成 pass 的采样源——dump 它采样的层纹理内容（是否黑），或确认 GPU 纹理↔buffer 共享内存对大表面是否成立。

### 官方文档调研（UniXNU/LLM-Docs，2026-12-10）

读了 `porting/gpu`、`m2v/GPU_ARCHITECTURE_AND_ROADMAP.md`、`m2v/GPU_DEVELOPMENT_GUIDE.md`（Adreno/Turnip 栈，我们是 Mali/PanVK，但机制可参考）：
- **C2 `CAMetalLayer` 三帧卡死**（macOS 专有）：`collectCompletionReports` 未写 presented 时间 → CAImageQueue 槽位不回收 → 3-6 帧卡死。**但上游 iOS 分支的 `collectCompletionReports` 与我们完全一致（`count=0; kIOReturnUnsupported`）→ 这是 macOS 专有修复，iOS 不适用，已排除为我们的黑屏原因。**
- **`OverSeedState` 跨进程 GPU 写同步**（P0-B1）：跨进程 GPU 写同一 IOSurface 不递增 `IOSurfaceGetSeed()`，走 `Form::Copied` 的导入纹理须同时核对 seed 与 gpu_gen，否则**定格第一帧**。我们完全没有此机制——**这是"画面定格黑/第一帧"的强候选**（backboardd 采样其他进程渲染的 surface，CPU 侧看不到 GPU 写）。
- `m2v-surface-use-cmdbuf`：surface 使用计数生命周期从纹理收紧到 command buffer。
- `m2v` 8 GiB 内存治理（`m2v-trim-reserves`/`tu-bo-cache-trim`）——我们 VA 已扩 2 GiB，可参考 BO 复用。
- 经验：`sheng` 禁止 flash UFS（仅 RAM fastboot boot + 只读 dd），我们用 vendor_boot_b 刷 b 槽，a 槽 Android 不动。

**呈现/drawable 层完全缺失**，不是格式转换问题：
- CA 在我们的 Metal 设备上渲染中间层内容（PBGRA pass 成功、623 draw），结果写进 import 的中间 IOSurface。
- 但**最终显示合成不在我们设备上**：插件没有 `CAMetalDrawable`/`nextDrawable` 实现，`presentDrawable` 从未被调用。
- 那个 10-bit 显示表面（被显示驱动拒绝、面板黑的表面）**整场为空**——CA 从没把合成结果写进去。
- 之前追的"格式转换"是误区：即使转换格式，表面本来就是空的。

### 下一步方向（架构补全）

1. **实现 CAMetalLayer drawable / nextDrawable / presentDrawable**：让 CA 的显示合成走我们的设备，把合成结果写进显示 surface（并做 8-bit↔10-bit 转换）。这是"呈现"层的核心缺口（HANDOVER 旧文已列 "Not yet implemented: drawables/presentation"）。
2. 先确认 CA 的显示合成路径：它现在把层内容渲染到哪个中间 surface、期望怎样被合成到显示。可能需要看 CA 的 render server 协议（IOMFB swap 请求里的 surface 来源）。
3. 参考 HackiOS 的 `metal=1`/drawable 实现（同栈已出画面）。

### ⚠️ 设备失联事件（2026-12-10 00:44 起，待手动恢复）

- diag590 刷入后设备 USB 层完全无枚举（Windows 只见摄像头/打印机）。可能 diag590 的 dsurf 物理映射有问题，或该轮复位偶发失败，或停在无 USB 的 bootloader。
- **需手动**：长按电源键 15s 强制重启 → 回 Android(a 槽)。恢复后 dsurf 已回退到安全版（仅 offset 0），直接重建内核 → diag591 继续。

### 当前确切状态（黑屏最后一环）

- GPU 渲染**全部成功**：CA 的 `Pb3a8Xm_*`、`PBGRA*` 管线 `ok=1`（diag587：64 条管线成功、0 崩溃、存活 15 分钟），`c0=80/550`（已窄化为 BGRA8 渲染目标）。
- **问题在呈现**：CA 的 display/drawable IOSurface 是 10-bit（'x3s8' 单平面 8B/px，或 'b3a8' 两平面 5B/px），而插件渲染的是 BGRA8（4B/px）。显示驱动拒收 10-bit 表面；接受的少数 '&BGA' 是空帧（nz=0）。
- **根因链**：CA 在 bundle 加载**之前**就查询 MobileGestalt 的 deep-colour 能力（`pref bits 0xc`），据此决定 display surface 为 10-bit 并缓存；之后清 display flags（diag585/586）、interpose `MGCopyAnswer`（diag587）都无法改变——该键不再被调用。

### 下一步三条路径（需权衡）

| 路径 | 做法 | 优点 | 缺点 |
|---|---|---|---|
| A. 显示驱动支持 x3s8 | 拷贝路径按 8B/px 读、取高位转 BGRA | 用户态+驱动内，不动 CA | 需先确认 10-bit 像素编码（dump 样本）；b3a8 两平面也要处理 |
| B. 内核 display 返回 8-bit 格式 | patch 显示 archive，覆写原始 IOMFBDisplay 的 `framebuffer_pixel_format` 返回 8-bit | 从源头让 CA 用 BGRA，最干净 | 需定位原始方法地址并改绑定；改动内核，风险较高 |
| C. panvk 支持 10-bit attachment | `VK_NV_linear_color_attachment` + A2B10G10R10 | 让渲染直接产 10-bit | 工程量最大，Mesa 侧改动 |

推荐先 A（可先 dump x3s8 一个像素确定编码），若转换不可行再 B。

**构建注意**：`./unixnu kernel … | tail` 会吞掉失败状态；必须 `> log 2>&1; echo rc=$?` 并 `grep error:`。mk 脚本不校验 kernel.macho 新鲜度——构建失败时会把旧内核打进包（diag581 即此）。

### v9 作业头/载荷布局（Mesa `v9_pack.h`，用于解读 d2cj/d2cp 转储）

- `mali_job_header_packed`（0x00–0x1f）：word0 异常状态（完成时硬件写 1）、word4(0x10) 类型位 [7:1]、**next 指针在 0x18/0x1c**（不是 0x30！）。
- `MALLOC_VERTEX_JOB`（ty=11，长 0x180，对齐 128）：
  PRIMITIVE@0x20 · INSTANCE_COUNT@0x30 · ALLOCATION@0x34 · TILER@0x38(8B，仅 address) ·
  **0x40–0x67 是结构体显式 padding（硬件忽略，转储里的 0xffff… 不是故障源）** ·
  SCISSOR@0x68 · PRIMITIVE_SIZE@0x70 · INDICES@0x78 · DRAW@0x80(0x80B) ·
  POSITION(shader env)@0x100 · VARYING(shader env)@0x140。
- 已知故障样本：581/582 的 slot1 job fault（raw=0x20000），链头均为 ty=11，`d2mmu st=0`（无 MMU fault），
  载荷 0x100/0x140 段当时未采集；583 起采集全部 0x180。
- 577 的故障是另一型：MMU fault（st=0x50003c1，fa=0x0f0325f40，超出 VA 窗口）。
- 内核 `chainStatus`/`d2cj` 原先按 0x30 读 next（错，会误报 next 为垃圾）；583 起改 0x18，并按 BO 剩余长度限界。

剩余崩溃的共同特征（562/554/553）：
- 退出信号 st=4（SIGILL），个别时候 st=6/9；
- 崩溃前最后一条日志是**渲染管线创建**的键转储，含
  `fc_extended_range:53:01`、`fc_framebuffer_fetch:53:01`，`c0=550/554`（CA 的 10-bit 表面）；
- 崩溃前一刻正在编译 `fixed_frag_lph_cpf`（QuartzCore uber shader 的运行时特化）；
- `binary archive refused: QuartzCore/default.metallib (InvalidFile)` 同时出现——
  CA 请求的管线库被 m2v 拒收，只能走运行时特化路径。

---

## 4. 已排除 / 已定位

- **不是** GPU 提交错误（fence 递增、0 FAIL）。
- **不是** host 导入本身（拷贝模式下仍崩）。
- **不是** 内存不足/VA 不足（导入 0 失败，prep 0 失败）。
- **不是** 槽位/`JS_CONFIG`/TLB/并发（这些修好后错误消失）。
- **是**用户态渲染器/CA 与 m2v 在 10-bit/EDR + framebuffer-fetch + uber shader 特化路径上的问题。
- 取证受限：klog（带锁/无锁，信号处理器内）无输出；`/dev/console`、stderr 管道均不可用
  （后者会卡死渲染线程）；自检 SIGILL 都不产生日志 → SIGILL 可能经 Mach 异常端口投递，
  或 CA 的处理器覆盖了我们的 sigaction。

---

## 5. 推荐下一步（按优先级）

1. **CA 管线库/变体（最可复制 HackiOS 的做法）**
   - 参考 `oosexgang/hakios-xnu-kernel` 的 `tools/ca-metallib.py` 与
     `tools/m2v/adrenometal-ios16.patch`：从 QuartzCore 的 `default.pipelinelib` 取预特化 uber 变体，
     合成 m2v 可加载的 `default.metallib`；前端加 `native_bridge_metal_variant_hook`，
     在 `newRenderPipelineStateWithDescriptor` 中对 `fixed_*` 函数按管线 label 选变体。
   - 我们的 iPadOS 17.7.11 的 `QuartzCore/default.metallib`（universal，含 air64 slice）已提取在
     `QuartzCore-default.metallib`、`qc-air-slice.mtlb`（本地提取，未入库）；其中包含
     `fixed_vert_lph_gen/spc`、`fixed_frag_lph_cpf/cph` 四个 uber shader。
2. **线性颜色附件**：评估 panvk v9 支持 `VK_NV_linear_color_attachment`，或让 m2v 对全线性 pass 走线性附件，
   绕开“tiled image + compute merge”与 10-bit 中间表面（日志中的 16×16、49×2 compute 合并作业即此路径）。
3. **取证替代方案**（若还继续深挖 crash）：
   - 用 LLDB/串口抓取（当前 UniXNU 没有可用通道）；
   - 在 m2v 的 Rust 侧从 pipeline 创建处加日志（Rust 侧 panic 可能是 `ud2`，但自检说明信号通道不可用）；
   - 让 backboardd 单进程跑 Metal（HackiOS 默认 `metal=1` 只给窗口服务器），减少并发变量。
4. **保持可用性**：a 槽 Android 永远不动；diag 只刷 b；每轮复位后先回 Android 推 addon 再刷 b。

---

## 6. 构建 / 刷机 / 看护（本轮使用的路径）

- 内核：`在 UniXNU 主仓 ./unixnu kernel -D <本板仓库> -j 16 --skip-setup`
- ICD：`bash build-v9.sh`（在 ICD 工作目录）（dylib 输出在该构建目录下）
- 插件：`bash build-plugin19.sh`，产物需手动拷到
  `.../UniXNU-tb365fc-work/gpu/out/NativeMaliMetal.bundle/NativeMaliMetal`
- 打包：`mk539.sh` 谱系（`mk566.sh` 为当前恢复版）；刷机：`run-diag.sh <N>`（只刷 vendor_boot_b，先 bootctl b）；
  看护：`cycleNNN.sh`（等 fastboot → 回 a 槽 Android → 拉 sheng 日志窗口 LBA 2613248/8192 块）。
- 设备当前：a=Android；b=diag566（恢复版：拷贝式表面、XR 窄化全局、无 host 扩展、无 stderr 转发）。

---

## 7. 参考项目（仅参考，不直接移植）

- **HackiOS**（oosexgang/hakios-xnu-kernel）：同栈（metal2vulkan+Turnip+自研 GPU 驱动），窗口服务器已出画面；
  `docs/reference/metal.md` 的 CA 管线库/变体、host 表面导入、线性附件、测量参数最有价值。
- **ios-topaz**（MakrSas）及 ios-spes/ios-sapphire/ios-sweet：同族移植（Adreno/Redmi）。
- **hackios-shiba-lab**（Pixel 8, Mali-G715）：Mali 侧 metallib→SPIR-V 工具链，Mali CSF 驱动仍在路线图。

---

## 8. 2026-12-14 GitHub 深挖（两个决定性参考项目）

### 8.1 iDroid（tiann/iDroid）—— 同栈、跑真实 iOS 用户态

- 已本地克隆：`E:\workspace\tmp\iDroid-ref`。它与我们**同一套 metal2vulkan 上游**（`sources.lock`:
  steelbrain/metal2vulkan），但用**自研用户态 ikernel** 替换 XNU，把未修改的 iOS/iPadOS 用户态
  （launchd、backboardd、SpringBoard）跑在 Android 上。故其显示/vsync 语义必然与 backboardd 兼容，
  是我们最权威的"backboardd 到底要什么"的参照。
- **关键结论一（推翻旧假设）**：现代 backboardd/QuartzCore **不靠 vsync client 队列**做帧节奏，
  而靠 **swap 共享事件**。`kernel/iokit.cpp` selector 5 `SwapEnd` 带一个 ≥0x2d0 字节状态：
  swap id + 4 层 IOSurface id 在 `0x98`；wait 事件值 `0x50+8*slot`、signal 事件值 `0x78+8*slot`、
  wait 端口 `0x2a8+4*slot`、signal 端口 `0x2bc+4*slot`（5 slot）。注释原文：
  "measured: its third frame waits for the first surface's event to reach the value its first swap
  named"。⇒ 我们 diag756/757 观察到 `vsyncWanted()=0`（+5592 队列空）**很可能本来就是正常的**，
  不是根因；真正要保证的是**display 扫出后 signal swap 的 signal 事件**（"a phone's framebuffer
  driver does both in the kernel"）。我们是**真实 XNU + 真实 IOMobileFramebufferLegacy family**，
  `completeCurrentSwap()`(slot 295) 是 family 二进制实现——需确认它是否 signal 了这些事件。
- **关键结论二（症状同源）**：iDroid KNOWN-ISSUES 记录 PowerVR/Mali 上"camera image pipeline 的
  compute kernel 让驱动 fault → 一旦 fault 显示停止呈现、backboardd 中止"（补丁 0026）。我们 diag757
  `d2sub fail pid=56 raw=10000 jsst=5`（backboardd 的 slot0 fragment 作业 fault）与此同源。
- **关键结论三（YCbCr 500 两平面）**：iDroid 补丁 **0025** 把 `YCBCR8_420_2P`(500) 按
  `[R8Unorm, RG8Unorm]` 两平面处理——**正是我们壁纸 `J120.HEIC '420f' fmt=500`**。补丁 **0042**
  修 YCbCr 整数转换绿通道符号 bug（Adreno 830）。补丁 **0036** 给"渲染到 RGB8_420_2P"用**私有
  RGBA32Float 镜像 + pass 前后 load/store**——与 diag753（render pass 清青色能显示、compute
  imageStore 黑）完全吻合，是绕过 v9 compute-write 缺陷的**已验证替代路线**。
- **版本差距（战略级）**：我们 fork 是 SEMANTICS 1698 / RUNTIME 1211；iDroid 已到 **2435 / 2603**，
  落后约 700 个语义版本、44 个上游补丁，覆盖 YCbCr-2P/render-into-2P/volatile-image-memory-model/
  null-descriptor 等**全部命中我们的卡点域**。

### 8.2 FourFectVK / panvk-g99-jm（Noysz）—— 同款 Mali-G57 MC2 / v9 / JM

- 已本地克隆：`E:\workspace\tmp\panvk-g99-jm-ref`。**完全同硬件**（Mali-G57 MC2, Valhall v9,
  Job Manager），基于 Mesa PanVK。76 个 v9 功能补丁 + 验证证据。直接命中的：
  - **0075** null combined-image-sampler 描述符写错子描述符（robustness2 nullDescriptor）——
    对应 iDroid #103/#541（无 `VK_EXT_robustness2::nullDescriptor` 时需 guarded 访问）。
  - **0076/0077** fault-report / fault-pointer-audit——正好对应我们的 `d2sub fail` 诊断。
  - **0071** v9 texel-buffer OOB（RBA2）；**0073/0074** pool BO cache / JM shared batch scratch。
- 我们的 mesa-patches 只有 12 个（全是 Darwin/host 相关），基线是 **AOSP Mesa 26.1-devel**（上游
  已含 v9 JM）。Noysz 补丁针对更早的 upstream rebase（52a7497a），不能整包移植，但**思路与具体
  改动可直接借鉴**（尤其 0075 描述符、0076 fault 报告）。

### 8.3 diag750-757 横向对比（合并 iDroid 发现后的新判断）

| diag | 手段 | display surface `wb id=9` | `gop frame nz` | d2sub fail |
| --- | --- | --- | --- | --- |
| 750 | Rgba32f convert | 全黑 `nz=0` | 0 | 3 |
| 751 | linear storage | 黑(mid=ff000000, rgb=0) | 0 | 2 |
| 752 | transfer-clear 红 | 黑(mid=ff000000, rgb=0) | 0 | 2 |
| 753 | clear 青(=2) | **全青 `nz=66065 rgb=66065 mid=ff00ffff`** | **0** | 2 |

- **决定性**：diag753 青色确实写进了合成器输出面（`wb id=9` 全青），但 `gop frame`（GPU blit 从
  同一地址 0x106c00000 读）仍是 `nz=0`。⇒ 断点不止"compute 写 storage image"一处，**GOP blit
  读取 surface 也是黑**。两种可能：(a) 合成面 `id=9` 与 gop offer 的 `swap.address` 不是同一
  物理内存；(b) GPU blit 从该 surface 读时 cache/映射不一致（surfaceWriteBack 用 CPU getBytes 看到
  青，blit 用 GPU 读看不到）。**下一步先确认 id=9 与 swap.address 的物理地址是否一致**，再定
  blit 同步/映射问题。
- `d2sub fail` 在 750-757 **全部出现**（2-3 次），是 backboardd 壁纸解码（ImageIO J120.HEIC）的
  fragment 作业 fault，与"是否出青"不相关，但可能是"合成器状态异常/画面空"的诱因，需单列排查。

### 8.4 Noysz panvk-g99-jm 的 job-status 语义纠正（同硬件 G57/v9/JM，2026-12-14 核对）

读了 Noysz 的 `docs/raw-jm-progress.md`、`docs/historical-superseded.md`、`docs/porting-log.md`，
纠正三个我们此前的误读，**全部影响对 diag753/757 日志的判断**：

1. **`exception_status`/job header word0 编码**（r54p1 UAPI `mali_base_jm_kernel.h`）：
   `0x00`=未开始，`0x01`=DONE(成功)，`0x03`=STOPPED，`0x04`=TERMINATED，`0x08`=ACTIVE，
   **`>=0x40`=真 fault**（`RANGE_HW_FAULT_OR_SW_ERROR_START=0x40`）。**"非零=错误"是错的**。
   用此规则解码我们 diag753：
   - `d2r slot=1 ty=11 raw=2 st1=5 ch=1` → MALLOC_VERTEX(ty=11) DONE，`ch=1`=成功 ✅
   - `d2sub ok raw=1 jsst=5` → fragment 链 raw=1(doneBit)=DONE ✅
   - `d2sub fail pid=56 raw=10000 jsst=5 st0=5 st1=5 ch=5b` → `raw` bit16=slot0 faultBit；
     **`ch=5b >= 0x40` = 真 fault** ❌ ⇒ **backboardd(pid56) 壁纸(J120.HEIC)的 fragment 作业确是真
     GPU fault**，不是误报。`jsst=5`(JS_STATUS 寄存器) 是另一码事（`0x5` 不在异常表，raw doneBit 已置）。
   - ⇒ 黑屏的深层诱因之一：**合成采样的壁纸纹理，其自身的 fragment 作业 fault → 产出垃圾/黑 →
     合成输出黑**。这与"是否出青"(diag753 是绕过 compute 的 clear 控制实验)不矛盾。
2. **`d2hp pre/post heap 全零` 不是 bug**：tiler heap 是 GPU 私有、`ALLOC_ON_FAULT`，CPU 读全零是
   **正常**的；Noysz 证明同样的"UNREADABLE/全零"在成功渲染的 run 里也出现。**不要再追这条**。
   （diag753 `d2hp heap 00000000` 全是假线索，与 Noysz historical-superseded #1 完全一致。）
3. **v9 的静默丢几何**：Noysz 记录 v9 上 tiler 从 heap 分配 vertex packet，若 position shader 退化/NaN
   则被静默剔除、**不报 fault**。我们若见"作业 DONE 但画面空"，除 fault 外还要查 VS position 产出。
   其 `type=11`(MALLOC_VERTEX)/`type=9`(FRAGMENT) 与我们 `d2cj ty=9`/`d2r ty=11` 对得上。

**对 diag758 的意义**：d8swap 仍要看（surface 身份 + swap 是否带共享事件），但**真 fault（ch=5b）是
更硬的根因线**——壁纸 fragment 作业在 v9 上 fault，需查该作业的 DCD/descriptor/资源绑定为何触发
`>=0x40` 的硬件错误（可能对应 PanVK 描述符 0075 null-slot、texel-buffer OOB 0071 等）。

### 8.5 diag758 结果（2026-12-14，决定性地收窄）

- **`dswap sub=3 acc=3 rej=0 rs=0 xfer=0`**：3 个 swap 被 validateSwap 接受，但 **transfer 路径 0 次**。
  ⇒ `kickOnce` 在 frame 1 之后**再也不进入可转移状态**（transferred 卡住）。这是面板黑的直接原因。
- **`gop: 1 frames`**（整机只 1 帧）+ **`d8swap` 只出现 1 次**：确证 kickOnce 通过门控只跑了 1 次。
- **GPU wait 19.7ms**（diag753 曾 325ms）：325ms 是偶发异常，不是核心；blit 本身 20ms 能完成。
- **`d8w` 无 iDroid 式共享事件**：swap 请求 0x40..0x2e0 的非零字只有 `58/1a8:64000`(尺寸)、
  `5c/1ac:a0000`、`214:1 228:101`(layer 使能位)、`2d0/2d8:时间戳`。**没有** iDroid 布局的
  0x50/0x78(事件值)、0x2a8/0x2bc(事件端口)。⇒ **真实 IOMFB family 不用 swap 共享事件做帧节奏**
  （那是 iDroid 自研 shim 的做法），**iDroid 的 signal-swap-event 路线对我们不适用**。
- **`d2sub fail ch=48/5b`**（≥0x40 真 fault）依旧，是 backboardd 壁纸 fragment 作业。
- **下一步 diag759**：加 `d8ent`（kickOnce 入口的 transferred/gate 状态）+ `d8fin`（finishGpuSwap
  的 gpuRequest/retired/transferred 状态），定位"frame 1 后 transferred 为何不清"。若 d8fin 显示
  finishGpuSwap 正常清 transferred 但 kickOnce 仍不进 → 是 `kickSwapQueue` 的 rekick/transferred
  竞态；若 d8fin 根本没打印 → completeSwap→gpuComplete 回调没到。

### 8.6 diag759 结果 + diag760 修复（2026-12-14，根因锁定）

- **d8ent**：`n=1 xfer=0 val=1`（frame 1 正常）；`n=2/3 xfer=1 val=1`（frame 2/3：transferred 卡住，
  pending swap 有效）。**`d8fin` 0 条**（`finishGpuSwap` 从未被调用）。
- 排查 ABI：插件 `mali_gop_in{op,status,arg}` → Mali `gopCall` COMPLETE 正确构造
  `{sequence=in.arg,status,reserved}` → 内核 `NGPComplete{sequence,status,reserved}` 布局一致，
  sequence 往返正确。⇒ **不是 ABI 错位**。
- **根因（diag760 修复）**：`gpuComplete`（display 驱动，被 `completeSwap` 在 Mali user-client 线程调用）
  把**栈上的 `args`** 传给 `IOWorkLoop::runAction`。work loop 异步执行 action 时栈指针已失效 →
  `finishGpuSwap` 从未运行（d8fin 0 条）→ `transferred` 永远 true → frame 2/3 永不转移
  （`dswap xfer=0`、`gop: 1 frames`）。**修复**：args 改堆分配（`new Args`），action 内 `delete`，
  并检查 `runAction` 返回值失败时同步回退。加 `d8gc` 探针（gpuComplete 入口）。
- 待 diag760 验证：若 `d8fin` 出现 + `dswap xfer>0` + `gop frames>1` → 转移恢复；之后才轮到
  "GOP 读到的帧是否非黑"（壁纸 fault ch=48/5b + convert 写 storage image 的问题）。
- **注意**：`gpuComplete` 修复若成立，是**第一个真正让多帧流转起来的修复**——此前所有 diag 都只过 1 帧。

### 8.7 diag760 结果 + diag761（2026-12-14，推翻悬空假设）

- **diag760**（`new Args` 堆分配 + d8gc）：**`d8gc` 0 条、`d8fin` 0 条**，仍 `dswap xfer=0`、
  `gop: 1 frames`。⇒ **`gpuComplete` 根本没被调用**——不是 runAction 悬空问题，而是更上游：
  `completeSwap` 没走到 `native_legacy_gpu_complete`。
- 插件侧 `gop: 1 frames ... complete 50us` 证明插件**确实调了** `k.call(MALI_GOP, COMPLETE)`。
  ⇒ 内核 `gopCall`→`handoffCall(3)`→`completeSwap` 在某处早退：要么 `completeSwap` 守卫
  （`!swap.offered || !swap.delivered || swap.sequence!=sequence`）失败，要么 `gHandoff/online` 检查
  失败（但 waitSwap 成功说明它们 OK）。**最可能 sequence 不匹配**。
- 另一异常：diag760 `copy+wait 333865us`（334ms，diag753 曾 325ms，758/759 曾 20ms）——blit 的
  `waitUntilCompleted` 偶发 300ms+，可能与壁纸 fault 同源，但非"只 1 帧"的直接原因（第 1 帧完成了）。
- **diag761**：在 `completeSwap` 入口加 `d8cs` 探针（打印传入 seq、kernseq、offered/delivered、
  match、status），直接看守卫为何失败。gpuComplete args 仍用 IOMalloc（内核无普通 struct 的全局
  operator new，`new Args` 有链接/panic 风险，已改 IOMalloc/IOFree）。
- **diag761 结果**：`d8cs` 0 条、`d8gc`/`d8fin` 0 条 → **`completeSwap` 根本没被调用**，但插件侧
  `complete 38us` 说明 `k.call(MALI_GOP, COMPLETE)` 执行了。⇒ 断点在 MALI_GOP selector 14 的
  **IOExternalMethodDispatch 闸门**，早于 sGop。

### 8.8 根因锁定（diag762，铁证）+ 修复

- **`package/NativeMali.cpp`** 的 `kMaliExtra[]` 里 MALI_GOP(selector 14) 的
  `checkStructureOutputSize = sizeof(MaliGopOut)`(=48)。而插件 COMPLETE 调用
  `k.call(conn, MALI_GOP, &in, sizeof in, nullptr, nullptr)` → structureOutputSize=**0**。
- XNU `IOUserClient::externalMethod`（iokit/Kernel/IOUserClient.cpp:6484）：
  `count = dispatch->checkStructureOutputSize; if (count != kIOUCVariableStructureSize && count != structureOutputSize) return kIOReturnBadArgument;`
  → `48 != 0` → **直接返回 kIOReturnBadArgument，sGop 根本不执行**。
- ⇒ MODE(0)/WAIT(2) 传了 48 字节 out buffer（`mali_gop_out`），通过；**COMPLETE(3) 不传 out，被拒**。
  这就是 frame 1 之后 `completeSwap` 从未被调用、`transferred` 永卡、`gop: 1 frames` 的确切原因。
- **修复**：`kMaliExtra[]` 的 MALI_GOP `checkStructureOutputSize` 改为 `kIOUCVariableStructureSize`，
  由 `sGop` 内部按 op 各自检查输出大小（它已对 MODE/WAIT 检查 `structureOutputSize < sizeof(...)`）。
- **验证（diag762 重建）**：预期 `d8sgop`(op3 到达)→`d8cs`(completeSwap)→`d8gc`→`d8fin`→
  `transferred` 清 → `dswap xfer>0` → **`gop frames>1`（首次多帧流转）**。这是本项目首次可能突破
  "只过 1 帧"的墙。

### 8.9 ★ 重大突破（diag762 验证通过，2026-12-14）：多帧流转打通

- **`d8fin`/`d8gc` 各 12+ 条**（`st=0 rq=1 retired=1 xfer=1`）：completeSwap→gpuComplete→
  finishGpuSwap 全链正常运行，`transferred` 每帧正确清除。
- **`gop: 16 frames`**（此前所有 diag 永远只有 **1** 帧）、`dswap sub=15 acc=15 xfer=15`
  （此前 xfer=0）。**dispatch 修复是本项目第一个真正突破"只过 1 帧"的修复。**
- **帧内容仍全黑**：`gop frame N nz=0/64`、`wb id=1/2 '&BGA' nz=0 rgb=0`。`d2sub fail` 增至 7 次
  （壁纸 fault，帧循环后每帧触发）。
- **下一层问题（内容黑）**：帧已能到 GOP，但 GPU 合成的 surface 是黑的。两条子线：
  1. backboardd 壁纸 fragment 作业真 fault（`d2sub fail ch=5b/48`，≥0x40）→ 合成采样源坏；
  2. v9 compute 写 storage image（convert）黑/fault（diag750-753 已定位，render-pass 写 OK、compute 写坏）。
- **保留**：`mali-dbg-swap=1` 的 d8* 探针（12 条上限，开销小），后续诊断仍用。

### 8.10 ★ iDroid #193/#556：壁纸/照片全尺寸黑的权威解法（内容黑的直接参照）

**命中**：iDroid issue #193「Photos draws a photo black at full size, where the rt platform makes no
texture over an IOSurface plane」，正文明确："the same texture is what a **photo wallpaper's preview**
would need, so the wallpaper picker is likely to show black as well"——**正是我们的壁纸 J120.HEIC**。

- **根因**：`newTextureWithDescriptor:iosurface:plane:` 对一个 IOSurface plane 建纹理，iDroid 的
  rt 平台返回 nil（`rt-unbuilt-iosurface-texture`）→ 合成空 → 黑。这是 `reims-vgpu-vulkan` 的 gap。
- **修复 PR #556 + 补丁**：
  - `reims-vgpu/0015`：**YCBCR8_420_2P(500) 在 IOSurface 两平面上建 rt 两平面纹理**（luma+chroma），
    按 surface 的 range(420v/420f) + matrix(BT.601/709/2020) 读——**不再 refuse**。
  - `metal2vulkan/0025`：`plane_formats()` 把 `(8,false,Chroma420,YCbCrReads::Codes)` 改为
    `Codes | Converted`，让 **500 的 Converted 读也按 `[R8Unorm, RG8Unorm]` 两平面处理**。
  - `metal2vulkan/0018` + `reims-vgpu/0012`：两平面 YCbCr 声明 ShaderWrite/RenderTarget 时**只当平面
    (sampled)，丢掉写/渲染位**——plane texture 没有可写 image。
- **对我们的意义（战略级）**：iDroid 的架构是**两平面 YCbCr 一律做 plane texture（R8/RG8 采样），
  永不 convert、永不写 storage image**。这**彻底绕开 v9 compute 写 storage image 的缺陷**（我们
  diag750-753 的核心卡点）。而我们 fork（SEMANTICS 1698）**没有 `planes.rs`/`plane_formats`**，
  只有旧的 `ShadowSource::Converted`（compute 转成 R16G16B16A16_SFLOAT 影子 image 写）——正是
  v9 上失败的路。
- **可选推进方向**（按代价排序）：
  1. **最小**：把我们的 convert 从 compute imageStore 改成 **render-pass 写**（diag753 已证 render-pass
     写能工作）——用全屏 quad 跑 convert，绕过 v9 compute 写缺陷。工程量小，但仍是 convert 不是 plane。
  2. **中期**：移植上游 `planes.rs`/`plane_formats`（500→[R8Unorm,RG8Unorm]）让 500 走 plane texture，
     compute convert 只用于真正需要转换的 10-bit 格式。这是我们 fork 落后 700 版本的最大缺口。
  3. **对照**：先看 diag763（convert-clear 青 + 多帧）确认"合成链多帧全通、内容源唯一问题"，
     再决定投入 1 还是 2。

### 8.11 diag763 结果（convert-clear 青 + 多帧）：问题不在 convert 写入，在合成采样/输出

- 帧流转正常：`dswap sub=15 xfer=15`、`gop: 6+ frames`（多帧稳定）。
- **convert-clear 青生效**：`wb id=9(ARGB) mid=ff00ffff rgb=66065`、`id=10 200x320 青`——convert 的
  storage image 是**青的**（不是黑）。
- **但最终显示面 `id=1/2`('&BGA') 仍黑**（`nz=0/10 rgb=0`），`dscan bright=0` 全黑。
- **合成采样的纹理**：`samp tex 1600x2560 id=1/2 framebuffer-surface nz=0`（黑）+
  `samp tex 630x270 fmt=1 nz=463`、`531x55 fmt=1 nz=853`（**UI 元素有内容**）+ `632x339 fmt=80 copy`。
  **完全没有 `samp tex fmt=500`（壁纸 J120.HEIC）** —— 合成 pass 不采样壁纸，也不采样 convert 的
  青色 id=9。
- 合成管线在跑（`R76` 渲染 pass、`D331` draws、`fixed_frag_lph_cph` ok=1），但输出黑。
- **收窄结论**：内容黑不是"convert 写坏"（青证明能写），而是 **(a) 合成 pass 采样 YCbCr fmt=500 的
  路径坏/被跳过**（没有 fmt=500 采样记录）+ **(b) 合成输出附件写黑**（连有内容的 fmt=1 UI 采样后
  输出仍黑）。这是 metal2vulkan/PanVK 的合成采样→附件写这一段，对应 iDroid 用 plane texture 取代
  convert 的动机（避免 v9 上不可靠的采样/写路径）。
- **下一步**：①先查为何没有 fmt=500 采样（壁纸层是否被 CA 跳过/降级）；②若合成附件写本身坏，
  用"合成 pass 清纯色"实验（类似 diag753 但作用在 '&BGA' 附件）区分"写坏"vs"采样坏"。
### 8.12 ★★ 屏幕实拍确认（diag764 mali-red-clear=1，2026-12-14 16:53）：显示写链全通，黑在 fragment 采样

- **实拍（Iriun Webcam）**：屏幕大块**红色** + 顶部 3 块红条，其余被黑覆盖。
- **意义（里程碑）**：`mali-red-clear=1` 强制 surface 尺寸≥1024 的合成 pass `loadAction=Clear` 红 +
  `storeAction=Store`，红色**确实上屏** ⇒ **整条写链完全打通**：合成 render pass 附件写 → IOSurface
  → swap → GOP blit → 面板。此前的"多帧流转"（diag762 修复）+ 现在的"合成写"都已被证工作。
- **黑的位置精确锁定**：红色被后续 draws 用**黑**覆盖（不是没有 draw，是 draw 输出黑）。结合
  diag763 `samp tex 630x270 fmt=1 nz=463`（纹理 CPU 侧**有内容**）⇒ **纹理有内容，但 GPU fragment
  shader 采样得到黑**。这是**通用纹理采样**问题（sampled image descriptor / sampler / layout / tiling），
  不是 YCbCr 特定、不是合成写、不是多帧。
- **下一步诊断方向**：
  1. 确认合成 fragment 采样的具体纹理：是壁纸 fmt=500（YCbCr convert 的 storage image）还是 UI fmt=1；
     若两者都黑 → 通用采样坏；若只 fmt=500 黑 → YCbCr 特定（对应 iDroid plane-texture）。
  2. 查 v9 sampled-image descriptor 构造（pan_storage/sampled_texture_emit）、sampler descriptor、
     纹理 layout 是否与 GPU 期望一致（可能的 tiling/format 错配）。
  3. iDroid plane-texture 路线（移植 planes.rs）仍是 YCbCr 的根本解，但通用采样若也坏需先修采样。

### 8.13 diag764 日志厘清：红确实到扫描输出，合成面能红；黑在 fragment 采样+计算

- **`wb id=1/2 mid=ffff0000 nz=66065 rgb=66065`**：合成面 '&BGA' 是**红**（BGRA 0xffff0000 = R=ff 红），
  CPU 读确认合成 pass 写红成功。
- **`dscan` 两条**：一条早期 `px0=0`（黑，采样时刻早），一条 **`px0=ffff0000 nz=32768/32768`（全红）**
  —— **内核扫描确实读到红**。⇒ 红真到扫描输出，屏幕红属实。
- **`gop frame nz=0`**：GOP blit 路径读的是**早期黑帧**（GPU blit 慢/滞后），非最终态。
- **结论**：显示链（合成写→swap→扫描/GOP→面板）**完全打通且能出红**。正常合成黑的原因收窄到
  **fragment shader 采样纹理 + 计算 → 输出黑**（不是 clear、不是写、不是扫描、不是多帧）。
- `samp tex 630x270 fmt=1 nz=463`（UI 纹理 CPU 侧有内容）却输出黑 ⇒ **v9 sampled-image 采样/descriptor**
  问题：纹理内存有内容，fragment 采样得到 0。这是下一步核心（v9 sampled texture descriptor / layout /
  sampler / tiling）。iDroid 的 plane-texture 是 YCbCr 侧的解法，但若通用 fmt=1 采样也黑，先修采样。

### 8.14 ★★ diag765 实拍：skip-format=500 后屏幕显示蓝紫渐变（非黑）——只有 YCbCr(500) 壁纸黑

- **实拍（Iriun Webcam，17:14-17:15 连拍）**：屏幕稳定显示**蓝紫色渐变**（iPadOS 锁屏/启动背景色），
  不再是纯黑。中间缺口是相机/物理反光。
- **配置**：`mali-red-clear=1` + `mali-skip-format=500`（跳过所有采样 fmt=500 YCbCr 壁纸的 draw）。
- **含义（决定性）**：跳过壁纸 YCbCr 采样后，**其余合成内容（蓝色背景、锁屏层）正常显示**。⇒
  1. ✅ 合成 pass 采样 **fmt≠500** 的纹理**工作**（蓝色背景不是黑的）；
  2. ✅ 合成输出到显示面**工作**（蓝紫上屏）；
  3. ❌ **只有 fmt=500 YCbCr 壁纸**是黑的——它的 convert/采样是唯一坏点。
- **这精确验证 iDroid plane-texture 路线**：把 YCbCr(500) 从 compute-convert（v9 坏）改成
  **plane texture `[R8Unorm,RG8Unorm]` 直接采样**，壁纸就能显示。对应 metal2vulkan 补丁 0025
  （`plane_formats` 让 500 的 Converted 读按两平面）+ 我们 fork 需移植 `planes.rs`。
- **注**：本轮与 red-clear 同时开，蓝紫盖过了红（说明合成内容确实在红 clear 之上绘制成功）。
- **下一步**：移植上游 `planes.rs`/`plane_formats` 让 fmt=500 走 plane texture（这是最后一道关）；
  或先验证：单独 skip-format=500（不带 red-clear）下 home screen 是否完整显示（图标/文字）。

### 8.15 diag765 日志确认：skip-format=500 生效，fmt=1 采样工作，唯一坏点=fmt=500

- `samp tex fmt=500` = **0 条**（skip-format=500 生效，壁纸 YCbCr 采样被跳过）。
- `samp tex 630x270 fmt=1 nz=463`、`531x55 fmt=1 nz=853`：**UI 纹理有内容且被采样**。
- 实拍蓝紫 = 合成内容（蓝色背景层，fmt=1/80）成功覆盖 red-clear 的红 → **fragment 采样 fmt=1
  纹理工作、合成输出工作**。
- **结论（方向 100% 确定）**：唯一坏点是 **fmt=500 YCbCr 壁纸的 convert/采样**。所有其他路径
  （合成写、多帧流转、fmt=1 采样、GOP、扫描）都工作。
- **修复路线（iDroid 权威解法）**：让 fmt=500 走 **plane texture `[R8Unorm,RG8Unorm]` 直接采样**，
  不经 compute-convert（v9 上 compute imageStore 坏）。我们 fork 的 `ycbcr.rs` 已有两平面基础设施，
  需把采样路径从"convert 成影子 image"改为"直接采样两平面"。参照 metal2vulkan 上游 `planes.rs`
  + 补丁 0025。
- 备选（更小但仍是 compute 路径）：convert 改 render-pass 写（diag753 证 render-pass 写能工作），
  但 fragment 仍需采样两平面——若直接采样两平面可行则无需 convert。

### 8.16 ★★ diag766 干净里程碑：纯 skip-format=500（无 red-clear）→ 蓝紫背景持续显示

- 实拍（17:31 连拍）：**纯 skip-format=500**（不带 red-clear）下，屏幕稳定显示**蓝紫渐变**——
  证明蓝紫是**真实的 iPadOS 合成背景层**（不是 red-clear 露出的红），非壁纸合成内容确实上屏。
- 至此完整确认显示链与合成链：
  - ✅ 多帧流转（diag762 dispatch 修复）
  - ✅ 合成 render pass 写显示面（diag764 红）
  - ✅ 合成采样 fmt≠500 纹理（diag765/766 蓝紫背景、fmt=1 UI nz>0）
  - ✅ swap → GOP blit → 扫描 → 面板
  - ❌ **仅 fmt=500 YCbCr 壁纸** convert/采样坏（skip 掉后其余全显示）
- **最后一道关 = fmt=500 壁纸**。蓝紫无图标/文字可能因：仍在锁屏、或图标层（图标多为 fmt=80/fmt=1）
  也未合成（待复位日志看 samp tex 与 wb）。若图标层也黑，则不止 500——需再查；若只是壁纸缺，方向已定。
- **下一步**：等 diag766 复位日志确认蓝紫是"背景层显示+图标层黑"还是"完整锁屏"；然后专攻 fmt=500：
  ① convert 改 render-pass 写（fragment 采样两平面，diag765 证 fragment 采样工作）；
  ② 或移植 plane-texture 直接采样（iDroid 0025/planes.rs）。

### 8.17 壁纸根因分析：compute→fragment 缺 END_FLUSH_CLEAN_INVALIDATE（diag767 重测）

- diag753 job 类型：`ty=4 cfg=5400`(compute dispatch = 我们的 convert) ×12，`ty=11 cfg=5b00`
  (MALLOC_VERTEX) ×9。**compute 用 cfg=0x5400 = base 0x5000(END_FLUSH_CLEAN bit12 + FLUSH_REDUCTION
  bit14) + type4<<8**。
- 关键：convert(compute) 写 storage image 后，END_FLUSH 只有 **CLEAN(bit12)**——写回 DRAM，但**不
  invalidate texture cache**。fragment(合成) 采样该 image 时走 texture cache，读到**旧的零**（黑壁纸）。
  这正是"compute 跑成功(d2sub ok)但 fragment 采样黑、而 render-pass clear 能显示(clear 不读 cache)"。
- **修复**：END_FLUSH 用 **CLEAN_INVALIDATE（bits12-13 = 0b11，即 0x3000 基础，或 0x5000|0x2000=0x7000
  含 reduction）**。NativeMali.cpp 已有 `mali-flush-invalidate=1`（cfgBase|=0x2000）。
- **为何现在重测有意义**：diag747 试过 `mali-flush-invalidate=1` 但"ineffective"——那是**单帧时代**
  （frame1 后卡死，flush 效果被掩盖）。**diag762 已修复多帧流转**，现在 flush 真正作用于每帧的
  compute→fragment 边界。
- **diag767** = 正常壁纸（不 skip）+ `mali-flush-invalidate=1`。若壁纸显示 → 根因坐实、直接修好；
  若仍黑 → flush 位或时序另有问题（需在 compute 后单独插 CACHE_FLUSH job 或改 batch 边界）。

### 8.18 diag767 决定性结论：flush-invalidate 生效(cfg=0x7000)但壁纸仍 rgb=0 全黑 ⇒ compute imageStore 本身无效

- cfg 确认变化：`ty=4 cfg=7400`(compute，END_FLUSH=CLEAN+INVALIDATE bit12-13+reduction)、
  `ty=11 cfg=7b00`(graphics)。flush-invalidate **确实生效**。
- **但壁纸仍全黑**：`wb id=9 nz=66065 rgb=0 mid=ff000000`（RGB 全零，仅 alpha=ff）。
- **决定性结论**：END_FLUSH 的 CLEAN+INVALIDATE **不足以**让 convert 的 storage image 对 fragment 可见。
  ⇒ **v9 上 compute imageStore 写 storage image 根本无效**（数据不落 image，不是 cache 可见性问题）。
  与 diag753 完全一致：**render-pass clear 能写同一 image、compute imageStore 不能**。
- **因此**：不能靠 flush 位修复。必须**换写路径**：
  - **路线 A（较小）**：convert 从 compute 改为 **render-pass**（全屏 quad fragment 采样两平面 → 写颜色
    附件）。diag764 证 render-pass 附件写工作、diag765/766 证 fragment 采样工作。**这是首选**。
  - **路线 B（权威但大）**：移植 iDroid plane-texture（fmt=500 直接采样 `[R8Unorm,RG8Unorm]`，永不
    convert）。需加 ShadowSource 变体 + 采样 lowering，工程大。
- **路线 A 关键**：把 `bind/ycbcr_convert.rs` 的 `ExecModel::GLCompute` 模块改成 fragment shader（全屏
  quad），输出到 color attachment（Rgba16f 目标 image）而非 storage image。runtime 用 render pass 跑它。

### 8.19 ★ 用户肉眼纠正 + 日志精确重定位（2026-12-14 晚）：蓝紫是相机暗光噪点伪影，非真实画面

- **用户肉眼确认**：diag766(skip-format=500) 屏幕是**纯黑**；diag764(red-clear) 是**整屏红**。
- **纠正**：之前 diag765/766 我判读的"蓝紫背景"是 **Iriun 相机暗屏增益噪点伪影**（暗光下 CMOS 蓝紫噪声），
  **不是真实显示**。以肉眼为准：**skip-format=500 后仍纯黑**。⇒ 问题**不只是 fmt=500**。
- **日志精确重定位（diag764 pass @629）**：
  - `pass-target id=1 load=2(Clear) store=1`，`pass-end clear=ff0000ff`（红 clear）。
  - draw0：`pipe-c c0 mask=15 bl=0`（写显示面，纯色，无采样）。
  - draw1：`pipe-c c0 mask=15 bl=1`（写显示面，**混合**），采样 **`samp tex 600x600 fmt=80 nz=0`**
    （CA image-client-storage 纹理，**CPU 侧内存全零=黑**）。
  - ⇒ red-clear 整屏红 = 红底 + draw1 采样黑纹理(bl=1 混合透明/黑)盖上去仍是红；正常 = draw0 纯色 +
    draw1 采样黑 → 黑。**与肉眼完全吻合**。
- **真因收窄到**：合成采样的 **CA 图层纹理本身内存是黑的**（`samp tex 600x600 fmt=80 nz=0`）——即
  **CA 渲染图层的那个 GPU pass 没把内容写进纹理**（很可能就是同一个 v9 "storage/attachment 写不落地"
  问题，作用在 CA 的 image-client-storage 上），不是 fragment 采样坏。
- **下一步**：追 600x600 fmt=80 image-client-storage 纹理**由哪个 pass 写入**，那个 pass 为何没写进去
  （render target? storage? 是否也是 compute/某种写不落地）。这才是真正的"内容黑"源头。

### 8.20 ★★ 统一根因：v9 compute 写 storage image 全局失败（壁纸 + CA 图层同因）

- `600x600 fmt=80 image-client-storage` 纹理：`samp tex nz=0`(CPU 读黑) + 日志出现 **11 次 "storage"**
  (作为 storage image 绑定) ⇒ **CA 通过 storage image 写它**，且 `v9 dispatch count=427x427x1` 是
  CA 图层渲染的 compute dispatch。
- 所有 pass-target 都是 1600x2560 显示面，**没有 600x600 pass-target** ⇒ image-client-storage 不是
  render target 写的，是 **compute/storage image 写的**。
- **统一结论**：CA 图层(→image-client-storage) 和 壁纸(fmt=500 convert) **都是 compute 写 storage image**，
  在 v9 上都**写不落地**（数据不落 image，CPU 读 nz=0、fragment 采样黑）。这解释了：
  - 正常合成：draw 采样黑 storage image → 黑屏；
  - red-clear：红底 + 采样黑(bl 混合) → 整屏红（肉眼确认）。
- **因此根本修复 = 修 v9 上 compute 写 storage image 不落地**（而非只修壁纸）。这是全局性问题：
  修好后壁纸 + 所有 CA 图层 UI 都能显示。
- **排查方向**（v9 storage image 写）：
  1. `pan_storage_texture_emit` 的 v9 descriptor（format/tiling/texel_interleave）是否与 GPU 期望一致；
  2. storage image 的 tiling：diag751 试 linear-storage 但 fault（可能 fault 在别的作业）；
  3. 是否 v9 需要特定的 storage 写 barrier/flush（diag767 flush-invalidate 无效）；
  4. 对照 Noysz 0071(texel buffer OOB)/0075(null desc) 是否同类 descriptor 问题。
- **验证方法**：一个最小 storage image 写测试（compute 写已知值到 storage image，CPU 读回），
  在 v9 上单独确认写是否落地——隔离于 iPadOS 全栈。

### 8.21 进一步收窄（2026-12-14 晚）：convert 写 alpha=ff 但 RGB=0；600x600 非 compute/非 render-pass 写

- `wb id=9 nz=66065 rgb=0 mid=ff000000`（ARGB8）：**alpha=ff 写了、RGB=0**。⇒ convert 的 storage
  image 写**部分落地**（alpha 通道写了），但 **RGB 值为 0**（颜色计算/通道映射产出 0）。不是全不写。
- dispatch 尺寸：427x427(=3416/8) = 壁纸 convert；**无 600x600 / 75x75 dispatch** ⇒ 600x600 CA 纹理
  不是 compute dispatch 写的，也不是 render-pass target（无 600 pass-target）⇒ 可能 CPU 上传或大纹理子区域。
- `pass-end id=1 draws=15 clear=ff0000ff`：真正画 UI 的 pass 有 15 draws，red-clear 强制红后整屏红
  ⇒ **15 个 draw 都没盖住红**（采样黑/透明），肉眼证实。
- **下一步 diag768**：重测 `mali-convert-clear=2`（convert storage image 清青）+ **多帧修复**（diag762）。
  diag753 单帧时代青色进了 wb id=9 但没上屏；现在多帧了，看青能否上屏：
  - 青上屏 → 采样 storage image **工作**，黑在 convert 的 **RGB 计算**（查 shader RGB 通道/matrix/plane 读）
  - 青不上屏 → **采样 storage image 本身坏**（v9 sampled-storage-image 路径）

### 8.22 重要修正：samp tex 探针有上限（前16个≥512宽），"无 fmt=500"是假象

- `NativeBridgeMetalFrontend.mm` 的 samp tex 探针：`static atomic lg<16` + `tw>=512` —— **只记录前 16 个
  宽度≥512 的 fragment 纹理采样**。diag763/764/767 "无 fmt=500" 是**探针上限造成的假象**，不能据此
  判"壁纸未采样"。diag753 有 fmt=500 记录只是采样顺序不同恰好进了前 16。
- **可靠事实（视觉，非探针）**：
  - red-clear → **整屏红**（显示面 render-pass 写 OK）
  - convert-clear=2 青 → **不上屏**（diag768 视觉黑；storage image 来源的内容显示不出）
  - 正常 → **黑**
- **可靠结论**：**合成对 storage-image 来源的纹理（convert 输出）采样/显示坏**；纯 render-pass 写
  （red-clear）好。这与 iDroid plane-texture 路线一致——避开 storage image。
- **教训**：samp tex 探针数据有偏（16 上限 + 512 宽门限），后续判断以**视觉（用户肉眼）+ dispatch/submit
  计数**为准，不单凭 samp tex。
- **下一步**：需确认 convert 输出到底是 (a) RGB 计算黑，还是 (b) 合成采样 storage image 黑。用**不受探针
  上限影响**的手段：在 convert dispatch 后、合成前，用**内核/前端**直接读 storage image 特定像素
  （而非采样探针），或看 gop frame 在 convert-clear 下是否含青（若 gop 读的扫描输出有青但屏幕无 → 显示路径；
  若 gop 也黑 → 合成没采样）。

### 8.23 ★★ diag768 铁证：convert 的 storage image id=9 是青的，但显示面/gop/扫描全黑

- **`wb id=9 mid=ff00ffff rgb=66065`（全青）**：convert-clear 成功把 convert 的 storage image 清成青色。
- **但 `id=1/2`（显示面）`mid=00000000 rgb=0`（黑）、`gop frame nz=0`（扫描输出黑）、`dscan bright=0`、
  屏幕黑**（视觉+ gop/dscan，不受探针上限影响）。
- **铁证结论**：**convert 输出（storage image, 青）与合成/显示完全脱节**——合成 pass 不把 id=9 的青色
  合成进显示面。这不是"采样黑"，是**合成根本不使用 convert 的 storage image**（或采样它得黑且不可见）。
- **这与 iDroid plane-texture 路线完全吻合**：不应 convert 到 storage image 再采样；应让合成**直接采样
  YCbCr 两平面**（R8/RG8），彻底不经 storage image / compute convert。
- **可靠事实链（全部视觉/计数，非探针）**：
  1. red-clear → 整屏红（显示面 render-pass 写 OK）
  2. convert-clear → id=9 青、但显示面黑（convert storage image 与合成脱节）
  3. 正常 → 黑
- **最终修复方向（唯一）**：移植 plane-texture——`metal2vulkan` 让 YCbCr(500) 采样直接读两平面
  `[R8Unorm,RG8Unorm]`（参照上游 planes.rs + 补丁 0025），runtime 不再 convert 到 storage image。
  这是打通壁纸+所有 YCbCr 内容的根本解。

### 8.24 diag764 确证：红是纯 GPU 路径上屏（copy=0）；问题=合成采样的图层内容黑

- diag764 red-clear：`copy=0`（CPU 拷贝 0 次）、`md sub ok=17`、`the GPU copies the frames` ⇒ **红色
  纯 GPU 路径**（render-pass clear → GPU blit → 扫描 → 面板）真实上屏。**GPU 写→GPU 读→显示全链 v9 工作**
  （至少对 render-pass clear 内容）。`samp tex id=1 nz=0`（GPU copy 读黑）是 clear 前读的时机问题。
- **问题定位**：正常合成采样 CA 图层纹理，唯一的彩色图层 `600x600 fmt=80 BGRA nz=0`（**本身黑**）；
  `630x270/531x55 fmt=1 A8Unorm` 只有 alpha（RGB=0）。⇒ 合成采样的彩色纹理**源头就是黑的**。
- **仍未定**：fragment 采样纹理本身是否工作（唯一彩色纹理 600x600 本就黑，无法区分"采样坏"vs"源黑"）。
- **下一个决定性实验（不改 lowering）**：`mali-red-clear` 阈值放宽到非-surface 的 600x600 图层 pass
  （去 surface 要求、降 width 阈值），强制 CA 图层 pass clear 红。若合成把 600x600 的红采进显示面 →
  图层 render-pass 写+采样都工作（源内容黑是 CA 输入问题）；若仍黑 → 非-surface 纹理写或采样坏。
- 探针偏差已记（samp tex 16上限/512宽、pass-target 仅 surface），后续以**视觉 + copy/md sub 计数**为准。

### 8.25 ★★★ 决定性突破（diag769 red-clear-layers，用户肉眼确认整屏红）：合成采样/显示全链工作！

- `mali-red-clear=1 mali-red-clear-layers=1` 强制**所有图层纹理（含非-surface 的 CA 图层 600x600）**
  load-clear 红 + store。**屏幕整屏红**（用户肉眼 + 实拍确认）。
- **彻底翻转结论**：合成采样图层纹理 → 混合 → 写显示面 → GOP → 面板 **全链 v9 工作**！
  之前"黑"**不是**合成坏、**不是** v9 写坏、**不是**采样坏——而是 **CA 图层纹理的内容源本身是黑的**。
  强制 clear 红就有内容，正常时 CA 画进图层的是黑。
- **因此真正根因**：**CA 往图层里画的内容是黑的**。CA 渲染图层的输入（它采样的纹理/draw）产出黑。
  最可能：CA 画图层时采样了壁纸（YCbCr convert，黑）或别的黑纹理，或 CA 的 draw 本身黑。
- **可靠事实链（全部视觉/计数）**：
  1. red-clear（仅 surface）→ 整屏红
  2. red-clear-layers（含图层）→ 整屏红 ⇒ 图层 render-pass 写 + 合成采样 + 显示全工作
  3. 正常 → 黑 ⇒ **CA 图层内容源黑**
- **下一步**：查 CA 画图层时（600x600 等的 render pass）的 draw 采样什么、为何产出黑。若它采样壁纸
  convert（黑）→ 回到 convert 问题；若它自身 draw 黑 → 查 CA 图层的 fragment。

### 8.26 纠正 diag769 误判：屏幕红仍是显示面 clear，600x600 图层未被 clear（非 render-pass target）

- diag769 日志：`dscan px0=ffff0000 nz=32768/32768`（扫描全红）、`wb id=1/2 mid=ffff0000`（显示面红）
  —— 红确实到扫描/屏幕。**但 `samp tex 600x600 nz=0`（仍黑）**。
- ⇒ 600x600 等 CA 图层**不是 render-pass color attachment**（red-clear-layers 的 clear 不作用于它们，
  否则会红）。它们由**别的途径写或根本没写**。屏幕红 = **仅显示面 id=1/2 被 clear 红 + 合成 draw
  采样黑纹理混合后没盖住红**。**与 diag764 同**。
- **诚实重置**：目前唯一确定——**red-clear 清显示面 → 屏幕红；合成 draw 采样黑纹理，不覆盖红**。
  "合成采样图层工作"**未证实**（红是 clear 底，不是图层内容）。600x600 是死胡同（surf=0、非 pass-target、
  非 dispatch，可能从未被写，永远黑）。
- **必须换手段**：用 `mali-dump=FIRST:COUNT`（前端全量 dump，不受探针上限）精确看**合成 pass 的每个
  draw 采样的纹理、其亮度网格、attachment**，确认合成 draw 到底采样什么、那个纹理真实内容。

### 8.27 diag770 mali-dumpx 全量 dump：合成只采样 1 个 600x600 纹理（黑），且该纹理在捕获帧内未被任何 pass/dispatch 写

- 合成主 pass（cb 1/4/6/8 pass 1，1600x2560）：`c0 f80 load2(Clear black 0,0,0,0) store1;
  c1 f80 memoryless`。**2 draws**：draw1 `PBGRAXm_A2Xhf`(纯色背景)、draw2 `PBGRABsovXm_TimgA2Xhf_Isrc`
  (采样 image 合成)。
- **draw2 唯一采样纹理 = fragment texture 3: `600x600 f80 image-client-storage`（nocopy）**，而它 `nz=0`（黑）。
- **600x600 在捕获帧内：无 pass-target、无 600/75/37 dispatch** ⇒ 它不是 render pass / compute 写的
  （或由别进程/超出捕获范围写）。它是合成唯一的彩色内容源，黑 → 合成黑。
- CA 还跑 blur/downsample 管线（`downsample_*_frag`、`narrow_blur_*_frag`，`_Isrc`），ok=1。
- **核心待解**：600x600 image-client-storage 由谁写、为何黑。`nocopy`=GPU 纹理非 IOSurface 拷贝。
  可能：(a) 由别的进程/上下文写（非 backboardd 捕获范围）；(b) 由 blit/copy 写（非 pass/dispatch，
  dumpx 未覆盖）；(c) v9 上某种写不落地。
- **下一步**：查 600x600 的来源——是哪个进程/如何创建的（`nocopy` 来源），以及是否有 blit/copy 写它。
  或换更直接：确认"一个确实被写过的纹理被合成采样能否显示"（用一个已知写入的纹理替换 600x600 验证）。

### 8.28 关键：dump tex 600x600 中间读到 cacacaca（未初始化内存填充，非真实 UI）

- `dump tex f80 600x600 y=284 nocopy read=ok nz=6389/19456 first=cacacaca`：dump tex 与 samp tex **同一
  GPU copy 读法**，但 dump 读**中间 y=284**、samp 读**顶部 y=0**。中间有内容、顶部黑。
- **但 `first=cacacaca`（0xCA 填充）= 典型未初始化 GPU 内存模式**，不是真实 UI 内容。⇒ 600x600 纹理
  **没被正确写入**，里面是未初始化垃圾。
- ⇒ **CA 图层纹理（600x600 等）在本捕获窗口内没被正确写**（无 pass-target、无 dispatch）。要么在更早的
  command buffer 写（超出 dumpx 120:190s 窗口），要么由别的进程/途径写，要么 v9 上写不落地。
- **可靠事实链**：合成采样+显示+面板全工作（red-clear 全红）；合成唯一彩色源 600x600 是未初始化内存
  (cacacaca) → 合成黑。
- **下一步**：把 dumpx 时间窗提前到**最早帧**（如 `mali-dump=1:5` 或改 DUMP_TIME 到 1:20s），抓 CA 初始化
  图层的 command buffer，看 600x600 首次由哪个 pass/dispatch/blit 写、是否落地。

### 8.29 ★★ 方向转变：合成 draw 几何退化（clear 显示、draw 不画）

- 合成 pass（`fixed_frag_lph_cph`/`fixed_vert_lph_spc`，1600x2560）第一个 draw：`pipe-c c0 f80 mask=15
  bl=0`（**写显示面、无混合**）。bl=0 的 draw 若画会**覆盖** c0 的 clear（红）。但用户肉眼 red-clear
  时**整屏红**（draw 没覆盖）⇒ **draw 没画任何像素**（几何退化/零面积/fragment 全 discard）。
- 与所有事实吻合：
  - clear（无几何）→ 显示（红）✅
  - draw（几何退化）→ 不画 → 屏幕只剩 clear（黑/红）✅
  - 600x600 `cacacaca` 未初始化（draw 没写它）✅
  - 合成采样 600x600（黑/垃圾）→ 输出黑 ✅
- **根因新方向 = v9 合成 draw 几何退化**（VS 产出退化/NaN/屏幕外位置，静默丢几何）。这正与
  HANDOVER 早期记的"静默丢几何：VS position 退化"、Noysz"v9 position shader 退化静默剔除"一致。
- **下一步**：查 `fixed_vert_lph_spc` 的 VS 输出位置（顶点坐标）——是否 NaN/退化。用 mali-dump 的
  vertex 输出、或 GPU 探针读 VS 输出 varying/position。这是比采样/写更本质的方向。

### 8.30 diag773（2026-12-15）：faulting fragment job 的 FBD/tctx 正常；fault 更可能在别处

- **状态码表**（`Mali-G52-ref/third_party/linux-panfrost/.../panfrost_device.h`）：
  `0x48 = JOB_BUS_FAULT`，`0x5b = IMPRECISE_FAULT`（其余 0x40 JOB_CONFIG_FAULT … 0x5a ADDR_RANGE_FAULT）。
  ⇒ 合成 pass 的 fragment 作业是**总线级 fault**，不是"几何静默丢弃"（dumpx 顶点坐标 500,980→1100,980 正常）。
- **v9 Framebuffer 指针是位域**（`v9.xml` Framebuffer pointer）：bit0=type, bit1=ZS CRC, bits2-5=RT数-1,
  bits6+=ptr>>6。`0x02500005` → ptr=0x02500000, rt_count=2 —— 之前当"未对齐指针"是误读，正常。
- diag773 kernel dump（sSubmit fault 路径）新增 d2fb/d2fw/d2fd/d2dd/d2dt，实测（首次 fault 时）：
  - `d2fb ptr=2500000 v=2500005 zs=0 rts=2`
  - FBD params: word0=0（各 frame shader mode=Never）, word4-5 sample_locations=0x00c10000,
    word6-7 **frame_shader_dcds=0**, word8=0x09ff063f (1600x2560), word10=0x09ff063f (bounds 全屏),
    word11=0x02085080 (1x, tile log2=8→256, RT count 2, cbuf alloc 2048), word12=0x00010000 (默认 Z D24),
    word14-15 tiler=0x02500140。
  - d2dt (tctx @0x2500140): `003d6480 00ff0000 000400ff 09ff063f ... 02500120` →
    polygon list 低48位=0x3d6480（在 heap 0x200000.. 内；高位 flags=0xff，正常，Noysz："tiler updates the
    polygon list pointer (flags in the top bits)"），hierarchy mask 0xff，FB w/h ✓，heap=0x2500120。
  - ⇒ **FBD/tctx 字段表面都正常**（结构、大小、边界、指针均在已映射范围）。
- 每次 fault 仍紧跟合成 pass（draws=2 / 偶尔 draws=5，tiler 作业 ch=1 OK），fault 8 次/整跑（ch=48 首次，之后 5b）。
- **下一步 diag774**：boot arg `mali-skip-draws=1,2,2`（跳过每 cb pass1 的第 2 个 draw = 采样 600x600 的
  PBGRABsovXm_TimgA2Xhf_Isrc），看 fault 是否消失；同核 kernel dump 再加 d2rw（RT 描述符 fbd+0x80）、
  d2sp（sample locations）、d2pl/d2pw（polygon list 内容）。fault 消失 ⇒ 该 draw 的采样资源引起。

### 8.31 diag774（2026-12-15 凌晨）：skip-draws=1,2,2 让合成 pass 不再 fault；剩余 2 次 fault 的 FBD/DCD 都正常

- 启动参数 `mali-skip-draws=1,2,2`（跳过每个 cb pass1 的第 2 个 draw = 采样 600x600 的
  `PBGRABsovXm_TimgA2Xhf_Isrc`）**生效**：早期 draws=2 的合成 pass 变成 draws=1，**不再 fault**
  （d2sub fail 整跑从 8 次降到 2 次）。
- 剩余 2 次 fault：pass#5 (draws=4, `PBGRABsovXm_TcimA2Xhf_IsrcM1`, 采样 600x600,
  `fc_memoryless_index0=2`) ch=5b；pass#14 (draws=15, `PBGRABsovXm_TlrpA2Xhf_Isrc_Iclr`) ch=48。
  ⇒ 采样 draw 与 fault 强相关（跳掉采样 draw 的 pass 不 fault；仍有采样 draw 的 pass 还会 fault）。
- 新 dump（首个 fault 的 FBD, ptr=0xc9d000, v=0xc9d005, rts=2）：
  - word0=1 → pre_frame_0=Always（该 pass 有 pre-frame clear shader），word6-7 dcds=0xc9e900（非 0）。
  - d2dd（DCD@0xc9e900, 128B）: minz=0/maxz=1.0, depth/stencil=0xc9e8c0, blend count=2 blend=0xc9e800,
    fau_count=2, resources=0xc9e884, shader=0xc69c80, fau=0xc9ea80 —— 字段自洽（与 Noysz fa_draw 布局一致）。
  - sample_locations=0xc10000 → `00800080 ...`; RT0 w0=0x04000000 w1=0x060a8299 wb=0x044b0000
    row=0x1900(6400) surf=0xfa0000(16384000=1600*2560*4 ✓); RT1 w0=0x04000400 w1=0x860a8098
    (memoryless 无 wb)。
  - tctx: polygon list(低48)=0x3d6480, heap desc=0xc9d120; **d2pw: 0x3d6480 前 0x80 字节全 0**。
  - 注意 0x3d6480 + ~0x29b80 = 0x400000（正好 heap 2MiB top，说明 tiler 确实按 1600x2560 的
    polygon list 大小（hierarchy mask 0xff）从顶部分配了这块）。
- 解释线索：red-clear 的屏幕红来自 **fault 停止之后** 的 pass（diag764: 最后一次 fail 行 1689，
  红 dscan 从 2513 起），且那些 pass 不 fault 却也盖不掉红色 ⇒ "draw 不上屏" 未必由 fault 引起；
  v9 的 pre-frame（clear）shader 能出像素（红），但普通 draw 不覆盖。
- **下一步 diag775**：内核 fault dump 增加 d2pz（polygon list 0x40000 字节范围非零计数/首个非零地址）
  与 d2dh（heap desc: size/base/bottom/top）看 tiler 是否真的 bin 了图元（polygon list 是否为空）。

### 8.32 diag775（2026-12-15）：tiler 确实 bin 了图元（polygon list 非零 740 字），heap 状态正常

- 同一启动参数（skip-draws=1,2,2）：fault 仍是 2 次（这次都是 ch=48）。
- `d2pz nz=740 of 65536 first=3fe0f0`：polygon list 起点 0x3d6480 起 0x40000 字节范围里
  **740 个非零字**（2960 B），首个非零在 0x3fe0f0（相对 poly +0x27c70，属层级 tile 头中段）。
  ⇒ **tiler 有写出东西**（不是空列表）。
- `d2dh 00000329 00800000 00200000 00000000 00212400 00000000 003cab80 00000000`：
  heap size 0x800000 base 0x200000 bottom 0x212400 top 0x3cab80。
- 本 pass 的 FBD/DCD 结构仍与 774 相同（pre_frame=Always, dcds=0x24d1900, minz0/maxz1,
  blend2@0x24d1800, fau_count=2 res 0x24d1884 shader 0xc69c80 fau 0x24d1a80）; RT0 wb=0x28b0000
  stride 0x1900 surf 0xfa0000; RT1 memoryless。
- 对照 Noysz G57 正常渲染的 pandecode：Tiler Context.Polygon List 亦为 0xff00…（高 16 位 0x00ff + 低 48
  位地址），与我们的 0x00ff0000003d6480 同构；Hierarchy Mask 255 一致。
- **下一步 diag776**：dump polygon list 首个非零区（d2pn，0x100 字节）看 tile 条目内容/指针。

### 8.33 diag776：polygon list 非零区是 16 字节记录（类指针值），已做候选地址探测（777）

- 复现 775：d2pz nz=740 first=3fe0f0（注：扫描起点因 pw 前移落在 poly+0x80，实际首个非零在
  **0x3fe170**=poly+0x27cf0）；fault 2 次都 ch=48；d2dh 同 775。
- d2pn（0x3fe170 起）记录（16 字节/行，4 个 32-bit）：
  ```
  ffff7d94 ffff7d80 ffff7d14 ffff7d00
  ffff7c94 ffff7c80 ffff7c14 ffff7c00
  ...每行整体 -0x100...
  ffff7894 ffff7880 00000000 00000000
  ```
  = 每行 2 组 (a, a+0x14) 样式的带符号值，整体规律（步长 0x14/0x6c 交替）；若视为
  相对 heap top 0x400000 的有符号偏移，得到 0x3f7d80..0x3f7d94 等区间，均在 polygon list 内。
- **下一步 diag777**：d2pt 用 0x400000+signextend(v) 探测并 d2pq dump 这些候选地址内容；
  d2pn 扩到 0x200 字节。

### 8.34 diag777：d2pn 扩到 0x200 字节（两段 11 对的连续序列），d2pt 探针因 firstNz 偏移 bug 探到了零行

- d2pn 0x200: 记录是成对的 (x+0x14, x)，x 从 0x7d80 起每对 −0x80 连续降到 0x7300（共 22 对），
  内存里分两段（0x80..0xd7 与 0x148..0x19f，中间 0x70 字节为 0）：11 对 + 空隙 + 11 对。
  （像指针/区间表，两段各 11 对）
- **bug**：d2pn/d2pt 的基址用 poly+firstNz，而 firstNz 是在已前移 0x80 的 pw 上算的 → 实际
  dump 起始 = 真首个非零 −0x80；d2pt 取到的是前面的零行 → cand=0x400000 全 0（无信息）。
- diag778：修正扫描指针（pw0）后重探 0x400000+signextend(v)。

### 8.35 diag778：修正基址后探针：0x400000+signextend(v) 指向的内存全 0（假设不成立）

- d2pn 修正后（起点 0x3fe170）看清：**每 0xc8 字节一块，块内 11 对 (x+0x14, x)**，块间 0x70 零；
  x 跨块连续递减 0x80（0x7d80→0x7300→…→0x6d80，共 33 对）。
- d2pt：cand=0x3f7d94/0x3f7d80/0x3f7d14/0x3f7d00 均 mapped 但 **内容全 0**。
  ⇒ "相对 0x400000 的负偏移地址"解释不成立。
- **下一步 diag779**：kernel 记录最近一次 vtc 提交的 head_va（lastVtcHead）；fragment fault 时走该链，
  找最后一个 MALLOC_VERTEX 作业（ty=11），dump 其 DRAW（+0x80..0x100）与 POSITION/VARYING
  shader env（+0x100..0x180）——即 tile list 应指向的 draw DCD，核对指针（resources/shader/fau/
  blend/zsd）与 FS 采样相关字段。

### 8.36 diag779：fault 时最后一个 MALLOC_VERTEX 作业的 DRAW（draw DCD）字段全部自洽

- `d2vc n=4 last=c7e680`（vtc 链 4 个作业，最后 MVJ=c7e680）。
- d2vd（DRAW @0x80..）: flags0=0x00000002，flags1=0x0001ffff（sample_mask ffff, rt_mask=1）；
  vertex_array=0x211000(packet=1)，strides 80/64；minz=0 maxz=1.0；zsd=0xc7e5a0；
  blend count=2 @0xc7e580；fau_count=4；resources=0xc7e544；shader=0xc69d40；
  thread_storage=0xc7d100；fau=0xc7e628。
  POSITION env: fau_count=13 res=0xc7e4c4 shader=0xc69d00 ths=0xc7d100 fau=0xc7e5c0。
  VARYING env: fau_count=13 res=0xc7e4c4 shader=0xc69d20 ths=0xc7d100 fau=0xc7e5c0。
- ⇒ draw DCD / FS env 无明显坏值（非零、地址在 desc 池范围、与 frame shader 的 0xc6/0xc7 区间一致）。

### 8.37 diag780：最小 v9 draw+readback 测试（改 on-device probe，换回"能否出像素"的最基本判据）

- 改 `gpu/probe/mali_vk_probe.c`：BO 测试后加图形测试 —— 64x64 RGBA8 图（OPTIMAL）、经典
  VkRenderPass（load CLEAR 蓝、store）、无顶点缓冲三角（tri.vert/tri.frag 的 SPIR-V 用
  glslangValidator -V -x 生成 tri_vert.inc/tri_frag.inc）、draw 3 → copy image→buffer → 逐像素核对
  （x+y<63 红、>63 蓝、=63 跳过）；结果经 `dlsym(lib,"native_mali_log")` 写入 sheng log
  （"probe gfx: in=%u out=%u other=%u failed=%d"）。
- 用 clang-24 + ld64.lld 重新编译替换 `gpu/out/mali-vk-probe`（旧版备份 mali-vk-probe.bak-20261215），
  mk780 重打 trust bundle / addon / payload。
- 目的：如果最小三角都出不了像素 ⇒ 与本栈基础 v9 fragment draw 路径有关（可脱离 CA 复现/迭代）；
  若 PASS ⇒ CA 的合成另有原因。

### 8.38 diag780：probe 的 gfx 测试没进日志 —— 添头里的 bin/libvulkan_panfrost.dylib 是 11-07 的旧 ICD（无 native_mali_log 符号）

- diag780（带 gfx 测试的新 probe）日志里没有任何 "probe gfx"/"probe: start" 行。
- 排查：addon 的 `bin/libvulkan_panfrost.dylib` 来自 `gpu/out/libvulkan_panfrost.dylib`（19.4MB，11-07 旧文件，
  不含 native_mali_log 符号；新 ICD 在 NativeMaliMetal.bundle/libvulkan_panfrost_icd.dylib）。
  探针 dlopen 的是 bin/…dylib → dlsym("native_mali_log") 为 NULL → 无法写进 sheng 日志。
- 另：dexec 观察 ngpu-init 的 fork 子进程 st=127（execl probe 和 /bin/sh 都失败），probe 是否真跑过存疑；
  dexec 只记 64 条就停。
- diag781：把 gpu/out/libvulkan_panfrost.dylib 换成当前 ICD（备份 .bak-20261215）重打 addon，看
  probe 这次能否打出 "probe gfx: in/out/other/failed"。

### 8.39 diag781：换新 ICD 后 probe 仍无输出 ⇒ on-device probe 路径在这套 IO 里不跑

- 日志仍无 "probe gfx"/任何 probe 行（d2sub fail 2 次正常）。结合 8.38 的 ngpu-init 子进程
  exit 127 与 launchd plist 替换未生效（dexec keybagd 仍是 /usr/libexec/keybagd），结论：这条路
  当前不可用，最小 draw 测试需要换宿主（如 Metal 插件内、或其它必跑的进程）。
- 会话末态：全部改动已本地 git 提交（未 push）；a 槽未动、自动复位流程未动；设备回到 a 槽 Android。
- **给下一步的方案**
  1. 最小 draw+readback 测试挪进 NativeMaliMetal 前端（或在 panvk 初始化加一次性自检），用
     native_mali_log 出 "probe gfx in/out/other" —— 判断"本栈 v9 普通 draw 能否出像素"这一分水岭。
  2. 若最小 draw 也不行：按 diag779 的 DRAW/res_table 逐项对照 panvk 的 v9 纹理描述符
     （res_table → TEXTURE 描述符：地址/瓦片/格式），首查取样 host-import(d2ih) 纹理是否描述符/映射有误。
  3. 若最小 draw 可以：问题在 CA 合成特有路径（多 draw/混合/memoryless/大表面），用 skip-format /
     skip-pipeline 二分。

### 8.40 diag782：插件内自测确实在跑（4 个进程都打出 "probe gfx: no gipa"），gIcdHandle 是 91KB shim 不是 ICD

- diag782（插件内嵌 vkDrawSelfTest）：日志出现 `probe gfx: no gipa`（backboardd/SpringBoard/
  CollectionsPoster/PhotosPosterProvider 各一条）→ 自测线程被拉起并执行 ✓，日志通路（mlog）也通 ✓。
- `no gipa` 原因：openDevice 里 dlopen 的 `icd` = `<bundle>/libvulkan_panfrost.dylib` 是 91KB shim，
  导出的是 `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr`（不是 `vk_icdGetInstanceProcAddr`；
  vk_icdGetInstanceProcAddr 只在 19.6MB 的 ICD 里）。
- diag783：vp 自测改用 dlsym(gIcdHandle,"vkGetInstanceProcAddr")（并保留 vk_icdGetInstanceProcAddr
  fallback）；vkSelfTestLog 的 native_mali_log 加 RTLD_DEFAULT fallback。

### 8.41 ★ diag783：插件内最小 v9 draw+readback 测试通过（in=2016 out=2016 other=0 failed=0）

- 用 shim 的 vkGetInstanceProcAddr 后，backboardd 与 SpringBoard 各打出
  `probe gfx: in=2016 out=2016 other=0 failed=0` —— 64x64 RGBA8 clear+三角+copy 回读
  **逐像素全对**（三角内红 2016 点、外蓝 2016 点、other=0）。
- ⇒ **本栈 v9 的普通 fragment draw（单 draw、无采样、无混合、OPTIMAL 小图）能正确出像素**。
  CA 合成与它的差异面（采样 / 混合 / 双 attachment / memoryless / 大图 / 多 draw）才是问题所在。
- diag784：自测加**采样版**（vkSampleSelfTest：64x64 RGBA8 纹理经 combined image sampler
  在 FS 里 texture()，三角内应=纹理绿 0xff00ff00、外=蓝）→ 直接检验"采样"这个与 fault 相关的面。

### 8.42 diag784：采样版自测报 "tex: no physical device"（同进程第二个 instance 枚举不到设备）

- 首个 draw 自测仍 PASS（in=2016 out=2016）。tex 版在 backboardd/SpringBoard 都打出
  `probe gfx: tex: no physical device` —— 同进程里 vkDrawSelfTest 的 instance/device 还活着时，
  再 vkCreateInstance + vkEnumeratePhysicalDevices 返回 count=0。
- diag785：vkSampleSelfTest 改为复用 vkDrawSelfTest 的 device/gdpa（签名 vkSampleSelfTest(device, gdpa)）。

### 8.43 ★ diag785：采样版自测也通过（tex: in=2016 out=2016 other=0 failed=0）

- 复用 device 后 textured 三角正确：采样 64x64 RGBA8 OPTIMAL 纹理经 combined image sampler → 三角内
  恰为纹理绿、外为蓝。
- ⇒ 最小 v9：draw ✓、texture() 采样（OPTIMAL 小图）✓、混合未测、双 attachment 未测、大图未测；
  CA 合成仍有 fault。剩下差异候选：**host-import / linear（buffer-backed / IOSurface / YCbCr）纹理**、
  混合、memoryless 第二 attachment、1600x2560 大目标、多 draw。
- diag786：把自测纹理改成 VK_IMAGE_TILING_LINEAR（CA 的 600x600 "nocopy" 图层和 YCbCr 壁纸都是
  host 导入/linear 一类的 backing）→ 看采样 linear 纹理是否就 fault。

### 8.44 diag786：LINEAR 纹理采样也通过；diag787 测 host-import 纹理

- diag786：`probe gfx: tex: in=2016 out=2016 other=0 failed=0`（纹理改 VK_IMAGE_TILING_LINEAR 后仍全对）。
  ⇒ draw ✓ / OPTIMAL 采样 ✓ / LINEAR 采样 ✓ / （fail 数仍 2，自测无附加 fault）
- diag787：自测再加 **VK_EXT_external_memory_host 导入的 host 内存纹理**（64x64 RGBA8 线性、
  posix_memalign 65536 对齐、内容全绿、VkImportMemoryHostPointerInfoEXT 绑 Image）→ 采样出绿色？
  （CA 的 600x600 "nocopy" 图层与 YCbCr 壁纸就是 host-import 图像，这是与已通过的最小测试最大的差异）
- 注意：vkDrawSelfTest 的 instance 创建现在尝试启用 VK_EXT_external_memory_host，失败则回退不启用。

### 8.45 diag787：host-import 自测打 "host: no vkGetMemoryHostPointerPropertiesEXT"（取不到函数指针）

- draw/tex 自测仍 PASS；host 版：backboardd/SpringBoard 都打 `probe gfx: host: no vkGetMemoryHostPointerPropertiesEXT`。
- 可能原因：该函数在此驱动里要从 gipa(instance) 取（不是 gdpa(device)），或 instance 启用
  "VK_EXT_external_memory_host" 失败后走了回退（未打日志，无从确认）。源码里确实有
  panvk_GetMemoryHostPointerPropertiesEXT（panvk_device_memory.c:551）与 EXT_external_memory_host 声明。
- 下一步：自测里改用 gipa(instance, "vkGetMemoryHostPointerPropertiesEXT")，并记录 instance 带扩展创建
  的返回码；确认扩展在 vkEnumerateInstanceExtensionProperties 里。

### 8.46 diag788：host-props 改从 instance proc addr 取 + 打印启用扩展的结果

- 自测现在打 `instance with VK_EXT_external_memory_host=<r>` 与 `host-props fn=<ptr>`，
  host 测试优先用 gipa(instance,"vkGetMemoryHostPointerPropertiesEXT")（gdpa 兜底）。
- 若 r = -3（VK_ERROR_EXTENSION_NOT_PRESENT）⇒ ICD 的 instance 层没广告该扩展，host import 在
  metal2vulkan 里走的是别的通道（native_mali_import_host/d2ih），需要换测法。

### 8.47 ★ diag788：host-import 纹理采样也通过（host: in=2016 out=2016 other=0）

- `instance with VK_EXT_external_memory_host=-7`（VK_ERROR_EXTENSION_NOT_PRESENT：instance 层不广告该扩展，
  走回退），但 `host-props fn` 非空（instance proc addr 仍给函数），host import 纹理
  （VK_EXT_external_memory_host + VkImportMemoryHostPointerInfoEXT，64x64 线性全绿）采样**全对**。
- 累计已排除：clear/draw ✓、OPTIMAL 采样 ✓、LINEAR 采样 ✓、host-import 采样 ✓（fault 数仍 2，
  自测不产生额外 fault）。
- diag789：两个自测管线改为**开混合**（SRC_ALPHA/ONE_MINUS_SRC_ALPHA）——CA 里 fault 的 draw 全是
  bl=1（Bsov）的混合 draw，不 fault 的（纯色填充）是 bl=0；这是剩余最大差异面之一。

### 8.48 diag789：开混合的自测也全对

- 两个自测管线改为 blendEnable=TRUE（SRC_ALPHA / ONE_MINUS_SRC_ALPHA）：in=2016 out=2016 other=0，
  tex/host 也全对；fail 仍 2 次（无附加 fault）。
- 累计排除：clear/draw、OPTIMAL/LINEAR/host-import 采样、混合。
- diag790：draw 自测的目标改成 **1600x2560**（合成 pass 的真实尺寸，约 16000 个 16px tile），
  回读按 64x64 网格采样核对（预期 64 列/行的三角划分）。

### 8.49 diag790/791：大目标 1600x2560 的判定式写错了（gx+gy 只对正方形网格成立）

- diag790 报 `in=2016 out=3238 other=1274 failed=1`：但 1600x2560 时 ncols=64、nrows=102，
  `gx+gy < ncols-1` 不是 tri.vert 画的半平面（NDC (-1,-1)(1,-1)(-1,1) ⇒ **x/W + y/H < 1**）。
  判定式错误，不是渲染错误（tex/host 仍全对）。
- diag791：改成 `lhs = gx*nrows + gy*ncols` 与 `rhs = ncols*nrows` 比较，边缘留一格带宽；
  用 64 列采样网格（step=W/64=25）核对。

### 8.50 diag791：1600x2560 全屏目标也 PASS（in=3277 out=3112 other=0）

- 修正判定式后大目标自测通过 ⇒ 大图/多 tile 渲染没问题。
- 已排除：clear/draw、OPTIMAL/LINEAR/host-import 采样、混合、1600x2560 目标。
- diag792：tex 自测的 render pass 改成**双 color attachment**（c0 = 目标、c1 = 第二个 RT，
  DONT_CARE 加载/存储、shader 不写）——复刻 CA 合成 pass 的 c0 + memoryless c1 布局。

### 8.51 diag792：双 color attachment（c0 + 第二个 RT）也通过

- tex 自测 render pass 改 2 个 color attachment（c1 = 第二 RT，DONT_CARE load/store、shader 不写，
  模拟 CA 的 memoryless c1）：`tex: in=2016 out=2016 other=0` 仍全对。
- 注意本次跑 d2sub fail = 3 次（此前都 2 次），但自测本身仍通过；暂不归因（需下轮复核）。
- 已排除：clear/draw、OPTIMAL/LINEAR/host-import 采样、混合、1600x2560 大目标、双 attachment。
- diag793：tex 自测在同一 pass 里连发 **15 个 draw**（CA 合成 pass 就是 draws=15）。

### 8.52 diag793：同一 pass 15 个 draw 也通过（fail 回到 2 次）

- tex 自测一 pass 连发 15 个 draw：`tex: in=2016 out=2016 other=0`，整跑 fail=2（792 的 3 次是偶发）。
- 已排除：clear/draw、OPTIMAL/LINEAR/host-import 采样、混合、1600x2560、双 attachment、多 draw(15)。
- diag794：tex/host 自测纹理改成 **600x600（非 2 的幂）**——CA 的 image-client-storage 图层正是 600x600。

### 8.53 ★ diag794：600x600 下 tex 通过，但 host-import 600x600 出现 21 个错像素（首个真信号）

- `tex: in=179700 out=179700 other=0`（panvk 分配的 600x600 纹理采样全对）
- `host: in=179679 out=179700 other=21 failed=1` —— host-import 的 600x600 纹理**错了 21 个采样点**
  （179679+21 = 179700，即三角内的 21 个点没采到绿色）。64x64 时 host 是全对的，600x600 才错。
- 假设：host-import 图像的**行 pitch/对齐**（600*4=2400 字节，非 2 的幂、非 64 对齐）在 descriptor
  或 bind offset 上处理不对；也可能与 NPOT 尺寸的 tiled/linear 描述有关。
- diag795：把前 8 个错像素的位置和值打出来（边缘 vs 分散），定位是行对齐错位（整行/条带）还是零星。

### 8.54 ★ diag795：出现 `raw=0 ch=0` 的 d2sub fail（9 次，无 fault 位）——提交未被等到完成；600x600 host 这次全对

- diag795：`in=3277/3112`、`tex: 179700/179700`、`host: 179700/179700` 全对 ⇒ 794 的 21 个错像素是**间歇性**的
  （同一二进制、同一参数），不是确定性的布局错误。
- 但整跑 d2sub fail 从 2 涨到 **9**：新增的 7 次是 `raw=0 jsst=5 st0=5 st1=5 ch=0`（**JOB_INT 无 done/fault 位、
  chain 状态 0**），并且都紧跟在自测提交之后（backboardd pid=56 与 SpringBoard pid=28 都有）。
  `d2cj 0 va=2614a80 ty=9 st=0` —— 作业头状态 0（未开始）。
- 含义：这些提交**没有被执行/没等到完成**（我们的 submitAndWait 在 2s 内既没看到 doneBit 也没 faultBit 就返回
  false）。很可能是自测与 CA 的提交在共享 job slot 上互相覆盖：我们在 `submitAndWait` 里对 slot0/slot1 的
  JOB_INT 与 JS_CONFIG 的读写是全局共享的，而 backboardd 的 CA 提交与自测提交会**交错**。
- 这条线索比"错 21 像素"更重要：**我们的驱动把两个客户端的提交混在同一个 slot 上、并清掉对方的 JOB_INT**。
  CA 自己的 fault（ch=48/5b）可能也源于此：自测/其它进程的提交把 slot 状态改掉。

### 8.55 ★★ 根因候选（diag795 铁证）：mapRangePages 把 getPhysicalSegment 失败的页写成 PTE→物理 0

- diag795 的 9 次 `raw=0 ch=0` 全部带 `d2mmu st=c002c3 fa=013798b00`：
  **0xC2 = TRANSLATION_FAULT_2**，故障地址 0x13798b00 落在 host-import 区
  （`d2ih ok addr=106011000 bytes=16384000 va=1110000` → VA 0x1110000..0x20B0000，
   0x13798b00-0x1110000 = 0x268b00，恰在其内）。
- 代码：`MaliAs::mapRangePages()` 对每个 4 KiB 页调用 `getPhysicalSegment(i*0x1000)`，
  **不检查返回值**：失败（import 的 descriptor 有洞 / 段结束）时写
  `(0 & ~0xfff) | 0x2c1 = 0x2c1` ⇒ 该 VA 映射到**物理 0**，GPU 一读就 TRANSLATION_FAULT。
  这也解释了 794 那 21 个间歇错像素（错误页被采样的概率随运行变化）。
- 修复（diag796）：mapRangePages 返回坏页数，坏页写 PTE=0（不映射）并在 alloc/import/map 三处打
  `d2bad ...` 日志；同时让上层可见问题规模。

### 8.56 ★★★ 完整根因链（diag796）：释放 BO 不清 PTE + 映射失败写物理 0 → GPU 命中已释放的 tiler heap

- diag796 的 12 次 `raw=0 ch=0` 全带 `d2mmu st=4c002c3 fa=014b48180`（0xC2 TRANSLATION_FAULT_2）。
- 该地址 = `md heap real 8388608 va=14b48000` 的 **+0x180**（某进程的 tiler heap 起点）。
  但 fault（日志 1755 行）**早于**该 heap 的创建（2561 行）⇒ GPU 命中的是**更早一个已释放的
  heap VA**（VA 被复用前的旧映射）。
- fault 时 tctx/heap 描述符指向的却是 `0x09f70000` 那个 heap（d2dh base=09f70000）——
  **两个不同进程的 tiler heap 交错**：backboardd 与 SpringBoard 各有一份 heap，而 GPU 上执行的是
  另一方的 tiler ctx 里残留的 VA。
- 代码层两个缺陷：
  1. `MaliAs::mapRangePages()` 对 `getPhysicalSegment` 失败的页写 `(0&~0xfff)|0x2c1` → 映射到**物理 0**（diag796 已修：坏页留空并计数）。
  2. `MaliAs::freeVa()` **只清 VA 位图、不清 PTE** → 释放后的 VA 仍指向旧物理页（脏读），
     或被下一次映射覆盖成物理 0（translation fault）。**diag797 修复：释放时清 PTE + flushTlb**。
- 这两条合起来解释了此前所有现象：间歇错像素（脏读）、`raw=0` 提交（tiler fault）、
  polygon list 只有零星内容、以及 CA 合成 draw "不落像素"。

### 8.57 ★★ diag797/798：真 fault 后我们没有复位 job slot —— 之后所有提交 raw=0（作业不跑），黑屏的直接机制

- diag797：10 次 fail 里 2 次是真 fault（ch=48/5b），其余 8 次 `raw=0 ch=0`，且这 8 次**全部**带
  `d2mmu st=c002c3 fa=013b98b00`（TRANSLATION_FAULT_2，指向某 heap 的 +0x180；该 heap 在 fault 之后
  才创建，说明命中的是更早释放/未映射的 VA）。
- 关键机制：**kbase 在 job fault 后会复位该 job slot**（HARD_STOP → 等 JS_STATUS 的 ACTIVE 位清零 →
  清 JOB_INT），我们的驱动从没做。于是 slot 停在 fault 态：之后每次提交 `JOB_INT` 既无 DONE 也无
  FAULT（raw=0），**作业根本不执行** —— 合成 pass 从此不再运行，面板保持黑（red-clear 时保持红）。
- 这解释了 diag764 的"红屏但 draw 不覆盖"：真 fault 发生后，后续合成 pass 全部 raw=0 未执行。
- diag798 修复：submitAndWait 在 fault 时 HARD_STOP 该 slot、等 ACTIVE 清零、JOB_INT_CLEAR、NOP，
  并打 `d2slot reset slot=.. raw=.. st=..`。

### 8.58 ★★ diag798：fault 与 raw=0 全部归零（slot 复位生效）；794 的 21 错像素证实是光栅化边缘

- diag798：`d2sub fail` **0 次**、`d2mmu` **0 条**、出现一次 `d2slot reset slot=0 raw=10000 st=5`
  （slot 被正确复位并继续服务）。⇒ "一次真 fault 把 slot 打死、之后所有提交 raw=0" 的死锁已解除。
- 但面板仍黑（dscan px0=0，gop frame nz=0/64，wb id=1/2 nz=0）：合成 draw 是否执行/是否落像素是下一层。
- 另外：`[PosterBoard] host px (0..5,593..594)=00ff0000 want ff00ff00` —— 错像素全在
  **x+y≈599 的对角边缘一行**，值是清除色（蓝）⇒ **三角边缘那一行没被光栅化**（边缘规则），
  不是 host-import 内容错。tex 版同条件全对是边缘带恰好没采样到。
- diag799：自测判据把对角边缘带放宽到 2 像素（`x+y` ∈ [W-3, W+1] 跳过），消除这个假阳性。

### 8.59 ★ diag799：自测边缘判据修正后全对；CA 的 fault 地址 = 另一个 heap 的 +0x180（跨进程 VA 复用）

- diag799：`probe gfx: tex/host in=178503 out=178503 other=0 failed=0`（放宽边缘带后无假阳性）。
- CA 侧 12 次 fail，全部 `d2mmu st=c002c3 fa=013798180`；`md heap real 8388608 va=13798000` 在
  **fault 之后**才创建（1536/1586 vs 2929 行）⇒ GPU 访问的是"未来才会分配"的 VA，即 tiler ctx 里
  残留着**别的进程 heap 的指针**（VA 空间在进程间共享，freeVa 现在清 PTE ⇒ 变成 translation fault；
  此前不清 PTE 则读到别人的物理页 = 间歇错像素）。
- `d2slot reset` 出现 2 次（798 的复位生效），但 fault 仍在 ⇒ 仅停 slot 不够。
- **参考实现**（linux-panfrost `panfrost_device.c:497`）：`JOB_BUS_FAULT` 明确需要 **GPU reset**
  （注释："future fragment jobs may hang"）；MMU fault 路径也是整机复位。
- diag800：fault 后追加 `gpuSoftReset(g)` + `gpuPowerOn(...)`（boot-arg `mali-no-soft-reset=1` 可关，
  便于 A/B），日志 `d2slot reset ... sr=0/1`。

### 8.60 diag800：软复位把 MMU fault 从 12 降到 4，但会踩到并发进程（SpringBoard 自测全错）

- `d2slot reset slot=0/1 ... sr=1` 出现 5 次（软复位生效）；`d2mmu st=c002c3` 12→4。
- 但 `[SpringBoard] probe gfx: in=0 out=0 other=6389 failed=1`（复位打断了它正在用的 GPU 状态），
  且新增 `raw=0 jsst=5 st0=0 st1=0` 形态（复位后 slot 状态被清零）。
- fault 链（1731 行）：tctx→heap desc base=**0x09a10000**，而 fault 地址 0x13798b00 属于
  **heap 0x13798000**（另一个进程的）。⇒ backboardd 的 fragment job 带着**别的进程 heap 的指针**。
- 方向：根因是**跨进程 VA/BO 表共享**（内核 `bo[]`/`allocVa` 全局 + shim `g_bos` 进程内），
  panvk 缓存的 tctx 在 VA 复用后指向新主人。修复选项：
  1) 每 client 独立 VA 分区（已加 `allocVa(len, lo, hi)` 参数，待接线）；
  2) BO 释放时把 VA 标记为"毒化"一段时间再复用（kbase 的 VA quarantine）；
  3) panvk 侧在 batch 复用时重建 tctx（Mesa 侧）。
- 软复位保留但**仅限 fault 且无并发**时执行（避免打断别的进程）；优先做 (1)/(2) 从根上消除 fault。

### 8.63 ★ 回退 diag801（每 client VA 切片）——该内核启动后设备 USB 失联 1h50m

- 事实：diag800 内核 12:11 启动 → 12:22 正常自动复位 → 12:26 回 Android；
  diag801 内核 12:31 启动后**再没回到 fastboot**，且 Windows 侧 Apple(05AC)/MediaTek(0E8D) 的
  USB 枚举**全部消失**（13:05–14:24 持续）。
- 判定：diag801 的 VA 切片改动使内核在早期（USB/IOKit 起来之前）崩溃或卡死。
  已 `git revert` 两个 diag801 提交（3a2c2f3、2625c1e），内核回到 **diag800 行为**：
  保留 mapRangePages 坏页不映射、freeVa 清 PTE、fault 后 slot 复位 + 软复位；
  仅去掉 VA 切片（allocVa 保留 lo/hi 参数但调用点用默认全域）。
- 重新打包为 **diag802**（`diag802-vendor_boot.img`，14:2x）。
- **待办**：设备重新上电/插线后，先刷 diag802 确认能正常启动与自动复位，再继续查
  "跨进程 tiler ctx 指向别的 heap"（换更安全的手段：VA quarantine 或 Mesa 侧 batch 复用重建 tctx）。

### 8.64 diag803：VA quarantine（默认关闭，boot-arg 开启）

- `MaliAs` 增加 64 项释放 VA 的隔离环：`freeVa` 记录被释放的范围，`allocVa` 跳过仍在其内的地址。
  目的：不让"别的进程还缓存着指针"的 VA 立刻被新 BO 复用（diag797-800 的根因）。
- **默认关闭**：`mali-va-quarantine=1` 才生效 —— 默认内核与已验证能启动的 diag802(diag800 行为) 完全一致，
  避免重演 diag801 那种"改动导致 USB 失联"的风险。
- 设备仍 USB 失联（15:27 仍 0 枚举），需人工上电/插线；恢复后先刷 diag802 确认启动，
  再用 `mali-va-quarantine=1` 做 A/B。

### 8.65 复位流程核查：代码未动，"卡一下午"是 diag801 内核早期崩溃

- 用户手动重启到 fastboot 后，diag802（回退版）17:54:44 刷入并正常启动（iPadOS 中，等自动复位）。
- **核对**：`package/MtTouchSpi.cpp`（自动复位 auto-bcb 所在）自 diag724 提交后 **零改动**
  （`git diff c9f94ba -- package/MtTouchSpi.cpp` 为空）；最近 20 个提交只动过 `package/NativeMali.cpp`。
- 因此 13:05–17:52 的"卡一下午"不是复位流程坏，而是 **diag801 内核在 USB/IOKit 起来之前就卡死**，
  自动复位依赖的内核 tick 根本没跑起来。
- 结论：保持"每次改动都先确保默认配置与已验证内核一致"的原则（diag803 的 quarantine 因此默认关闭）。

### 8.66 diag802 复核（回退后设备正常）+ diag803 quarantine A/B

- diag802（= diag800 行为）：正常启动、正常自动复位、日志取回。12 次 fail 中**只有 1 次真 MMU fault**
  （`fa=0x13b98b00`，仍是"另一个 heap 的 +0x180"），其余 11 次是软复位后的 `st0=0 st1=0 ch=0` 残留形态。
  自测 draw/tex 全对。
- diag803：boot-arg `mali-vaq=1` 打开 VA quarantine（`mali-va-quarantine` 因 cmdline 1002>1000 改成 `mali-vaq`）。
  默认（不带该 arg）仍与 diag802 完全一致，无启动风险。
- A/B 关注：那次 `fa=0x13b98b00` 是否消失、fail 次数是否下降。

### 8.67 diag803 quarantine 无效 + diag804 修复"软复位后 GPU 不上电"

- diag803（`mali-vaq=1`）：fault 仍在（`fa=0x1d874180`，仍是"另一个 heap"的 +0x180），fail 12 次，
  SpringBoard 自测反而全错 ⇒ **quarantine 不是解法**（VA 复用不是唯一路径，或指针来自更早的记录）。
- 新 bug（diag802/803 共有）：软复位后 `st0=0 st1=0 raw=0` —— 因为 `gpuPowerOn` 用的是**复位后**读到的
  `l2/shader/tiler`（复位后这些寄存器为 0），于是写入 0 掩码、GPU 再没上电。
- diag804：**先读** l2/shader/tiler，再 `gpuSoftReset`，再 `gpuPowerOn`（用保存值），并打
  `d2slot power l2=.. sh=.. tl=.. ok=..`。

### 8.68 diag804：软复位上电修复生效（ok=1），剩余 fault 是"过期 tctx 越界写 heap 之外"

- `d2slot power l2=1 sh=5 tl=1 ok=1`：复位前保存的电源掩码正确，GPU 重新上电成功（修掉 diag802/803 的
  `st0=0 st1=0`）。slot reset 8 次，SpringBoard 自测在复位后仍全错（软复位打断并发客户端）。
- 剩余 fault：`fa=0x188c4b00`，**不属于任何已记录的 BO/heap/import**（脚本核对：NONE）。
  fault 时 tctx 自洽（polygon list 0x137fc300 在自己的 heap 0x13680000 内，d2dh 的 top=0x137fb680 正确），
  但 tiler 写到了 heap 外 ~82 MB ⇒ **GPU 用的是过期的 tiler 上下文/堆描述符**（来自更早的提交或另一进程）。
- 关键判断：这已不是页表映射问题（我们已修好坏页/释放 PTE），而是 **panvk 侧 tctx 复用**：
  某个 batch/desc 被复用或跨进程复用时，tctx 里的 heap 描述符/state 没有重新生成。
- 下一步（安全、不动启动路径）：
  1) Mesa 侧：`panvk_cmd_prepare_tiler_context` 在 **每次 submit 前**强制重写 heap_desc 与 ctx_descs
     （现在只在 `batch->issued` 时重写），并加日志确认；
  2) 或先验证：同一进程里连续两个 pass 的 tctx 是否指向同一 heap（日志已可看）。

### 8.69 diag805：给 MMU fault 加"故障地址属于谁"的判定（纯日志，无行为改动）

- 在 `d2mmu` 打印后新增 `d2fa <addr> inside <bo>/none`：遍历 BO 表判断故障 VA 是否落在**现存（已映射）**的
  BO 内。`inside N` = GPU 走到一个活着但没有 PTE 的页（映射缺失）；`none` = 指向已无人拥有的 VA
  （过期指针，diag797-804 的形态）。
- 纯诊断：不改任何分配/提交行为，默认内核与 diag804 一致。

### 8.70 diag806：软复位后重新编程 MMU —— **恢复生效**（里程碑）

- 背景（diag805 结论）：软复位把 GPU 停下后**没有任何作业再执行**（`raw=0`、无 DONE/FAULT、`st0=0 st1=0`）。
  原因：GPU 软复位会清掉 AS_TRANSTAB/MEMATTR，旧代码只在 `ensureAs()` 首次映射时写一次。
- 修复（diag806，package/NativeMali.cpp）：把设备级恢复从自由函数 `submitAndWait` 移到
  `MaliDevice::submit`（它拥有 `as`），顺序对齐 linux-panfrost `panfrost_device_reset`
  （panfrost_device.c:510）：quiesce（JS_COMMAND_NEXT=NOP、JS_COMMAND=SOFT_STOP、等 JS_STATE）→
  `gpuSoftReset`（**复位前**保存 l2/shader/tiler）→ `gpuPowerOn(保存值)` → `mmuProgram(as.tabPhys(0)|0x7, ...)`
  → `JOB_INT_CLEAR`。boot-arg `mali-no-soft-reset=1` 仍可退回 diag800 行为。
- **实测（diag806）**：`d2slot recover l2=1 sh=5 tl=1 ok=1 tt=e57e007` —— 复位后 AS_TRANSTAB 确实重新写回
  （`tt=e57e007`），且复位后作业**继续执行**（`status: L lin 3/0/0 sh 23 cp 60`，diag805 是 raw=0 永远不动）。
  `dscan ... nz=32768/32768 bright=4121 px0=ff00ff00`：扫描缓冲里已有渲染内容（自测图案）。
  自测：backboardd draw/tex 通过、SpringBoard draw/tex/host **全通过**（host in=178503 out=178503 other=0）。
- 仍存的 fault：`st=0xc002c3 fa=0x2121f180`（`0xc002c3` = exception 0xC3 = TRANSLATION_FAULT_3，
  **可解析页 fault 类**（`0xC3 & 0xF8 == 0xC0`），access READ，source id 0xC0）。
  `fa = 0x2121f000 + 0x180`，而 `0x2121f000` 是**另一个进程的 8 MiB tiler heap**（`md heap real 8388608 va=2121f000`）；
  fault 时 `d2fa none`（该 heap 已释放）。即 GPU 在 tctx 指向的 heap 被释放后仍去读它。
- 新的失败形态（diag806 后半段）：`raw=0 jsst=5 st0=0 st1=0`，**无中断** ⇒ 旧代码不会触发恢复，
  GPU 从此刻起彻底不执行（面板黑）。这是 diag807 要修的：把"既无 DONE 也无 FAULT"视为挂起，
  走同一套 quiesce+reset+MMU 恢复（参考 panfrost_job.c:697-709 的 timeout→device_reset）。
- 诊断增强（diag806 起）：`d2fr <fa> freed|unrec <idx> <base>+<pages>`（对照 freeVa 环形记录）、
  `d2fn <fa> near va=.. len=.. d=..`（最近的存活 BO 及其距离），用于确认 fault VA 是否刚被释放。

### 8.71 diag807：挂起检测生效 —— fail 12→5、真 MMU fault 归零、四进程自测全过

- 改动：`submitAndWait` 在"既无 DONE 也无 FAULT"（`raw=0`）时判为挂起（`d2hang` 打印
  `jsstate`/`gint`），交由 `MaliDevice::submit` 的 quiesce+reset+MMU 重编程恢复；`gpuSoftReset` 同时
  重开 MMU 中断（MMU_INT_CLEAR/MASK = ~0，对齐 panfrost_mmu.c:339-343）。
- **实测**：
  - `d2hang slot=0 raw=0 jsst=5 jsstate=0 gint=600` —— 检测到"GPU 空闲(jsstate=0)却无作业中断"的挂起。
  - `d2slot recover ... ok=1 tt=654d007` —— 每次恢复后 AS_TRANSTAB 都写回。
  - `d2sub fail` 从 **12 降到 5**，且 5 次全是挂起形态，`d2mmu st=0 fa=0`（**真 MMU fault = 0**）。
  - 所有 vtc/tiler 作业 `ch=1`（正常完成），`status: L lin 3/0/0 sh 23 cp 63`。
  - **自测：backboardd / SpringBoard / PhotosPosterProvider 三个进程的 draw/tex/host 全过**
    （host in=178503 out=178503 other=0；diag806 时 SpringBoard 因复位打断而全错，现已不出现）。
- 结论：**fault/挂起路径已闭环**。剩下的黑屏是**内容源**问题（与 fault 无关）：
  - `samp tex 600x600 fmt=80 nz=0/9728`：CA 图层纹理全零（合成采到黑）；
  - `wb id=9 nz=66065 rgb=0 mid=ff000000`：YCbCr convert 输出 **alpha=ff 但 RGB=0**（源 id=8 有内容）。
- 下一步：查内容源（convert 的 RGB=0 / CA 图层全零），见 8.20-8.28 的历史结论。

### 8.72 diag808：compute→storage image 自测**通过**；MMU 中断轮询抓到真 fault

- 新增（插件）：`vkComputeSelfTest` —— 主机填绿的 LINEAR 纹理 → compute `texelFetch` → `imageStore`
  到 OPTIMAL 的 rgba8 storage image → 传回读。**三个进程全部 `comp: green=4096 zero=0 other=0
  first=ff00ff00 failed=0`** ⇒ **v9 上 compute 采样纹理 + 写 storage image 全链工作**。
  （历史 §8.20 的"compute 写 storage image 全局失败"因此被**证伪**，至少对单纹理采样+存储写成立。）
- 新增（内核）：`submitAndWait` 同时轮询 MMU_INT（0x2000），只把**非零 AS_FAULTSTATUS** 当真 fault
  （对齐 Mali.cpp:1857 的厂商判定）。diag808 抓到：
  `d2mmuirq raw=1 st=4c002c3 fa=0x13b98b00`、`st=c002c3 fa=0x1777c180`、`st=c002c3 fa=0x2ca02180`
  —— 这些此前表现为"挂起（raw=0）"，现在被正确识别为页 fault 并走 quiesce+reset+MMU 恢复
  （`d2slot recover ... ok=1 tt=1918b007`）。`d2sub fail` 仍 5 次。
- fault 地址规律（diag808）：**全是某个 8 MiB tiler heap 的基址 + 小偏移**
  （0x13b98000+0xb00、0x1777c180→heap 0x1777c000、0x2ca02180→heap 0x2ca02000）；
  且 `md heap real 8388608 va=13b98000` 出现在 fault 之后 ⇒ **GPU 在旧 heap 被释放/复用后仍在读它**
  （陈旧 tctx 指针），与 §8.68 结论一致。
- 诊断缺口（diag809 修）：fault 路径先清 MMU_INT 再打 `d2fa/d2fr`，寄存器已读 0 ⇒ 记录
  `gLastMmuFaultVa/St` 再清，sSubmit 用记录值做 d2fa/d2fr/d2fn（`d2mmulast` 行）。
- 插件同时新增 `pass-target-plain`（非 IOSurface 颜色附件也记录）与 `vkCompBufSelfTest`
  （storage buffer 读 → imageStore，正是 YCbCr convert 的形状）留待 diag809 观察。

### 8.73 ★★★ diag809：纹理采样+storage 写全过；**storage buffer 读全零**（= YCbCr convert 的形状）

- `vkComputeSelfTest`（纹理→storage image）三进程全过：`comp: green=4096 zero=0 other=0 first=ff00ff00`。
- 新增 `vkCompBufSelfTest`（storage buffer 读 → imageStore，正是 convert 的绑定形状）：
  **`compb: green=0 zero=4096 other=0 first=00000000 failed=1`** —— buffer 读全零。
- 注意 confound：该测试用**主机映射**填 buffer；convert 实际用 `vkCmdUpdateBuffer`（GPU 侧 compute fill，
  ycbcr.rs 的 staging 路径）。diag810 加 `compu` 变体（vkCmdUpdateBuffer 填 → 同一 dispatch）区分
  "SSBO 读坏" 与 "主机写不可见"。
- 其余：fault ownership 探针生效（`d2mmulast st=c002c3 fa=13798180`，
  `d2fn ... near va=13638000 len=160000 d=160180` —— fault VA 落在 import 尾部附近）；
  `pass-target-plain` 显示 CA 确实有大量非 IOSurface 颜色附件（776x24 / 631x339 / 1600x2560 等），
  其中 **1600x2560 出现 29 次**（带 store=1 的 14 次）—— 需与 surface pass 的 14 次区分（可能是 shadow 目标）。
- 失败 6 次（fault 后已正确恢复，`tt` 每轮重编程）。

### 8.74 ★★★ diag810：SSBO 读**正常**（compu 绿）；主机映射写对 GPU 不可见（compb 零）

- 三进程一致：
  - `comp:  green=4096` —— 纹理 → storage image ✓
  - `compb: green=0 zero=4096` —— **主机映射填**的 SSBO → 读回零
  - `compu: green=4096` —— **vkCmdUpdateBuffer 填**的 SSBO → 读回绿 ✓
- ⇒ **SSBO 读路径本身正常**（vkCmdUpdateBuffer 是 GPU 侧 compute fill，读得回绿）。compb 的零是
  **主机映射写对 GPU 不可见**（slab 子分配的 CPU 视图与 GPU PTE 虽是同一物理页，但非一致缓存，
  主机写需要显式 flush；我的测试没 flush）。
- **这推翻了"convert SSBO 读坏"的假设**：convert 用 `cmd_update_buffer`（shape）+ `cmd_copy_buffer`
  （surface bytes → staging），都是 GPU 侧写，读应正常。
- **新的重要发现**：主机映射写 slab BO 对 GPU 不可见 ⇒ CA 的 "nocopy" 图层纹理（host buffer +
  shadow 拷入）若由 **CPU** 写、再由 GPU 采样，就会读到旧/零数据。这是 600x600 图层 `nz=0` 的一个
  可能解释（若 CA 用 CPU 写图层 backing）。下一步 diag811：加 `cmdcopy` 变体（vkCmdCopyBuffer 填，
  = convert 的 surface→staging 路径）+ 在 shim 的 map 后加 flush 测试。
- 其它：fails 8（均正确恢复），`dswap sub=17 xfer=17`（送显正常，内容黑）。

### 8.75 diag810 后的综合判断：驱动层已无可疑；剩余差异在 metal2vulkan 的顶点拉取

- **驱动层（原生 Vulkan）全部自测通过**：clear/draw、OPTIMAL/LINEAR/host-import 采样、混合、
  1600x2560、双 attachment、15 draws、compute 纹理→storage、compute SSBO→storage（vkCmdUpdateBuffer 填）。
- **CA 的失败 draw 走的是 metal2vulkan 的顶点拉取**（UINT4/stride16 哑元 + 着色器经描述符抓顶点，
  §8.33/8.34），而我的自测是原生 Vulkan 顶点缓冲 —— 这是唯一未覆盖的差异面。
- diag810 旁证：**主机映射写 BO 对 GPU 不可见**（compb 零、compu 绿）。若 metal2vulkan 把顶点数据/
  常量放在**主机映射**的缓冲里、由 GPU 顶点拉取读取，则 GPU 读到零 → 几何退化 → draw 不落像素。
  但 convert 的 shape/bytes 用 vkCmdUpdateBuffer（GPU 侧）所以能读（diag768 alpha=ff 佐证）。
- **下一步 diag811 方向**（二选一，先查代码再决定）：
  1. 在 metal2vulkan 里确认顶点拉取的缓冲是否用 `vkCmdUpdateBuffer`/`vkCmdCopyBuffer` 上传（GPU 侧，
     可见）还是主机映射写（可能不可见）；若是后者，改成 GPU 侧上传；
  2. 或在 shim 的 `DRM_PANFROST_SYNC_BO` 里真正执行 cache flush（现在是 no-op），让主机写的
     `vkFlushMappedMemoryRanges` 生效。
- 交付状态：fault/挂起恢复闭环（fails 全部正确恢复，`tt` 每轮重编程），送显链路正常
  （`dswap sub=17 xfer=17`），四进程自测全过。a 槽未动、自动复位正常。

### 8.76 diag811：主机映射写 + 显式 flush 仍不可见（SYNC_BO 是 no-op 坐实）

- 在 compb 测试里加 `vkFlushMappedMemoryRanges`（主机写后显式 flush）：
  **`compb` 仍 green=0 zero=4096**，`compu`（vkCmdUpdateBuffer）仍 green=4096。
  ⇒ shim 的 `DRM_PANFROST_SYNC_BO` 返回 0 不做任何 cache 维护（"cache maintenance happens at
  submit time"），而内核 `storeAll()` 的 `kIOMemoryIncoherentIOStore` **没能让 CPU 映射的脏行对
  GPU 可见**。**主机映射写 slab BO 对 GPU 不可见**坐实（至少对非一致内存 + 当前 map 属性）。
- 其余与 810 一致：fails 8（含 2 次 `4c002c3`、1 次 `c002c3` 真 fault、3 次 `1c2` 残留状态、
  8 次 `st=5`），全部 `ok=1 tt=1604b007` 恢复；`dswap sub=17 xfer=17`；`dscan dark`、
  `gop px0=0`、合成采样 600x600 `nz=0` 不变。
- **重要推论**：CA 图层若由 CPU 写 backing 再由 GPU 采样（nocopy 路径），内容就到不了 GPU。
  但 metal2vulkan 运行时对**自己的** mapped 写是 flush 的（buffer.rs："the host reaches is cleared
  through its mapping"），且 GPU 侧上传（vkCmdUpdateBuffer/CopyBuffer）正常 —— 所以 convert 的
  shape/bytes 没问题，CA 图层的问题更可能在"生产者进程/写入时机"而非驱动。
