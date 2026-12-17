# 纹理预览工作集估算与准入

2026-12-16。状态：实现与局部 Debug 验证完成。证据目录：`F:/AiluEngine/TestArtifacts/PS16-13/`。

## 问题与分析

上一轮 7 张 The Shed 实际纹理批次只有一个活动请求。4K 源图的旧估算为每源像素 32B、每输出像素 64B，再加两倍文件大小，
计 532–669MiB，全部超过 256MiB 普通额度而独占。CPU 预览完成后仍持有整份估算直到释放票据，实际只有约 1.33MiB 的像素结果。
这把不同生命周期的存储混在一个重量里，既高估整数预览过滤的工作集，又让已经销毁的解码临时内存继续阻挡新任务。

PNG/JPEG 当前使用 WIC，不是 stb_image。`LoadSourceImage` 先得到 RGBA8 TextureArtifact，再复制到 DirectX ScratchImage；
两份显式源缓冲同时存在，4K 共约 128MiB。整数 area 缩图只读取 RGBA8 源图，不再制造旧非整数 filter 的整图 float 中间存储。
缩图后源 ScratchImage 被释放，再处理小图 mip 和 artifact。WIC 内部临时缓冲没有统一可证明上界，不能把 128MiB 当进程峰值。

## 峰值测量方式

保留优化前 DLL 和带内存门禁的 probe 到 `baseline-runtime/`。每张纹理启动独立 CPU-only AssetSystem 进程，
在初始化后写 `memory-ready.json`，外部监控读取基线、写 `memory-go`，按约 2ms 节奏观察进程私有提交与工作集，
并使用 Windows `PeakPagefileUsage` / `PeakWorkingSetSize` 的生命周期 high-water 捕获采样间隙的瞬时峰值。
进程内也记录每批前后计数。先前未门禁的三次准备进程作为补充，正式逐项结果用门禁后的单次准备。

需要区分绝对进程峰值、相对门禁时的增量和算法显式缓冲。门禁之后仍可能发生首次 WIC/worker/运行库初始化，
因此增量包含初始化漂移、allocator/codec 与结果引用，不是纯 codec malloc 的精确测量，也不构成所有输入的上界。
逐项 4K 源的相对 private high-water 增量约 148–229MiB，绝对 private 峰值约 470–507MiB；
1K 首次任务增量约 69MiB，说明不能只由像素数反推共享初始化成本。详细原始计数保存于 `baseline-gated/memory.json`。

## 优化机制与原理

只对 WIC PNG/JPEG、整数比例 RGBA8 预览采用新模型：

```text
estimate = 16 * source_pixels + 64 * output_pixels + source_file_bytes + 16MiB
```

16B/source-pixel 对两份 4B/pixel 显式源图保留一倍余量；文件项作为 codec/metadata 的保守 allowance，不代表代码显式读入整份文件。
64B/output-pixel 覆盖小图过滤/mip/增长复制余量，16MiB 固定开销避免小图仅按像素缩到很小。
非整数过滤、HDR/EXR/DDS/TGA 以及原图保持旧估算；所有 preview 至少预留 128KiB，覆盖 tiny artifact 的固定存储。
头部读取、worker 重估算和两次 SHA 全部保留；输入/文件大小溢出和 2GiB 拒绝条件仍适用。

预览普通预算调为有界 768MiB，最多四个在途任务、128 个票据。此批 4K 新估算约 290–359MiB，可并行两项，同时留有实测余量。
原图和仍持有原图额度的混合批次继续共用 256MiB；超过适用预算的请求只能在没有其他 reservation 时独占，最大 2GiB。
显式 exclusive 状态保证独占任务运行/保留期间不被后续小任务插入。调度沿用有限队列的 first-fit，不新增线程池、全局 owner 或隐式缓存。

owner 收集成功预览时，解码临时对象已经销毁，把额度降为：

```text
pixel_vector.capacity + subresources.capacity * sizeof(Subresource) + sizeof(TextureArtifact) + 64KiB
```

计容量而非 size，覆盖 vector 未使用容量；64KiB 是每票固定工程余量，不是 OS 页/allocator 的精确承诺。
若实际保留容量超过已准入 reservation，拒绝结果而不是静默超过额度。只归还临时工作集，artifact 引用一直按新额度收费到 Release/Cancel。
worker 完成到 owner 收集之间仍保守保留原工作集；不让后台线程修改 owner 的计数，取消/Unmount/Drain 的寿命契约不变。
原图 Ready 保持旧策略，避免把本轮预览优化扩展为后台加载重构。

## 工程权衡

预览预算从 256MiB 增加到 768MiB，允许更多同时存活的解码存储，用有界内存换取较短排队。
它是调度估算而非进程 private/RSS 硬限制：WIC 内部、公共初始化、allocator 保留页和外部持有的 artifact 副本仍在覆盖之外。
不降低 sRGB 线性光精度、不关闭源 proof，也不把整个 packet/源图长期缓存以回避哈希。
持续流入小请求可能使大请求等待更久，沿用的 first-fit 并非强公平调度；The Shed 有限批次需验证能自然排空。

## 验证与效果

定向 build-debug 编译链接通过，最终增量构建纳入同一收集边界只取一次时间戳的修正，避免高负载下两个取时点被抢占而破坏分段相加。
ExternalTexturePrepareSmoke 本次 107 checks、TextureExternalPreviewSmoke 310 checks 通过；checks 含轮询，不是固定用例数。
覆盖整数/非整数/原图/float 估算分支、Ready 容量与重复 tick、混合原图 256MiB、独占不被插入、运行取消与卸载/排空、两次 proof 和 sRGB oracle。

真实 7 图优化后逐项 7 次、两 worker 的两类批量 42 次、四 worker 的两类批量 42 次，共 91 次准备全部通过。
每票前后 SHA 都有观测，跨调度 artifact 字节一致，源/输出尺寸、mip、色彩类型和字节数与旧版相符；
没有记录跨二进制输出像素 hash，因此不把同版本字节对照描述成旧/新逐字节证明。过滤源码未改，独立 sRGB 数值 oracle 通过。

| 模式 | 及时 Release，三轮中位 s | 保留至压力，三轮中位 s | 峰值在途数 | 压力释放次数/轮 |
| --- | ---: | ---: | ---: | ---: |
| 旧版 A，2 workers | 9.512 | 10.211 | 1 | 6 |
| 新版 B，2 workers | 5.046 | 5.083 | 3 | 0 |
| 新版压力，4 workers | 8.295 | 6.231 | 3 | 0 |
| 旧版复核 A，2 workers | 11.816 | 未重复 | 1 | 不适用 |

这里在途数是已派发计数，包括 pool 排队；新初始准入是两张 4K 加一张 1K，2-worker 情况只有两个 pool worker 同时执行。
两 worker 的新版及时 Release 三轮为 5.021/5.046/5.079s，保留三轮 4.951/5.551/5.083s。
四 worker 及时 Release 为 5.071/8.684/8.295s，保留为 5.266/10.316/6.231s；没有证据表明更多 pool worker 在此环境稳定更快。
旧 A 初轮及时 Release 为 9.512/9.892/7.511s，末次复核为 9.833/12.409/11.816s；之前 PS16-12 旧版中位 7.868s 也保留。
系统负载和缓存不受严格控制，A/B/A 确认新版可以并行且批次能排空，不能将某个百分比包装成稳定 Release 或整场景收益。

两 worker 及时 Release 最后 boards 图准入等待中位数从 6.283s 降到 3.148s；压力保留从 8.333s 降到 3.210s。
旧版每轮需释放六张完成票据才能推动后续图，新版完整保留七张也能自然排空，总 Ready 额度仅 10.939MiB，全部 Release 后为零。
每张 512px RGBA8 artifact 的保留额度约 1.563MiB，4K peak estimate 从 532–669MiB 变为 290–359MiB；并非降低输出质量。

| 批次进程 | 门禁时 private MiB | 绝对 private 峰值 MiB | 相对增量 MiB | 估算 reservation 峰值 MiB |
| --- | ---: | ---: | ---: | ---: |
| 旧 A，2 workers | 376.06 | 527.12 | 151.06 | 669.39（旧独占） |
| 新 B，2 workers | 286.69 | 654.00 | 367.31 | 753.20 |
| 新压力，4 workers | 295.23 | 663.18 | 367.95 | 753.20 |
| 旧复核 A，2 workers | 183.72 | 333.36 | 149.64 | 669.39（旧独占） |

公共初始化基线变化很大，直接比较绝对 private 会误导。以各自门禁为参考，批次新峰值增量约 368MiB，旧约 150MiB；
这是允许并行的实际内存代价，不能把本轮说成减少进程峰值。753.20MiB 的最大估算额度小于 768MiB，且始终不超过四个派发项。
新两/四 worker 进程绝对 working-set 峰值分别约 561.12/562.10MiB；private commit 和物理驻留工作集是不同指标，二者均保留原始计数。
单图新/旧峰值没有算法层面的下降：新版 4K 增量约 190–222MiB，旧约 148–229MiB；降低的是旧估算的保守程度与无效占用时长。
1K 新增量约 66MiB，而每票估算 48.34MiB；差额可能含共享首次初始化和 allocator 行为，进一步说明它不是全进程增量的硬上界。
本轮已验证这组真实输入与两/四 worker 批次，并未证明任意 WIC/驱动版本、其他格式或极端内存压力下的硬安全上界。

所有原纹理、源 blend 和历史副本 hash 不变，Engine/Test/Editor DLL 一致，自有测试进程正常退出；未启动 Editor、未改共享配置。
glTF 按既有用户指令跳过。未运行整场景/图像验收或后台原图升级，最新 native preview_ready 仍是修改前 PS16-11 的 93.892s。
完整汇总为 `summary.json`，原始票据与进程计数、代码/二进制来源见 `analysis.json` / `run.json` 及各批次目录。
首次批量驱动因自身日志文件与子进程日志同名而在启动前失败，保留 `batch-baseline-driver-failed.log`，修正日志路径后重新运行通过。

## 可迁移经验

准入重量应反映当前算法的同时存活数据，而不是保留已经移除的中间表示。测量时以稳定点区分进程基础开销和任务峰值，
再用完整过程的 high-water 验证；仅看两次 RSS 快照会漏掉释放前的高峰。
将临时工作集和完成结果分开计费，可以在保持输出寿命的同时恢复流水线。所有权转换在哪个线程完成，预算扣减就在哪个线程完成。

## 源码索引

- `Engine/Src/Assets/TextureImporter.cpp`：EstimateExternalDecodeMemory、LoadSourceImage、DecodeExternalPreview。
- `Engine/Src/Assets/AssetLoader.cpp`：DispatchExternal、CollectExternal、ReleaseExternalReservation。
- `Engine/Inc/Assets/AssetLoadTypes.h`：estimated peak 与当前 reserved bytes。
- `Test/ExternalTexturePrepareProbe.cpp`：内存门禁、进程 high-water、可选 worker 数与局部批次。
- `Test/ExternalTexturePrepareSmoke.cpp`：Ready 退额、原图混合、独占与取消回归。
- `Test/TextureExternalPreviewSmoke.cpp`：整数/回退估算及 sRGB 数值 oracle。
