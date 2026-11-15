# RenderGraph 纹理实时调试窗口 ExecPlan

## Purpose

提供原生可停靠的 `Render Graph Textures` 窗口，浏览指定视图/图执行中的全部 RG 纹理，实时查看选中纹理及指定 pass 前后的内容，辅助定位深度、GBuffer、阴影、GI 和后处理问题。

创建日期：2026-11-13。2026-11-13 按用户指示归档 M3。M3 非交互验收已完成；四模式性能测试由用户放行，未采集、不记 PASS；M1/M2 早期未完成的格式/输入/双主题验收仍由用户执行。M4 未开始，不属于本轮 M3 交付。

## Scope / Non-goals

范围：

- 所有已声明 RG 纹理的元数据列表，包括 Imported、Transient、未分配或未执行资源，并明确不可预览原因。
- SceneView、GameView 和其他图执行来源选择；按资源和 pass 浏览、搜索及固定关注。
- 选中纹理逐帧 GPU 预览，指定 pass Before/After，通道、HDR、深度及子资源显示。
- 可见缩略图限频刷新、全部缩略图实时刷新、同一源帧全部纹理冻结。
- 像素取值、冻结结果比较、导出及 Frame Debugger 定位联动。
- 窗口生命周期、异步发布、GPU fence、性能诊断和 B1 Light/Dark 原生交互验收。

非目标：完整 GPU 帧重放、draw/dispatch 单步执行、通用节点图编辑器、Buffer 内容调试、自动识别任意业务 GBuffer 编码、RenderGraph 缓存/调度重构、改造第三方依赖。

“全部纹理”指目标 RG 执行中已声明的纹理，不包括未 import 的外部纹理、未声明的 shader 隐式资源或其他图执行的资源。无有效内容的资源可发现，但不承诺产生图像。

## Architecture constraints

### Source of truth

实施前重新核对下列文档与源码；不把本计划中的拟议类型和路径当成已有 API：

- `Doc/architecture/index.md`
- `Doc/architecture/render-graph.md`
- `Doc/architecture/rendering.md`
- `Doc/architecture/rhi-dx12.md`
- `Doc/architecture/threading.md`
- `Doc/architecture/editor-runtime-boundary.md`
- `Doc/architecture/ui-design-system.md`
- `Doc/architecture/ui-layout.md`
- `Doc/editor-theme-visual-validation.md`

### Ownership / lifetime / threading

- Engine 提供通用观察、元数据及 GPU 预览能力；Editor 持有窗口、选择、过滤和布局状态，禁止 Engine 依赖 Editor。
- M0 从 Renderer/RenderPipeline 的实际 ownership 确定唯一观察 owner、初始化/销毁位置及作用域；优先现有 owner 成员，不新增全局单例。
- UI 只读取不可变元数据和已发布的独立预览版本，不跨帧保存 ResourceNode、CompiledRenderPass、源 Texture 原始指针或 borrowed Export 结果。
- UI 在主线程提交带 generation 的观察请求；渲染侧在现有同步点消费请求并发布结果。worker 不直接修改 UI 或 Scene。
- 源资源仅在对应执行和有效访问边界内解析；独立预览资源按在途帧与 fence 管理，源复制完成和 UI 读取完成前均不得回收或覆盖。
- 发布采用已有队列/dispatcher/帧同步模式。CPU 元数据可提前发布，但图像必须满足 GPU 队列顺序及同步要求；不得为了实时预览每帧等待 GPU idle。
- 隐藏或关闭窗口取消观察；旧请求结果通过 generation 拒绝发布。shutdown 先取消请求/回调，再排空相关工作，最后释放 GPU 资源。
- Dock 缓存不得把动态预览当静态 atlas；接入现有预览 revision/失效机制，冻结后才允许稳定缓存。

### Resource identity / observation semantics

- 帧内定位包含源帧、view/camera identity、graph execution identity/generation、逻辑 handle/version、pass identity、访问位置和子资源范围。
- 名称用于显示和辅助重绑定，不能单独证明 identity；跨帧 UI 选择使用语义定位并校验签名，歧义或目标消失时明确失效。
- 默认观察所选子资源最后一次有效写入之后；Imported 且无本帧写入时使用有效读取边界。多子资源不假设存在统一的最终 producer。
- Before 表示已排序到该 pass、执行回调前的内容；After 表示该 pass 完成后的内容，不表示可回放历史帧。
- 同一物理纹理的逻辑版本不构成历史存储，必须在覆盖前生成独立预览；禁止帧末统一读取冒充中间结果。
- 未初始化、内容被 discard、无 producer/import、未执行、未分配和格式不支持均显示具体原因，不用黑图表示成功。
- 元数据、预览及像素取值包含来源帧和请求 generation；不能把新元数据与旧图像无标记地组合。

### RenderGraph / RHI integration

- 调试访问必须显式进入 graph 访问/依赖/状态规划，或现有 RHI 可验证的执行边界协议；M0 明确具体方案后再实现。
- 不允许只在 UI 中取得 SRV，绕开 RG 声明、barrier、subresource 和 GPU lifetime。
- Before/After 插入点保留原 pass 的内容语义、最终状态和后续依赖；处理 RTV/DSV 解绑、UAV ordering 和跨 queue 同步。
- 不因观察请求自动复活原本不执行的 pass，不写回源纹理，不强制延长全部源资源寿命到帧末。
- 复用现有 pass capture 边界及可共享的转换能力；不直接把当前 readback/文件序列接口用作每帧预览通路。
- 原始资源描述以 `GetPhysicalTextureDesc` 为准，避免旧 TextureDesc 对 1D、MSAA 等类型的表达限制。
- 窗口关闭时不得增加调试转换、复制、readback 或预览资源常驻；可保留必要的轻量关闭判断。

## Relevant files

现有入口：

- `Engine/Inc/Render/RenderGraph/RenderGraph.h`
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp`
- `Engine/Inc/Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.h`
- `Engine/Src/Render/ImageCapture/Adapters/RenderGraphImageCaptureBridge.cpp`
- `Engine/Inc/Render/ImageCapture/ImageCaptureService.h` 及对应实现
- `Engine/Inc/Render/FrameDebugger/FrameCaptureTypes.h`
- `Engine/Inc/Render/Renderer.h`、`Engine/Src/Render/Renderer.cpp`
- `Engine/Inc/Render/RenderPipeline.h`、`Engine/Src/Render/RenderPipeline.cpp`
- `Engine/Inc/Render/Texture.h`、RHI TextureView 及 DX12 command/resource-state 实现
- `Editor/Inc/Widgets/RenderView.h`、`Editor/Src/Widgets/RenderView.cpp`
- `Editor/Src/Widgets/FrameDebuggerWindow.cpp`、`Editor/Src/Widgets/EditorLayer.cpp`
- Editor 菜单/Dock 注册、主题样式、UI Image 和 Widget cache 路径
- `Test/CMakeLists.txt` 及本任务新增的定向测试/自动化

拟新增：Engine 观察 DTO/控制器与 GPU 预览模块、Editor `RenderGraphTextureWindow`、诊断 shader。具体目录和文件名在 M0 确认，避免重复现有模块。

## UI / data flow design

窗口入口为 Window 菜单，默认关闭。顶部提供来源选择、Live/Freeze、Capture All 和搜索；左侧资源列表/缩略图，中央预览，右侧元数据及访问序列，底部展示状态和开销。

复用原生 DockWindow、SplitView、表格/列表、Image、Dropdown、输入控件及图标图集；Light/Dark 使用同一几何和交互，颜色来自主题语义。窄窗口允许真实滚动/折叠，不以缩小截图代替布局。

数据流：主线程观察请求 → 渲染同步点应用 → RG 元数据快照与边界定位 → GPU 子资源提取/转换 → 独立预览版本发布 → UI Image 绘制。像素 readback、统计和文件导出仅在明确请求时触发。

拟议 DTO 分为资源/访问元数据、观察选择、显示参数、发布结果四类；不把内部节点指针作为 DTO 字段。显示结果附带源帧、请求 generation、子资源、状态及延迟。

刷新策略：

| 模式 | 行为 | 一致性 |
| --- | --- | --- |
| 默认 Live | 选中大图每帧更新，可见缩略图低分辨率限频更新 | 每张图标注源帧，允许不同帧 |
| 全部实时 | 所有可观察纹理缩略图持续更新 | 展示预算、实际刷新数、过期数；不承诺免费开销 |
| Freeze | 停止更新当前观察结果 | 锁定已发布图像及匹配元数据，不暂停场景 |
| Capture All | 在同一目标源帧的各有效边界捕获全部可观察纹理 | 全部完成后发布同帧集合；失败或预算不足明确报告不完整 |

Capture All 开始前固定目标集合和预算；不能跨多个源帧分批捕获后声称同帧。结果区分原始子资源副本和仅显示转换后的预览，超预算时明确拒绝或产生标记完整度的部分结果。

## Current milestone

M3：实现及非交互验收已结束。可见行限频缩略图、Pin、All Live、Capture All、选中预览、Freeze/Live 与取消均有 Debug Editor RPC/GPU 证据；非空 GBuffer 源输出与独立预览 readback 逐像素相同。性能门按用户指示以 `USER_RELEASED` 放行，缺少四模式 CPU/GPU A/B；人工原生输入、Light/Dark 双主题验收仍待用户。M4 未开始。

## Milestones

### M0 — 确认接入与验证方案

工作：检查当前脏工作区；核实多相机 record/compile/execute/EndFrame、UI 提交顺序、资源池 fence 和 capture 状态协议。确定观察 owner、稳定来源 ID、请求/发布同步点、预览输出格式、GPU 访问声明方式及 Capture All 预算计算。

交付：在 Decision Log 中记录最终 ownership/data flow 和具体文件；给出最小真实 GPU fixture、已支持与暂不支持的格式矩阵及性能采样场景。

验收：能说明每个对象谁创建/销毁、每次 GPU 读写如何声明、预览如何交给 UI，以及 resize/目标消失/取消时如何失效。M0 不以纯接口草图替代源码核实。

### M1 — 全部资源列表与选中纹理实时预览

工作：不可变元数据快照、来源选择、全部资源列表、搜索、单个普通 2D 纹理 GPU 预览、菜单/Dock 接入、状态和请求 generation。先支持默认观察边界与 Fit/1:1。

验收：

- 与受控 graph 独立预期清单核对资源数量、名称、来源和 Imported/Transient 分类；未分配项仍可发现。
- 真实 GPU 动态颜色/帧编码证明预览持续更新，元数据与图像来源可对应。
- 同名多视图、多次图执行不串图；快速切换、resize、资源池复用、关闭重开和 shutdown 无悬空引用。
- Light/Dark 均可打开、选择、缩放/调整分栏和关闭，窗口隐藏后不再录制预览工作。

### M2 — pass 时刻、显示模式与子资源

工作：访问序列、Before/After、逻辑版本选择、RGBA/单通道/Alpha、HDR 曝光、线性/sRGB、深度 raw/linear、mip/array/cube face；缩放和平移。

验收：

- 同一物理纹理先写 A 再写 B，分别观察两次写入及后续读取，使用已知像素值验证边界，不仅检查截图存在。
- mip、array、cube 使用可区分图案验证，不把 3D W slice 当 array subresource。
- 深度线性化使用匹配投影、Reverse-Z 和 near/far；缺少参数时禁用 linear 并显示原因。
- HDR/颜色空间和 Alpha 有独立数值/图案 oracle；不重复 gamma，不用曝光后的颜色冒充原始值。
- 覆盖读写/ReadWrite、discard/无内容状态，以及现有 DX12 验证可运行路径；build 通过不替代 GPU 状态正确性。

### M3 — 缩略图、全部实时与同帧冻结

工作：资源/Pass 两种浏览、固定关注、可见项缩略图调度、刷新频率和显存预算、全部实时、Freeze、Capture All、过期/不完整状态及取消。

验收：

- 默认模式只刷新需要的预览，缩略图源帧和过期状态真实；全部模式显示实际完成率及开销。
- 使用同帧计数图案验证 Capture All 全集合源帧一致；不能仅比较请求时间戳。
- 超预算、目标缺失、图结构改变、视图销毁及取消均返回明确状态，不把部分集合标为完整。
- 冻结后场景继续运行但图像保持；旧源资源复用不改变冻结结果，恢复 Live 后可继续更新。
- 相同场景、窗口、相机和 warmup 下比较关闭、选中实时、缩略图、全部实时的 CPU/GPU 帧时间与预览显存；保留原始数据，不预设未经测量的耗时承诺。

### M4 — 高级诊断、导出与最终验收

工作：异步原始像素取值、按需 min/max/NaN/Inf 统计、明确预设的法线/运动矢量/整数 ID 显示、3D 切片与 MSAA sample/resolve 路径、冻结 A/B 比较、导出及 Frame Debugger 资源定位。

验收：

- 拾取坐标正确映射缩放、平移、mip、slice；原始值、显示颜色、源帧与请求 generation 可区分，过期 readback 被丢弃。
- 合成异常数据验证统计，整数使用对应 typed 访问；3D/MSAA 覆盖实际支持格式，其他情况明确不可用。
- A/B 比较标注两侧源帧和显示参数；尺寸/子资源不一致时明确处理，禁止无提示比较。
- 导出明确区分显示图与原始数据；Frame Debugger 联动只定位或发起当前执行观察，不声称旧事件可以重放。
- 完成两套主题的视觉/原生输入验证、回归及架构文档更新，检查 diff 后归档计划。

## Progress

- [x] 源码初查和功能设计。
- [x] 创建执行计划，定义阶段与验收。
- [x] M0 接入方案确认。
- [ ] M1 资源列表和单纹理实时预览（实现/构建完成，验收待补）。
- [x] M2 pass 时刻、显示模式和子资源实现与编译（交互/GPU 数值验收由用户执行）。
- [x] M3 全部资源缩略图与同帧冻结（实现、build-debug、通用 DX12 smoke 和非交互 Editor/GPU readback 验收完成；四模式性能按用户指示 `USER_RELEASED`，不记 PASS；交互/双主题验收待用户）。
- [ ] M4 高级诊断（未开始，本次范围外）。

## Decision Log

- 2026-11-13：仅整理计划，不修改产品代码、不启动构建或 Editor。
- 2026-11-13：指定的 `Doc/exec-plans/TEMPLATE.md` 不存在，按 AGENTS.md 必需章节直接创建单文件 ExecPlan。
- 2026-11-13：全部资源可浏览、逐帧选中预览、全部实时、同帧冻结分开定义并验收。
- 2026-11-13：预览在有效 pass 边界生成独立 GPU 结果，避免跨帧借用 transient 资源。
- 2026-11-13：实时观察和按需 readback/文件导出分离；尽量共享已有边界、转换和资源协议。
- 2026-11-13：原生窗口采用 B1 Light/Dark 共同交互契约，不用 ImGui 临时窗口作为最终交付。
- 2026-11-13：源码复核确认 `Renderer` 创建并销毁自己的 `RenderGraph`；`RenderPipeline::Render()` 顺序驱动各相机，`DoRender()` 执行图，随后 `EndScene()` 调用 `RenderGraph::EndFrame()` 回收 pass、外部映射和 transient lease。观察 owner 选 `Renderer`，选择与窗口状态由 Editor 持有；不新增 Engine 全局服务。
- 2026-11-13：UI 不得在主线程遍历正在渲染的 graph。Engine 在图执行阶段发布纯值快照（包括当前执行帧、相机运行时标识、图执行序号、资源句柄/版本、分类、物理描述、可预览状态和原因）；Editor 每次读取快照副本，不保留 Renderer graph/resource/pass 指针。跨帧选择按来源与资源语义签名重绑定；缺失或歧义时置为失效，不以名称单独匹配。
- 2026-11-13：GPU 预览采用图内声明的观察 consumer pass，在所选资源的有效访问边界读取 `CopySrc`，写入 Renderer 所有的独立预览目标；源访问通过 RenderGraph 编译的依赖与状态计划表达，不使用 borrowed `Export` 延长 transient 生命周期。CPU 发布的是不可变元数据和独立目标的强引用；渲染图与后续 UI 绘制进入同一 graphics queue，queue 顺序保证 UI 读取排在预览写入之后，GPU fence 负责资源退休而非阻塞式发布。关闭时不录制观察 pass，也不等待 GPU idle。
- 2026-11-13：M1 首批预览仅支持单采样、普通 2D、单 mip/单 slice 的可采样颜色纹理；未分配、未初始化/无内容、深度、MSAA、非 2D 及不支持格式先显示精确状态，不产生伪黑图。以物理 RHI 描述计算字节预算；M3 Capture All 按固定目标集合的所有原始子资源估算，预算不足则在开始前拒绝，不跨源帧拼接。
- 2026-11-13：帧内位置以 `GraphicsContext` frame count、相机 hash、Renderer 图执行递增序号、RG handle/version 和排序 pass index 组合；capture selector 现有 pass 名称序号/camera ordinal 只供单次定位，不能作为新的跨帧资源身份。
- 2026-11-13：首个真实 GPU fixture 定为定向 RG smoke：两个 pass 向同一个 transient 普通 2D 目标写入帧号编码颜色，再由观察 consumer 复制到独立目标；用独立已知像素/帧号 readback 验证源 pass 之后的内容、持续更新和 transient 生命周期。Imported 纹理另以动态外部目标覆盖。执行时使用任务专属 `F:\AiluEngine\TestArtifacts\RenderGraphTextureDebugger\` 目录。
- 2026-11-13：M1 初始格式矩阵限定为单采样、单 slice 的 2D `R8G8B8A8_UNORM` 与 `R16G16B16A16_FLOAT` 颜色纹理，逐个通过 RHI format capability 查询后启用。深度、整数、压缩、MSAA、array/cube/3D 和 1D 首版只报告格式/维度状态，不转换；后续阶段按计划逐类增加。
- 2026-11-13：性能基线固定在同一个 Editor build、项目、场景、SceneView 相机、窗口尺寸、VSync 和 warmup 下，对比窗口关闭、窗口打开未选纹理、选中实时预览三种状态；采集至少 3 组 Editor CPU/GPU frame time，并记录观察纹理尺寸/格式和预览显存。具体场景在首次启动 Editor 前从当前可用项目确认，未将任意历史场景写成当前事实。
- 2026-11-13：M1 实现中，RenderGraph 在 `Execute()` 的资源准备边界发布加锁的纯值纹理快照；每项保留当前逻辑版本、名称、Imported/Transient、物理 RHI 描述和分配状态，并携带 frame、camera runtime ID 与 graph execution 序号。UI 只取快照副本，不遍历活动 graph。
- 2026-11-13：新增 `RenderGraphTextureWindow` 并注册到 Window 菜单。资源表支持名称搜索与选择；窗口 inactive 时取消请求、清空 Image 引用。Renderer 仅在匹配 camera、唯一资源名且格式/维度可预览时追加 `ReadSRV` → `WriteRTV` consumer pass，使用 Renderer 持有且由 pass closure 延长到 EndFrame 的独立预览 RenderTexture；预览输出不暴露 borrowed graph pointer。
- 2026-11-13：M1 暂时不对重名资源猜测身份；列表提示 `Ambiguous name`，Graph 查找要求名称唯一。支持性当前限于 2D、单采样、单层、可采样 `RGBA8_UNORM` / `RGBA16_FLOAT`；其他描述显示具体维度/MSAA/子资源/格式原因。
- 2026-11-13：同一 Renderer graph 维护相机最近执行快照，source Dropdown 用 camera name + runtime ID 区分来源；超过一帧未更新的旧快照在下一次发布时裁剪。预览请求改变时递增 generation，pass 回调录制前再次校验 generation，避免快速切换/关闭后排入过期预览命令。
- 2026-11-13：预览控件复用现有 `TexturePreviewWidget` 提供 Fit、1:1、缩放/平移；动态内容使用每帧 Widget 更新和 geometry cache，不缓存预览像素。源与目标格式均经 `RHIDevice::QueryFormat` 检查 sampled/color-attachment 能力后启用。
- 2026-11-13：用户指示继续 M2。M1 代码/Debug 构建保留为已完成实现证据，缺失的 GPU、输入与主题验收不升级为通过；先推进只读 pass access 序列，再接入可声明的边界捕获和显示参数。
- 2026-11-13：M2 初始实现将 pass 名称/同名序号、compiled 顺序、每个输入/输出的 handle/version、usage、mip/array range 与访问侧复制进 snapshot DTO。DTO 不保存 RenderPass 指针，UI 可按纹理过滤并排序显示 `Before` 输入 / `After` 输出访问。
- 2026-11-13：M3 首步增加单选预览 Freeze/Live。Freeze 由 Renderer 在同一互斥锁下门控预览 pass 录制，保留当前独立 RenderTexture；窗口冻结期间不替换资源/访问快照，禁用会改变观察目标的控件，状态栏标注冻结的源帧。窗口隐藏时清空请求、解除冻结并重置已观察 execution，重开后可重新绑定当前快照。此行为仍需运行时验证，且不等同于 Capture All 的同帧全资源冻结。
- 2026-11-13：M3 批量观察请求只带资源名及当前图 access 定位值；Renderer 在图录制线程按相同 execution 重新解析，插入独立 RG consumer pass，并将结果放到独立 96×64 目标。默认批次来自 UITableElement 当前可见行、每 4 个 GPU frame 调度一次；Pin 将选中项纳入集合；All Live 全选当前图中可预览纹理并逐帧调度。
- 2026-11-13：Capture All 忽略搜索过滤，固定当前 snapshot 中唯一名称、已分配且格式/usage 能力支持的 2D 纹理集合。最多 128 项；按物理格式 block、全部 mip 和 array layer 估算源字节，超过 64 MiB 或任一目标/边界无法重绑定时拒绝整批，不发布部分集合。全部 pass 必须成功插入同一次 graph execution 才将 Renderer 置为冻结；结果携带同一 GraphicsContext frame index。未声明或不可预览资源在状态中与完整 declared count 对照。
- 2026-11-13：缩略图目标缓存只在渲染线程读写并裁剪到当前 request 集合；窗口隐藏/源失效会清 request，随后渲染同步点回收 owner refs，UI 强引用在清除 Image 前释放。预览 targets 独立于 transient 源；同一图形队列按 graph pass 顺序写入、随后 UI 采样，源不会被写回。
- 2026-11-13：为让 startup Dock layout 能恢复 M3 窗口，将 `RenderGraphTextureWindow` 按仓库生成反射类型注册，并让 Window 菜单以 `Ailu::Editor::RenderGraphTextureWindow` 激活、以 `Ailu.RenderGraphTextureWindow` 做持久 ID 判重。之前的 layout leaf 实际类型为通用 `DockWindow`，仅显示标题而没有 debugger UI。
- 2026-11-13：无交互后台 smoke 使用 `F:/AiluEngine/TestArtifacts/RenderGraphTextureDebugger/M3_EditorCapture_20261113_01/Project/` 隔离副本，将临时 layout 的 leaf type 改为实际 debugger 类型；不改源 `Editor/dock_layout.json` 或 `AiluTestProj`。Editor 会话启动后窗口资源表/Pass Access 表均填充，Source 为 `SceneCamera (1)`，一个 D32 深度纹理可预览。`FinalBlit` DDS 8 帧为 1404–1411，PNG 4 帧为 1420–1423，主窗口 UI capture 1 帧完成；关闭了本轮 Editor PID。该 scene 没有 StaticMeshComponent；未选资源/点击按钮，因此没有触发 Preview、缩略图、All Live 或 Capture All GPU 输出。
- 2026-11-13：隔离工程 `RG_Acceptance.almap` 的 scene URI 应为 `project://RG_Acceptance.almap`；使用 `project://Assets/RG_Acceptance.almap` 会重复拼接 Asset root，解析为 `Assets/Assets/RG_Acceptance.almap` 并启动失败。启动失败日志保留于首次隔离 run 目录。
- 2026-11-13：首轮 `RG-CONTRACT` 自动运行以 access violation 失败；独立 crash log 指向 `RenderingData{}` 下 `_camera` 未初始化，快照发布将随机指针作为 Camera。将该字段默认设为 `nullptr` 后重跑。首次失败产物保留，不覆盖。
- 2026-11-13：M2 边界请求以 snapshot 中的 pass record index + name、当前资源名、input/output access index 和 request generation 重新绑定到本帧 graph。After consumer 读取所选输出逻辑版本，依赖其 producer；Before consumer 读取所选输入逻辑版本，并让目标 pass 读取 consumer 的 preview 输出版本以形成显式先后依赖。Preview target 的 RTV 写入、源 SRV 读取均作为 graph access 编译；找不到同一 pass/resource 或输出被 discard 时拒绝发布，不回退到黑图。
- 2026-11-13：当前 M2 access table 用 compiled pass 顺序展示 pass 同名序号、访问侧、逻辑版本、usage、subresource range 与可用/未分配/discard 状态；选择具体访问记录即可请求该 Before/After 边界。Mip 与 2D array/cube face 浏览通过独立预览 view 实现；通道、HDR/颜色空间和深度转换仍待接入。

## Surprises & Discoveries

- `RenderGraph::Execute` 已有 pass 输入/输出 capture 入口，Frame Debugger 已记录 handle/version、usage 及子资源访问范围。
- `RenderGraph::EndFrame` 会释放 pass、清理外部映射并归还 transient lease；Export 是 borrowed resource，不转移 ownership。
- 现有 capture selector 已有 pass 同名序号与 camera ordinal 字段，但不能直接假设这些字段足以构成新的稳定跨帧身份；需核对输入/输出匹配一致性。
- 现有 ImageCapture 是 readback/序列导出基础，尚不能据此声称已有实时 GPU 预览能力。
- 工作区已有大量用户修改，包含 Renderer、DX12、ImageCapture 和 Editor 路径；实现前必须重新检查并保留。

## Validation

按修改范围执行最小充分验证，再统一运行 `cmake --build --preset build-debug`；禁止使用 build-develop。M0 纯方案确认及本轮计划编辑不要求构建。

M1 当前源码和 Editor 窗口已通过最终 `cmake --build --preset build-debug`；实现过程中修正了窗口析构完整类型、UI 命名空间、Blit 材质裸指针 API 和 `RHIDevice` 完整定义等编译问题。该构建只证明 Debug 编译/链接。Editor 实际输入、Light/Dark、GPU 帧编码 fixture、快速切换/resize/shutdown 和性能采样尚未运行，因此 M1 未通过。

M2 access snapshot、access table 与 Before/After consumer 代码已通过 `cmake --build --preset build-debug`。编译中修正了 Editor 访问表类型限定和 Renderer 材质变量重复声明。该构建未证明 pass 排序、DX12 状态转换或像素内容正确；同纹理 A/B 覆写 fixture 及数值 oracle 尚未运行。

M2 完成实现后的 `cmake --build --preset build-debug` 通过，Engine 与 Editor 编译/链接成功。`blit.hlsl` 的 `PSMainDebug` 通过 DXC `ps_6_0` 编译，默认深度与 `REVERSED_Z=1` 两种配置均通过。未运行运行时 shader cook、Editor UI、pass 状态或 GPU 像素验收；按用户指示由用户自行验收交互。

M3 首步 Freeze/Live 已实现，随后扩展到可见项缩略图、All Live、Pin 与 Capture All；完整实现/build/通用 DX12 smoke 状态见下一条记录。运行时图像和输入验收尚未执行。

M3 全量源码实现的 `cmake --build --preset build-debug` 通过；Renderer、Editor 新窗口和 UITableElement 编译/链接成功。随后 `RhiValidation` target 通过构建。自动化 DX12 `RG-CONTRACT` 在修复 `RenderingData::_camera` 默认初始化后通过、Debug errors=0；`RG-STATIC`（8 iterations）和 `TEXTURE-POOL`（12 iterations）通过、Debug errors=0。`RG-CONTRACT` 首轮 crash 原始证据保留在 `F:/AiluEngine/TestArtifacts/RenderGraphTextureDebugger/M3_20261113_rg_contract_retry1/`，修复后结果在 `.../M3_20261113_rg_contract_retry2/`，其余分别在 `.../M3_20261113_rg_static/` 与 `.../M3_20261113_texture_pool/`。这些通用测试不验证本功能的 thumbnail GPU 像素。预览 target 在图回调闭包、Renderer/UI strong refs 和 DX12 command resource tracking 中保活；graphics queue 顺序使后续 UI draw 排在写入之后，fence 负责延迟释放，没有等待 GPU idle。

后台 Editor 抓帧证据位于 `F:/AiluEngine/TestArtifacts/RenderGraphTextureDebugger/M3_EditorCapture_20261113_01/`。RG bring-up 与非空 VolumetricFogBaseline 两个隔离场景均使用临时 Dock layout 打开反射窗口；FinalBlit 与主窗口 PNG capture 完成。非空 GBuffer source/preview DDS 独立 readback 像素完全匹配。四模式 CPU/GPU A/B 依用户指示 USER_RELEASED，不记通过。

M3 的早期 Editor 自动化未运行；2026-11-13 本轮已在隔离 Editor 中补做自动化。性能对比由用户明确放行，保持 `USER_RELEASED`，不记 PASS。

M3 非交互验收补充（2026-11-13）：隔离工程在 `F:/AiluEngine/TestArtifacts/RenderGraphTextureDebugger/M3_EditorCapture_20261113_01/Project/`。先用 `RG_Acceptance` 验证 automation RPC：`select` 发布成功；`Capture All` 在同一个 RG 源帧 853 发布 2 个独立缩略图并冻结；两个 `CaptureOnce` readback session 都完成；All Live 的 source frame 随运行推进且结果数量为 3；Cancel 后 thumbnail target 数归零。两张 96×64 RGBA8 深度预览为全黑；该空场景深度 readback 不作像素 PASS，DDS source 深度复制因 `GetCopyableFootprints failed` 无法作独立比对。

随后将隔离工程切换至包含 22 个实体/静态网格的 `VolumetricFogBaseline`，SceneView 固定为位置 `[0,2,-8]`、pitch/yaw `0`、FOV `60`。选中 `_GBuffer1` 后，selected-preview DDS 与 `DeferedGeometryPass` output access 1 的 source DDS 均为 800×450 RGBA8；两个 buffer 逐像素完全相等，含 83,494 个非零 RGB 像素、2 种 RGBA 值。Automation `capture_previews` 新增对 selected target 的按需 readback，Debug build 已通过；证据及主窗口 PNG 在 `.../editor_rpc_volfog/`。主窗口 capture 显示 Render Graph Textures tab、资源/Pass Access 列表及预览面板；它不是原生输入或双主题验收。

性能状态按用户 2026-11-13 指示 `USER_RELEASED`（不是 PASS）。为尝试优化数据，本轮配置了独立 Release `/O2` preset，并完成 Engine Release DLL 链接；随后用户要求停止编译，已在 Editor Release 编译期间中断。没有运行四模式 CPU/GPU A/B，也没有性能数值。Debug build 是本轮可运行构建；Release Editor 未完成。未来补测应在同一 Release build/scene/camera/window/workload 下执行：关闭窗口、窗口打开未选资源、单选预览、All Live，至少三轮，记录 CPU wall、可用 GPU 数据及预览显存；不得将本次放行升级为 PASS。

用户首次打开窗口时报告构造阶段崩溃。堆栈落在资源子面板对 `SplitView` child slot 执行 `GetSlotAs<LinearSlot>()`；`SplitView` 使用基础 `UISlot` 并自行 arrange children。移除资源/访问两个子面板上无效的 LinearSlot 设置后，`cmake --build --preset build-debug` 通过。Editor 重开交互由用户复验。

用户后续报告面板停留在等待执行。窗口通过 `RenderPipeline::GetRenderer()->GetRenderGraphDebugSnapshots()` 读取 Engine `RenderGraph::Execute()` 发布的快照；空列表原先直接返回，导致初始化文字永久残留。现在空列表会清空过期内容并报告 Renderer 不可用、RenderGraph 关闭或尚未发布执行快照；`build-debug` 通过。截图所示运行实例仍没有提供可见的 RG 执行快照，需用新构建中的具体状态继续定位。

后续诊断改为在 `RenderGraph::Execute()` 的 Compile 或 PrepareResources 失败时发布带失败原因的空快照；窗口显示该失败状态，避免将失败伪装成未执行。`cmake --build --preset build-debug` 通过。实际运行中的状态待使用此构建确认。

用户指出窗口每帧在 `IsDockActive()` 检查处提前返回。根因是调用处传入 `GetDockPersistenceId()`，而 DockManager 按 `GetType()->FullName()` 查找；可见窗口因此被误判为 inactive。调用处现传窗口类型名；DockManager 的隐藏标签可见性检查不变。`cmake --build --preset build-debug` 通过。

用户后续提供 GBuffer1 Transient 资源及 `No preview published` 截图。根因是 `AppendDebugTexturePreviewPass()` 在 `RenderGraph::PrepareResources()` 前对 transient 句柄调用 `Resolve()`，当时物理资源尚未分配，导致观察 pass 未添加。现 RenderGraph 可由节点声明构造物理纹理描述；预览阶段据此检查格式/子资源并安排 pass，实际 `Resolve()` 留在 graph callback 内执行。`AddBoundaryPreviewPass()` 不再要求 setup 前 transient 已有物理纹理。`build-debug` 通过；GPU 预览图像由用户复验。

用户报告 `blit` shader cook 提示 `RenderGraphDebugViewCB` 与固定 Graphics shader ABI 冲突。预览参数 cbuffer 改用 `PerMaterialCBufferBegin/End`，绑定 ABI 规定的 `CBufferPerMaterialData : register(b1)`，以匹配 `Material::SetVector` 的每材质常量上传路径。DXC 默认及 Reverse-Z 两种 `PSMainDebug` 编译通过，`build-debug` 通过。

涉及 GPU 图像、时序、pass/resource 内容和比较时使用 `.agents/skills/ailu-render-frame-validation/SKILL.md`；性能采样使用 `.agents/skills/ailu-performance-profiling/SKILL.md`，实施时先阅读相关技能。Debug 正确性与正式性能数据分别记录。

产物统一置于 `F:\AiluEngine\TestArtifacts\RenderGraphTextureDebugger\<milestone>_<timestamp>\`，包括 fixture 输入、运行条件、原始日志、截图、数值 oracle、性能数据及报告；不覆盖已有证据，不写入 checkout TestArtifacts 或 C 盘临时目录。

每阶段分别记录：源码检查、Debug 编译/链接、自动化、capture transport、图像/数值分析、实际视觉/原生输入验收、性能（如适用）。状态使用“已实现 / 已编译 / 已通过 / 未运行 / 阻塞”，任一层通过不自动升级其他层。

GPU fixture 至少覆盖：动态 2D、Imported、Transient、多次覆盖同一物理资源、不同 mip/array/cube、深度、HDR、多视图同名、resize、取消及关闭。M4 补齐 3D、MSAA、整数和异常值。以独立预期数据验证，避免测试只是重复实现逻辑。

无可用硬件/输入或不支持格式时记录精确限制，继续独立可运行项；保留 FAIL/BLOCKED 和原始产物。构建日志仅摘要失败 target、关键错误、涉及文件与处理结果。

## Outcomes

2026-11-13：M3 非交互验收收尾完成：Editor automation 验证选中预览发布、同帧 Capture All 两项 readback、All Live 更新、取消清空；VolumetricFogBaseline 的 `_GBuffer1` source/selected preview 800×450 RGBA8 逐像素相同，83,494 个非零像素。性能对比由用户放行（`USER_RELEASED`），不记 PASS；Release Editor 构建按用户指示在 Editor 编译阶段中断。M3 按用户指示归档；交互、双主题仍待用户，M4 未开始。

2026-11-13：M0 方案完成；M1 源码和 Debug 编译/链接已完成首轮，GPU、视觉、输入和性能验收尚未运行。全部 milestone 完成后再同步稳定架构事实并归档本文。

2026-11-13：M0 通过源码确认了 graph owner、每相机执行与 EndFrame 回收边界、现有 capture 选择器限制、图资源物理描述入口及 DockWindow 接入模式，并确定首个 RG GPU smoke、首批格式矩阵和性能对比条件。M1 已实现多来源快照、窗口、搜索、资源选择、Fit/1:1、请求 generation、RHI 能力查询与 GPU 预览 pass，并通过 Debug 构建；GPU 数值验收、实际窗口交互及双主题验收未运行，M1 仍进行中。

2026-11-13：按用户指示进入 M2。Pass access snapshot/UI sequence 和选中访问行的 Before/After consumer 已通过 `build-debug`；M2 的显示变换、深度/子资源路径及 GPU oracle 尚未实现/运行。

2026-11-13：M2 增加 mip 与 2D array/cube face 下拉选择。选择随 preview generation 传递；preview RenderGraph pass 用 `ReadRange` 声明单 mip/layer，Blit 使用匹配的 texture view，预览目标尺寸按 mip 调整。`build-debug` 通过；运行时 pass 排序、实际像素、Cube view 兼容性与 UI 交互尚未运行。通道/Alpha/HDR/颜色空间及深度显示仍未实现，M2 继续进行。

2026-11-13：M3 开始单选预览 Freeze/Live 源码实现：Renderer 用 mutex 保护冻结标志，并在 `AppendDebugTexturePreviewPass()` 提前跳过新的观察 pass；原预览 RenderTexture 与窗口快照保持，恢复 Live 后请求重新逐帧更新。新增窗口按钮、冻结时观察控件禁用及实时/冻结帧状态。源码修改尚未编译或运行，当前只完成 M3 首个切片；缩略图、全部实时及同帧 Capture All 仍待实现。

2026-11-13：完成 M3 源码实现并通过 Debug build、RG contract/static、texture-pool 自动化 smoke，以及隔离 Editor 的 Dock/RenderGraph frame capture。引入 `RenderingData::_camera = nullptr` 修复 RG contract 默认输入触发的快照 crash，并注册反射窗口类型以支持 Dock layout 启动。仍待本功能 GPU 像素 oracle、Capture All/Freeze 运行时结果和四模式 Editor CPU/GPU A/B；窗口双主题/原生输入验收由用户执行。没有据通用 smoke 或普通 FinalBlit capture 将 M3 升级为 Passed。

2026-11-13：加入 RGBA/Red/Green/Blue/Alpha 显示选项，Blit shader 为单通道创建独立灰度 pass，不修改共享 Blit 材质参数。`build-debug` 编译/链接通过；shader cook、模式像素值、HDR/颜色空间及深度显示尚未验证/实现，M2 继续进行。

2026-11-13：M2 剩余显示功能已实现；Debug build 与 DXC 两种 Reverse-Z 配置均通过。用户负责实际 Editor 交互及 GPU 内容验收，因此计划不将这些运行时证据标为 PASS。
