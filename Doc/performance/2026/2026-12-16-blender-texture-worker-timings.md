# The Shed 纹理 worker 分段诊断

日期：2026-12-16。状态：实现与局部 Debug 验证完成；不改变过滤、源校验、准入预算或并发策略。

## 问题与根因

PS16-11 的 preview_ready 为 93.892s，主线程 preview texture tick 累计 18.118s；末段仍有材质等待 CPU 预览结果。
此前 importer 已有解码、resize、mip、pack scope，但诊断 collector 是 thread-local，Live Link 主线程 collector 不会自动看到 worker。
从主线程“仍有 pending”不能判断是解码、两次 SHA、预算准入、线程池忙碌，还是完成结果等待 owner tick。
本轮补齐可归因的时间边界，用真实纹理做局部测试；不把旧整场景 93.892s 当作本轮已重新测量的成绩。

## 实现与数据流

每个请求记录 steady_clock 时间点，生命周期分为连续的五段：

```text
接受请求 -> setup 完成 -> 调用 Dispatch -> worker 启动 -> worker 完成 -> owner 收集
        setup          admission wait     pool wait       worker      completion wait
```

setup 包含主线程验证和头部内存估算；admission wait 包含 tick 节奏、并发上限和工作集预算，不能全称为内存等待。
pool wait 从 Dispatch 调用前开始，包含入队开销。completion wait 截止 CPU completion 被收集，不包含 GPU 上传或材质发布。
每票五段之和与 total 只存在微秒截断误差。未启动 worker 的请求不会伪造 worker 数据。

worker 内安装独立局部 CpuDiagnosticCollector，记录 hash_before、hash_after、header_estimate、source_decode、decompress、resize、mips 和 pack。
source_decode 是源加载及展开，包括当前 LDR 解码路径的 RGBA 缓冲构造和行拷贝，并非纯 codec 函数时间。
worker 总时间包含 COM、租约、对象释放、异常处理及诊断本身等未单列部分；子阶段嵌套在 worker 中，不重复相加。
原图 DDS 的解压也有 scope，原图重压缩等未单列部分仍归于 worker 剩余时间；本轮局部用例只准备 512px 预览。

完成队列只传不可变数值；主线程收集时更新 status、累计 diagnostics，并将 `texture.prepare.*` 记录到当前 owner collector。
Live Link status RPC 新增 `texture_prepare_completed_workers` 和 `texture_prepare_timings_us`。
累计值属于 Loader 生命周期，包含已收集的失败/取消 worker，Release 不清零；跨批次要取差值。
不共享 collector 指针、不捕获 Plugin、不增加线程池，不改变 artifact/租约/额度的所有权。

## 性能原理与权衡

任务的服务时间和等待时间分离，才能判断下一步应优化解码、proof、内存估算还是消费节奏。
逐票数据能发现尾部慢任务，累计数据能识别总工作量；多个任务的等待和执行重叠，累计秒数不能直接加到场景 wall。
现有 scope 被 worker 本地 collector 接收，避免重复侵入各个 codec。每票 collector 会产生少量 map/string/slow-item 维护，
诊断 wall 包含这些开销；这次不是无采集开销的吞吐基准，也没有声称提高预览速度。
主线程无 collector 时不生成资源路径标签；有 collector 时只回填非零阶段，零值仍可从票据和累计值读取。

## 局部测试方法与已有证据

产物目录：`F:/AiluEngine/TestArtifacts/PS16-12/`。
`selection.json`、`selection_commands.json` 保存 The Shed 副本的材质节点和场景材质槽引用证据、尺寸及源 SHA。
原 blend 与副本事后 SHA 与 PS16-11 记录一致；选择过程没有单独的立即前置 SHA，不能表述成已建立完整前后采样对照。
首次读取全部 image.size 的扫描因加载过多图像中止，后改为仅检查目标节点路径/色彩空间并独立读取文件头；保留失败记录。

成功样本为 4K planks diffuse PNG、floor normal PNG、floor ARM PNG、WoodenTable diffuse/roughness JPEG、1K cleaner diffuse JPEG、
4K boards diffuse PNG。保留实际使用的 cleaner normal EXR 负例。全部使用历史 disposable 输入副本，不更改原纹理。
成功样本由生产 CPU-only AssetSystem/AssetLoader、两个 pool worker 准备真实 512px artifact，三轮逐张、批量及时 Release、
批量保留 Ready 额度直到阻塞再释放。OS 文件缓存不受控，hash 先于解码读取源，保留首次样本，不声称冷盘结果。
校验源 SHA、尺寸、mip、sRGB 类型，以及不同调度方式下像素/子资源一致性；不创建 GPU，不覆盖整场景视觉验收。

### 结果与分析

以下为逐张模式三轮的各段中位数，单位 ms。SHA 是前后两段中位数之和；各列独立取中位数，不能要求相加等于 worker 中位数。

| 实际纹理 | 源解码 | 两次 SHA | 缩图 | worker 总计 | 额度 MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| planks diffuse 4K PNG | 917.1 | 574.7 | 166.4 | 1688.7 | 644.3 |
| floor normal 4K PNG | 1181.1 | 700.2 | 199.4 | 2089.5 | 669.4 |
| floor ARM 4K PNG | 686.8 | 199.3 | 194.3 | 1086.1 | 569.9 |
| WoodenTable diffuse 4K JPEG | 131.3 | 18.3 | 148.7 | 352.1 | 531.9 |
| WoodenTable roughness 4K JPEG | 139.5 | 29.0 | 198.3 | 386.3 | 534.3 |
| cleaner diffuse 1K JPEG | 9.0 | 4.0 | 58.6 | 122.2 | 48.7 |
| boards diffuse 4K PNG | 1110.7 | 538.8 | 165.6 | 1870.0 | 642.5 |

全部 63 次 worker 累计 69.013s，其中源解码 37.896s（54.91%）、两次 SHA 18.409s（26.68%）、
resize 10.267s（14.88%）、mip 1.610s（2.33%）、pack 0.071s（0.10%）。这是样本集合的工作组成，不能外推为全 Shed 93.892s 的分布。
大 PNG 的解码和源文件 hash 明显超过缩图；JPEG 压缩文件较小，SHA 成本小，4K JPEG 的缩图比源解码更贵。

批量及时释放三轮 wall 为 7.735/8.072/7.868s，中位数 7.868s；保留直到压力释放为 7.737/7.641/7.763s，中位数 7.737s。
三轮两种模式的 peak_running 都是 1，peak_queued 都是 6。六张 4K 图的估算额度 532–669MiB，均超过普通 256MiB 额度，
必须独占；即使是仅约 2MiB 的 4K JPEG，估算依然受展开像素数支配，不是按压缩文件大小准入。
批量及时释放时 floor normal 的准入等待中位数为 1.625s，最后 boards 图为 6.022s；同批任务的 pool 等待中位数仅约 0.05–0.11ms。
因此这组样本在等待生产准入，不是两个 pool worker 不够用。压力模式每轮释放六个已 Ready 的票据，验证保留结果继续占额度；
本测试立即在阻塞时释放，不模拟真实 Editor 长帧/GPU 发布延迟，因此两模式 wall 接近，也不证明实际消费延迟无成本。

63 次准入等待累计 164.774s、pool 等待累计 5.287ms、完成到收集累计 487.993ms。
164.774s 包含并行等待，远大于单批约 7.8s 完全正常，不能再加到 worker wall 或场景就绪时间。
所有票据五段 partition 的最大误差为 9µs，通过 20µs 容差；逐张/两类批量的 artifact 字节、子资源、SHA、尺寸/mip/sRGB 全部一致。
全部源纹理、原 blend 和历史测试副本复核不变。测试前空闲物理内存约 14GiB；OS 缓存未控制，结果属于 Debug 局部诊断。

`build.log` / `build-final.log` 定向 build-debug 编译链接通过，后者纳入最终保护和回归断言。
Engine、Test、Editor 部署 DLL SHA 一致：`d3a67cb091a456449f7df6a108ce56367d966262c4f8bfef43de0a443beff738`。
ExternalTexturePrepareSmoke 本次 81 checks、TextureExternalPreviewSmoke 302 checks 通过；前者检查真实 pool 阻塞至少 5ms，
失败 SHA 不进入解码、取消、Release 后累计保留、owner collector 回填和 worker 原始 scope 不泄漏。
checks 含轮询，计数不是固定测试用例数。所有自有测试进程正常退出。
cleaner normal EXR 的两次 importer 负例均按预期拒绝，header estimate 也失败，因此不进入生产 worker；这两条不混入 63 个成功样本。
glTF 按用户既有指令跳过；未运行整场景、GPU、视觉或原图升级测试。

### 下一主要候选与未证实事项

当前 32B/source-pixel 的保守估算使 4K 请求独占，局部数据已证实串行准入；是否可降低估算、允许更多并发，需要先核实真实峰值及 codec workspace。
本轮不据此直接降低内存安全余量，也没有测得整场景调整后的收益。另一主要候选是大 PNG 的源展开和两次 SHA，
其中 SHA 仍承担精确 snapshot proof，不能仅靠 mtime/文件大小替代。缩图保持现有 sRGB 线性光语义。
下一轮可利用本轮 native 可用统计验证长尾任务及消费端等待；当前仅完成用户授权的统计和局部测试，不自动改动准入或 codec。
后续用户已授权并完成实际峰值与准入优化，见 `2026-12-16-blender-preview-memory-admission.md`；本文保留 PS16-12 当时的计时与估算事实。

## 可迁移经验

异步任务应同时记录接受、准入、启动、结束和消费边界。只给函数加 scope 仍看不到队列和消费端延迟。
thread-local 诊断应通过不可变完成消息归并，不能让后台线程写 owner 的 collector。
把嵌套区间、跨任务重叠、失败样本和未执行阶段显式区分，避免把累计排队秒数解释为用户等待秒数。

## 源码索引

- `Engine/Inc/Assets/AssetLoadTypes.h`：ExternalTexturePrepareTimings、票据和累计观察值。
- `Engine/Src/Assets/AssetLoader.cpp`：RequestExternalTexturePrepare、DispatchExternal、CollectExternal、WorkerDiagnostics。
- `Engine/Src/Assets/TextureImporter.cpp`：LoadSourceImage、DecodeExternalPreview、BuildArtifact。
- `Plugins/BlenderLiveLink/Src/LiveLinkPersistence.cpp`：status RPC 累计统计。
- `Test/ExternalTexturePrepareProbe.cpp`：真实 Loader 逐项/批量局部测试。
- `Test/ExternalTexturePrepareSmoke.cpp`：排队、失败、取消及累计值寿命回归。
