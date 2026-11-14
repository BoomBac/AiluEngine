# Streamline ExecPlan · Progress

> 这是跨 context 的唯一进度事实来源。只有在测试真正发生之后才改为 Pass。

## Current Milestone

**M2 · DLSS SR 画面闭环（资源绑定/状态修复已复验；PIX/NGX replay 图像等价项已按用户批准例外放行，技术测量仍 FAIL；其余完整验收仍 Partial）**。
用户已授权 M2；M1 验收仍 In progress，M0 完整矩阵仍 Blocked。入口：`m2-dlss-sr.md`。

## Progress

| 项目 | 状态 | 证据 |
|---|---|---|
| 源码基线识别 | Done（静态阅读上传快照） | `AiluEngine_Source(20261012-111424).zip` |
| 官方 SDK 版本核对 | Done（网页确认） | Streamline SDK v2.14.1 |
| SDK 安装 / 编译配置 | Done（SDK-on build 通过） | 可选 `AILU_WITH_STREAMLINE`；SDK 2.14.1 位于 `F:/AiluBuild/deps/Streamline/2.14.1`；最终 `build-debug` 成功 |
| M0 初始化、hook 与能力查询 | Runtime 部分通过 | RTX 5070 上 SDK / `sl.dlss` 加载、DLSS SR capability、Device/Factory/SwapChain proxy 初始化成功；本次观察到 proxy Present |
| M0 验收 | 本机修复复验通过；完整矩阵仍 Blocked | `m0-repair-20261012.md`：COM ownership/native 路由已修复；生产 SDK 606/606 hook 配对（含 Resize/恢复）；最终三次 30/30 正常启停且 live-object=0；非 RTX 与完整视觉矩阵未完成 |
| M1 验收 | In progress | `CommandBuffer::RecordNativeCallback` 已加入；GPU worker 执行后的状态 cache 失效已接入；其余 M1 验收未执行 |
| M2 实现 | 已接入；M2 仍 In progress | 2026-11-07 修复 DLSS worker 读取 Camera 的帧一致性风险和 NGX MV 方向；最终 Debug build、bridge/Camera smoke 通过；SR/postprocess/overlay 与 FSR 共享现有路径 |
| M2 验收 | Partial / PIX replay 项 WAIVED_BY_USER（P016） | 最终 pair alpha-test 1,303 frames/errors 0、952 次 Evaluate 成功；active GI 1,125 frames/errors 0；PIX/NGX replay 技术 FAIL 保留但不再阻塞本轮 M2；完整视觉等其余门禁仍 open |
| M2 叠加偏移修复 | 源码/编译通过；视觉 Pending | 修复全尺寸 SR color 与低尺寸 DSV 导致的 DX12 viewport clamp；独立最终深度和输出尺寸 Editor 叠加；`build-debug` 退出码 0、depth PS DXC 编译通过、CameraTemporalHistorySmoke 通过；无 live Editor，未抓帧 |
| DLSS Off 天空回归 | 具体根因定位并修复 | 首帧未初始化 SR/TAA handle 错选 4x4 输出，新增深度 v0 被 PickBuffer 读取导致整图编译失败，丢失一次性天空/IBL 生成；初始化图句柄并传递深度已写入版本，旧 SkyView dirty 逻辑恢复；首帧完整 execute 日志和天空/FinalBlit 各 8 连续帧通过；确定性内存 regression 前失败后通过；证据 `SkyRootCause_20261013_001`；临时日志/配置已恢复 |
| M3 验收 | Pending | |

### 环境与复现信息（由执行者填写）

- 工作树路径 / commit：`C:/Users/BoomBac/OneDrive/AiluEngine` / `d428e9b2a1cd3f768ac29bdcac2c58e65724cd2c`
- MSVC / CMake / VS 版本及编译配置：MSBuild 18.11.0、CMake 4.3.2、Visual Studio 18 2026、`build-debug`
- Windows / GPU / RTX 驱动版本：Windows 10 Pro 25H2 (26220) / GeForce RTX 5070 / 610.88
- SDK 路径及发行版本：`F:/AiluBuild/deps/Streamline/2.14.1` / v2.14.1；运行时校验 NVIDIA 签名和 DLL 文件版本 2.14.1.0
- Feature plugins/runtime DLL 路径：构建后复制到 Editor/Player/Test 输出目录的 `Streamline` 子目录；运行实测 `sl.common`、`sl.dlss` 已加载
- 编译命令：`cmake --preset debug -DAILU_WITH_STREAMLINE=ON -DAILU_STREAMLINE_SDK_ROOT=F:/AiluBuild/deps/Streamline/2.14.1`；`cmake --build --preset build-debug`
- 本次证据目录：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/StreamlineM0Acceptance_20261012_2055/`；实际所测 executable 为同目录上一级的 `Editor.exe`。
- 运行命令/测试场景：`Editor.exe <evidence>/clean-project/M0.ailuproject --exit-after-frames 30`；固定 `empty.almap`（全局 PostprocessVolume + directional light）。隔离测试临时关闭 Blender Live Link autoload，退出后恢复；完整 DLL 三次退出码 0、缺 interposer DLL 一次退出码 0。SDK-off 暂移整个 Streamline 目录，TAA/Resize 捕获完成并使用实际 HWND 投递 `WM_CLOSE`，退出码 0。
- 图像：SDK-on/off 分别在 Resize 前及 1280×720、1600×900 后捕获 4 帧 `TemporalAA` PNG（共 24 帧）；每组连续且无黑帧。同尺寸代表帧 RMS 0.299 / 0.757 / 0.541（8-bit RGB）；只证明固定空场景的有界对照，不代表完整 Editor 视觉验收。

## Decision Log

- P001（2026-10-12）：计划分四阶段；M0 仅 SDK + hooking/capability，M1 仅桥接，M2 SR，M3 稳定性。
- P002（2026-10-12）：默认缺失 SDK 时支持无 SL 的编译；SDK 二进制和 plugin 版本必须保持一致。
- P003（2026-10-12）：当前仅产出执行计划，不伪造编译/帧截图/设备运行结果。
- P004（2026-10-12）：以动态安全加载 NVIDIA 已签名 `sl.interposer.dll`；`AILU_WITH_STREAMLINE=OFF` 保留原生路径，SDK/plugin 二进制不提交仓库。
- P005（2026-10-12）：Streamline 2.14.1 的 D3D12 command queue proxy 持有 device proxy 的裸指针；D3DContext 需保留 device proxy 至 swapchain/queue 销毁后，再调用 `slShutdown`。
- P006（2026-10-12）：验收使用隔离项目并临时关闭 Live Link autoload，避免正在运行的 Blender 向测试项目导入场景。原配置与插件 manifest 均按字节备份/恢复；验收发现不自动修改 runtime 源码，也不推进 M1。
- P007（2026-10-12）：用户随后授权修复。通过 SDK 官方 development PDB 确认 wrapper callee，再对生产 common DLL 和引擎 Present 设置进程内临时断点；不修改 SDK 文件。逐次配对计数与图像、退出、live-object 分开验收。
- P008（2026-10-12）：完整 teardown 报告实测发现 timer、RootSignature pool、EnumAdapters 引用残留；分别补虚析构、context 销毁时 Clear 和 ComPtr ownership。报告移到 context/GPU manager 销毁之后，日志可留存。
- P009（2026-10-12）：用户明确要求越过 M1 验收开始 M2 实现；不将 M1 callback/state 恢复缺口标为通过，M2 的 Evaluate/state/图像验收独立记录。
- P010（2026-11-07）：接续仍只做 M2。复用现有 FSR 隔离 runner、native selector 和共享 SR 路径；DLSS 改用帧快照与 runtime identity，MV 方向转换仅放在 vendor bridge。
  Debug diagnostics/fault injection 默认关闭；旧 candidate、启动超时 FAIL 与 final pair 分开留证，不将 InfoQueue/GBV 与截图结果扩张为 native PIX 或全部材质视觉认证。
- P011（2026-11-07）：扩展材质验证发现 GPU HUNG；保持阶段失败门禁，先用 DRED 和单变量对照定位，不以关闭 graphics jobs、全量重绑或修改 shader 的诊断路径当作正式修复。
  原封存 pair 的 opaque、input oracle 和 PIX 证据保留；诊断 pair、临时探针及完整未通过项单独记录。M3 不启动。
- P012（2026-11-07）：用户要求排查未通过原因。只做有界诊断，不保留硬编码 GI null binding 探针为生产实现。
  同 binary 的 null-bind / allocation-only GBV 对照已隔离空绑定缺口；PIX seed/restore 全文件一致证明该捕获/回放路径没有复现 live DLSS。
  详细触发链、完整 hash、证据与正式修复约束见 `m2-failure-analysis.md`；M2 不据此标 Passed。
- P013（2026-11-07）：用户明确授权“修复刚定位的问题”。在既有 Material snapshot → graphics replay → DX12 descriptor manager 边界实现显式空 buffer，
  从 native shader bytecode 反射 view 类型并缓存 null descriptors；不静默修补从未赋值的资源，不变更 shader/root layout/jobs/batching。
  正式修复与旧诊断 binaries 分开封存，维持 M2 Partial 和 PIX replay FAIL，M3 不开始。
- P014（2026-11-07）：active GI 回归暴露 IA view cache 命中后省略 VB/IB resource-state 恢复的缺口；在 cache-hit 路径补 `RequireState`，
  不取消 native IA view cache，不以禁用 GI/GBV 或独立 list 掩盖。BIND-NULL 增加同 list 几何 SRV round-trip，新 pair 单独复验。
- P015（2026-11-08）：用户要求继续排查 PIX。用捕获帧内的真实 SR GPU readback 与 replay 对照，按唯一 Evaluate frame 严格选帧；
  普通捕获 transport、replay exit 0、旧文件格式迁移与图像等价分开记录。新版 capturer 用可选显式 PIX launcher 注入，并核对已加载 DLL SHA/version。
  保留原门限及所有失败；不修改 renderer/shader/SDK，不关闭 DLSS 来绕过 M2，也不把 NGX 私有实现的推测写成已证实根因。
- P016（2026-11-08，用户批准）：用户在 PIX 同帧诊断结论后明确要求“记录放行”。仅将本轮 PIX/NGX replay 图像等价项记为
  `WAIVED_BY_USER`，不再作为继续本轮 M2 的阻塞项；原测量仍为 FAIL，原 RMS≤1/P99≤2 门限、capture、hash 和 negative controls 均保留。
  依据是捕获帧内的实际 SR GPU readback 有重建效果，而 PIX 2603.25/2610.28 的记录/回放均保留 seed；具体 PIX 内部遗漏仍未知。
  范围限定为本轮封存的 DE72 Engine / 1E795 Editor、Streamline 2.14.1、RTX 5070 / 617.42 和上述 PIX 组合；不形成未来版本的技术 PASS。
  本决定不放行其余材质/动画/UI、输入约定、Inspector 或 M0/M1 缺口，也不将整个 M2 标 Passed、不启动 M3。

## Surprises & Discoveries

- `CommandCustom` 已存在，但在 CommandBuffer 中没有直接公开录制方法。
- 旧 Postprocess 纹理维度来自 `RenderingData::_width/_height`，不是 Postprocess 实际输入 RG Texture。
- 官方 Manual Hooking 要求每帧正确执行 `presentCommon()`。
- 上传快照不包含足以确认用户真实本机编译过程的全部环境信息。
- 旧 smoke 的首帧/Present 阻塞已被本次隔离场景复测替代：能够观察 proxy Present，三次受控运行正常退出。但仍不能把首次 proxy Present 当成 `presentCommon` 每帧命中的证据。
- 首次未隔离插件的 120 帧测试收到 Live Link 数据，退出时在 `ResourceMgr::ReleaseRuntimeResources -> Asset::~Asset -> shared_ptr` 访问违规；禁用插件的 clean fixture 不再复现，未证明崩溃根因属于 Streamline。
- 构建缓存虽为 `AILU_ENABLE_D3D_DEBUG_LAYER=OFF`，当前 EngineConfig 的 runtime 开关仍实际启用了 DX12 Debug Layer。以运行日志为准，on/off 均记录相同 warning IDs，未观察 severity 0/1。
- 隐藏窗口的 `Process.CloseMainWindow()` 不是可靠关闭驱动；一次 capture run 被强制终止，不能计作正常退出。SDK-off 改用已枚举的真实 HWND 投递 `WM_CLOSE` 后正常退出。
- 一次增量链接尝试曾报 `LNK1201`（`Engine_d.pdb` 写入失败）；后续相同 `build-debug` preset 在最终源码上成功完成。

## Validation

| Milestone | 编译 | 运行 | Debug Layer / PIX | Acceptance Criteria | 状态 |
|---|---|---|---|---|---|
| M0 | 修复后 SDK-on `build-debug` 通过；SDK-off bridge/runtime 编译与 WARP regression 通过；完整 SDK-off 构建属于修复前证据 | 最终三次生产 SDK 正常退出、每次 Present/common=30/30；缺 DLL 回退退出 0；Resize/恢复 common=606/606，16 帧 TAA 有效输出 | 最终三次无 severity 0/1，DXGI live-object hr=0、messages=0；PIX 未执行 | 此前源码/hook/COM 阻塞已解除；完整 SDK-off 复验、非 RTX 真机和完整视觉矩阵未完成 | 完整矩阵 Blocked |
| M1 | `build-debug` 通过 | BridgeSmoke 通过（只覆盖 WARP/null/ownership 路径） | 未执行 | callback 执行/析构、RG Pass、资源 GPU fence、真实 Draw 状态恢复、PIX/Debug Layer 仍待验证 | In progress |
| M2 | 最终修复 SDK-on `build-debug`、扩展 BIND-NULL 与两个 smoke 通过；旧 pair 分开封存 | 最终 pair 默认 alpha-test 三档/运动、Surfel/DDGI 启停、GI-off TAA/DLSS/FSR 有界检查通过；旧 opaque/input oracle 维持其版本边界 | 最终 alpha-test / active-GI GBV errors 0；host PIX 边界通过；replay 技术 FAIL / 用户例外放行 P016 | 两项资源绑定/状态缺口已关闭；PIX replay 不再阻塞本轮 M2，其余完整视觉等门禁仍 open | In progress / Partial |
| M3 | 未执行 | 未执行 | 未执行 | 未执行 | Pending |

## Blockers

- 旧 M2 alpha-test 默认并行/batched list HUNG（`0x887A0006`）由可选 GI 空 buffer 缺口触发；正式修复的首个 pair 默认配置 GBV 通过。
  active GI `gi-toggle-gbv-02` 的 1,062 个 ID 538（IB SRV state 未恢复 INDEX_BUFFER）保持历史 FAIL；补修后 `gi-toggle-gbv-03` 的 1,125 frames/errors=0。
- 原三个源码/hook/COM 阻塞均已修复并留证；旧验收记录保留为历史，最新事实见 `m0-repair-20261012.md`。
- 非 RTX 真机、修复后完整 SDK-off 构建/启动和完整 ImGui/最终后处理视觉矩阵尚未完成；不能以本机 RTX 门禁通过替代这些项。
- 最小化后恢复验证曾因测试驱动使用 non-activating restore 而暂停，需要实际恢复/焦点操作；捕获最终成功，但该场景的恢复延迟不作为性能或正常帧率证据。

### 已放行的验收例外

- PIX/NGX replay 图像等价：`WAIVED_BY_USER`（P016，2026-11-08）。原技术结果仍为 FAIL：新版 RMS 约 1.85、P99=3，门限仍 1/2；
  同帧 live SR 有效而 replay 与 seed 完全相同。不再阻塞本轮 M2，Nsight 补证不作为本轮继续的强制前置；详见 `m2-failure-analysis.md`。

### M1 当前记录（2026-10-12）

- 修改：`CommandBuffer::RecordNativeCallback` 将非空 callback 按值移动到现有 `CommandCustom`/`CommandPool`；DX12
  `ProcessGpuCommand` 在同一传入命令列表调用 callback 后使 graphics state cache 失效；`StreamlineDx12Bridge::GetNativeResource`
  返回带 AddRef 的 DX12 resource，并拒绝空/非 DX12 resource。未新增 command enum 或 queue。
- 源码检查：RenderGraph 先对 compiled usages 录制 `RequireState`，DX12 command group 按命令顺序在 GPU worker 录制；
  group 析构时才归还 command packets，state tracker 的资源强引用由 fence 完成路径释放。
- 验证：`cmake --build --preset build-debug` 和目标重编译成功；`StreamlineDx12BridgeSmoke.exe` 退出码 0，覆盖 WARP 下
  DX12 resource AddRef 返回、空/错误 backend 拒绝、32 次失败 proxy upgrade 不改变 device 引用数、GPU timer teardown 释放资源。
- Callback 生命周期测试尝试：独立测试目标无法从 Engine DLL 链接内部 `CommandPool::{Init,Get,Shutdown}` / `DestroyCommand`；未为测试目的
  扩大内部池的导出 API，删除了该试验目标。callback exact-once/析构仍只能通过源码审阅，尚无动态证据。
- 限制：未驱动 RenderGraph callback，也未证明 callback 在 GPU worker 上恰好执行一次；未验证 resize/recompile、DLSS 实际状态/barrier 与随后
  Draw/Dispatch。`ResetGraphicsStateCache()` 只让引擎后续 setter 重新下发状态，不能单独证明任意 native callback 后所有 D3D12 状态都已恢复。
  M1 保持进行中。

### M2 当前记录（2026-10-12）

- 修改：Camera 增加 DLSS requested / available / effective C++ API；`RenderPipeline::Render()` 在 Camera temporal prepare 前查询 SDK optimal render size，保留用户 `RenderScale`；有效 SR jitter 与 TAA pass 互斥。
- 新增 `StreamlineSrPass`：读取 CopyColor HDR、RFloat depth、motion vectors，创建 output-size RGBA16F UAV；先记录 spatial blit fallback，再在同一 RG 输出上执行 evaluate-local tags 的 DLSS Evaluate。RenderGraph resource state 传入 shader-resource 合并状态与 UAV 状态。
- Postprocess：`PostprocessStack` 优先使用 SR output；Bloom mip/output 和 ToneMapping 输出从 RG source `TextureDesc` 派生尺寸。
- SDK frame token 使用 RenderGraph 录制时捕获的 frame index；SL API 调用串行化。Evaluate 失败记录 viewport 请求，下帧切回 Camera 原 TAA/空间路径；失败时保留已生成的空间 fallback。
- Scene View Camera 面板新增 DLSS SR Off/Quality/Balanced/Performance 选择和状态文本；运行时用户选择 Quality 后报告了 896x512 viewport 绘制到 597x341 target 的 D3D12 warning，以及 DLSS Evaluate 失败。
- 诊断修正：用户复测仍出现 896×512 viewport 对 597×341 target 的 #1378，证明单靠 `CommandBuffer::Clear()` 重置不充分；DX12 `SetTarget` 现按当前 RTV/DSV 最小有效尺寸裁剪提交的 viewport/scissor，覆盖颜色与 depth-only 路径。
- DLSS 失败定位：SDK 2.14.1 的返回码 25 是 `eErrorInvalidParameter`。按 SDK 帧资源流程改为先提交 constants 和 `slSetTagForFrame`，再按 output size/mode 调用 `slAllocateResources`，最后用 viewport/frame token 执行 `slEvaluateFeature`；失败日志保留阶段和返回码。
- 崩溃根因修正：用户后续日志中的返回码 24 是 SDK 的 `eErrorExceptionHandler`，同时 `sl.common.dll` 捕获到访问冲突。检查 SDK 2.14.1 `commonEntry.cpp::setTagCommon()` 发现 `numResources` 按连续数组迭代，并为每个数组项继续遍历其扩展链；旧代码将 4 个 ResourceTag 串链后仍传数量 4，导致同一组资源被重复标记。现改为 4 个互不串链的数组项，并显式将未使用的 `cameraPinholeOffset` 初始化为 `{0, 0}`。
- 验证：针对 tag 数组和 constants 修正后再次运行 `cmake --build --preset build-debug` 成功，Engine、Editor、Test binaries 均编译链接。最新用户日志证明上一版调用仍有 SDK 崩溃；本轮修正后尚未重启 Editor 复验异常是否消失、viewport warning 是否消失或 DLSS Evaluate 是否成功。
- 诊断增强：失败日志现在包含 Streamline API 阶段和返回码，便于区分 options、frame token、资源分配、constants 与 Evaluate 失败。
- 限制：修复后的 viewport warning 和 DLSS Evaluate 结果仍待重启 Editor 复测；Depth/MV 矢量约定及实际 DX12 tracker/Streamline state 在 GPU 上尚未验证；M1 native callback 后完整 state restore 仍是前置风险。

## Next Step

最终 pair 的 BIND-NULL、active GI 和默认 alpha-test 三档 GBV 已通过。本轮两个已定位的资源绑定/状态缺口已关闭，先前 pair 保持原 binary 边界。
PIX 2603.25/2610.28 的捕获帧内实际 SR 输出与 replay 的差异已经确认；新版 capturer + replay 仍保留 seed。
该项已按 P016 记录用户例外放行，保留技术 FAIL，不再继续把 PIX 排查或 Nsight 补证作为本轮 M2 的前置阻塞。
下一步继续 M2 的完整 WaterGrass/蒙皮/动画视觉、剩余输入约定和 Inspector 等门禁；M0/M1 缺口不变，M2 仍 Partial，M3 不开始。

### 2026-11-07 · M2 接续：录制帧快照与隔离 RTX 验证

- 接续 HEAD：`0a80f35ebccc1e7ba4ca988dd493a28b8e6ffd94`。启动时已有 FSR 文档归档、架构/AssetPreviewMaterial/water shader 和 FSR 测试修改，全部保留。
- 当前源码已共享 DLSS/FSR temporal resolver、原生 SceneView selector、SR color-domain bridge 与 overlay depth raster；旧 M2 描述不再代表全部现状。
  已审阅 FSR 已归档进度及实际已有证据，但不将别的 binary pair 的 FSR/DLSS 结果冒充本轮验收。
- 发现：FSR callback 使用 `SuperResolutionFrameData`，DLSS callback 仍捕获 raw Camera 并于 worker 读取矩阵、尺寸、quality/reset。
  本轮统一使用录制时的值快照，去除 callback 的 Camera 捕获；failure/history key 改用已有 `Camera::RuntimeId()`，避免 content hash 混淆相机实例。
- 扩展 bridge smoke：源 Camera 改尺寸/quality/位置并销毁之后，已录制 metadata 与 current-clip→previous-clip 重投影仍保持原帧值。
  DLSS 入口检查实际 native 输入/输出尺寸匹配快照，Debug opt-in 记录 `DlssDispatch` 返回值及帧参数；Debug pre-evaluate failure 仅用于合成回退测试。
- 测试入口：`Test/RunStreamlineM2EditorAcceptance.ps1` / `StreamlineM2EditorAcceptance.mjs`；复用现有隔离 runner 的项目/config 保护、受控关闭、binary SHA 与 InfoQueue/GBV。
  产物根：`F:/AiluEngine/TestArtifacts/streamline_m2_20261107/`。Normal、MissingRuntime、EvaluateFailure 分开运行；每个 case 使用新目录。
- 首次 `cmake --build --preset build-debug`：Engine 链接 `LNK1116 / error 112`（F 盘空间不足）；没有 C++ 编译错误。
  对 `F:/AiluEngine/build/debug/` 生成缓存做 NTFS 无损压缩后重试同一 preset；未删除旧证据或修改构建配置。最终结果见下方记录。
- 本轮验证已结束；M2 保持 In progress / Partial，M0/M1 原验收缺口不变。SDK 约定依照本地 v2.14.1 headers 及官方版本化指南：
  https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.1/include/sl_consts.h 、
  https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.1/docs/ProgrammingGuideDLSS.md 。
- 第一 candidate：Engine `4EB8347FB5CF10C28D4BB699C847FEB0389DA65CDA2C4CA917BA825FFD6DF1E5` / Editor
  `E3B57F0C750B6853DC16F173FA805F5679E3C0442D68FC1A22F86018BF23C14D`。`normal_gbv_01` 正常退出、1,690 次 Evaluate 返回 0，
  1,974 frames / errors 0 / warnings 283；22 组 capture 均连续、数值有限、尺寸吻合；Q/B/P 为 `512×256 / 445×223 / 384×192 → 768×384`。
  三档静止 ROI 最大 RMS `0.32424 / 0.31622 / 0.33405`、P99=1（门限 RMS≤1/P99≤2）。实际查看 contact sheet 可见天空/几何、Resize 和 TAA/Spatial 输出。
  这只是 snapshot 修正后、MV 方向修正前的有界证据，不是最终 pair 或完整运动质量通过。
- 进一步发现并修正 MV 方向：引擎 `motion_vector.hlsl` 输出 `current_uv - previous_uv`；SDK v2.14.1
  `shaders/mvec.hlsl` 的 camera reconstruction 最后取负后转 pixel-space，而 `dlssEntry.cpp` 在 `cameraMotionIncluded=true` 时绕过该转换，
  直接设置 `MV_Scale = mvecScale * renderSize`。因此 bridge 的 `{1,1}` 不符合本引擎输入，改为 `{-1,-1}`，不改变全局 MV texture。
  依据：https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.1/shaders/mvec.hlsl 与
  https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.1/source/plugins/sl.dlss/dlssEntry.cpp 。
- `fault_gbv_01` 在第一次 shader/PSO 初始化期间的 automation write 超时，driver exit 1，Editor 最终强制退出；此轮为 FAIL，不提供 Evaluate failure 验收。
  驱动已增加任何 mutation 前的 read-only frame warm-up；下一轮使用新目录。工作区保护文件 hash 全部恢复。
- MV 修正首次链接报 `LNK1201`（Engine_d.pdb）；对生成输出做无损压缩后，同一 `build-debug` 重试通过。
  最终 pair 在 `normal_gbv_02` 扩展验证相机/物体 MV 独立方向、Main 三档及 Bloom 输出尺寸；不混用上一 candidate 的结果。

#### 最终 candidate 的已完成验证

- 最终 Engine `E613F89585DBEEEA047A6399B0F43CF009E21CF5B088F18FE20A9FE07CF8B2B9` / Editor
  `BDA05B3624E1A2312822491838204CB737152C415E9715E8646F720F92E54B99`。SDK roots 由当前 Debug cache 指向
  `Engine/Ext/Packages/streamline-sdk-2.14.1`（ON）；RTX 5070 / Windows `10.0.26220` / NVIDIA driver `32.0.16.1742`，见 `environment.json`。
- `cmake --build --preset build-debug` 最终退出 0（`build-mv-direction-retry.log`）；target-specific Debug build 后
  `StreamlineDx12BridgeSmoke`、`CameraTemporalHistorySmoke` 均退出 0，test-side Engine SHA 与上述最终 Engine 一致（`smoke-results-final.json`）。
- `normal_gbv_02`：driver/Editor exit 0，受控关闭；4,708 次真实 Evaluate 均 result 0，camera/frame 无重复；每个 camera/reset revision 的首个 dispatch reset=true，且恰一次。
  InfoQueue callback + GBV：5,091 frames / errors 0 / warnings 287。警告不等于零；完整 messages log 原样保留。
- 33 组 capture 均数量、连续 engine frames、维度及 finite 数值检查通过。Scene Q/B/P：`512×256 / 445×223 / 384×192 → 768×384`；
  Main Q/B/P：`509×241 / 443×210 / 382×181 → 763×362`。Main runtime camera id=3，Scene id=1；模式和 SDK log 与实际资源尺寸一致。
  Bloom 输出为 `768×384`；1600×900 / 1280×720 window resize 后实际 Scene output 分别 `960×512 / 768×384`，不把窗口尺寸冒充相机输出尺寸。
- Scene 三档静止 FinalBlit 各 16 帧，RGB8 ROI x=25–75%、y=12.5–50%，最大相邻 RMS `0.34007 / 0.32371 / 0.33624`、P99=1，
  均满足 RMS≤1/P99≤2。Depth 为 R32_FLOAT、finite、范围 `[0, 0.01307]`；源码 CopyDepth 传递设备深度，完整重投影幅值/jitter 对齐仍待独立核验。
- 相机向右 / 向上 / 物体向右的 64 帧 MV 序列，信号像素 `45,642 / 71,976 / 3,136`，raw UV 符号分别 `− / + / +`，100% 符合独立运动方向预期；
  SDK diagnostics 中 scale 均为 `(-1,-1)`。物体 world matrix 与相机请求均恢复。实际查看 `m2-review.png`，Scene/Main 三档、cut/motion、resize、Bloom、TAA/Spatial 均有预期天空/几何。
- `fault_gbv_03`：最终 pair，Debug pre-evaluate failure 在 frame 76 触发；该帧 vendor output 的 1 帧 DDS finite 且已有非均匀场景颜色，证明空间 seed 在此失败点有效。
  后续 TAA 8 帧、FinalBlit 16 帧和 Spatial 8 帧通过；driver/Editor exit 0；GBV 278 frames / errors 0 / warnings 288。
  这是 SDK 未写 output 前的合成故障，不证明 SDK 已部分写坏输出之后的恢复。
- `fault_gbv_02-runner.log` 是旧 RHI fixture 路径已不存在导致的 pre-launch FAIL；未运行 Editor。已从本轮 `normal_gbv_02/project` 保存
  `scene-fixture/`（Assets/Library/project config）并冻结 layout/hash，再运行上述 fault case；没有重建或覆盖旧 RHI 证据。
- `missing_gbv_01`：最终 pair，实际 runtime 不含 `sl.interposer.dll`，启动日志明确 native DX12 fallback；没有 DLSS Evaluate。
  TAA 8 帧、FinalBlit 16 帧、Spatial 8 帧通过，实际检查 fallback contact sheet 可见天空/几何；driver/Editor exit 0；GBV 264 frames / errors 0 / warnings 287。
  这是 SDK-on binary 缺运行时回退，不是完整 SDK-off 编译或非 RTX 真机证据。
- 所有 final cases 使用独立 runtime/project，未保存测试场景修改；workspace-integrity 均 Restored=true，均受控正常关闭，运行结束无遗留本轮 Editor。
  `sealed-runtime-final/` + `sealed-hashes.json` 固定最终 binary/SDK；`final-tools/` + hash manifest 固定工具源快照（复验仍从仓库 runner 入口执行）。
  `acceptance-matrix.json` 汇总当前结果和未完成门禁；`source-hashes-final.json` 固定本轮源码。测试不产生 FPS/性能结论。
- 结论：本轮已补足 M2 的真实 Evaluate、部分输入方向、Scene/Main 输出、postprocess、切换/Resize 和 pre-evaluate 回退证据。
  M2 不标记 Passed：仍缺 native PIX/state/SL tags 检查、独立完整 depth/MV magnitude/jitter 重投影、alpha-test/蒙皮/透明运动及 Inspector 的完整门禁。
  不对性能、全部材质、native UI 两主题或 M0/M1 完整门禁作扩张结论；M3 未启动。

## Known Follow-ups

### 2026-11-07 · M2 第二次接续：native PIX 与独立输入 oracle

- native PIX / input oracle 使用上一轮封存 Engine `E613F895...CF8B2B9` / Editor `BDA05B36...E54B99`；后续 GPU HUNG 诊断另行构建封存，不能继承原 pair 验收。
  `RunStreamlineM2EditorAcceptance.ps1` 增加独立 driver、PIX backend 和 material fixture 参数；本轮新证据仍在 `streamline_m2_20261107/` 下的新目录。
- `native_pix_01`：driver/Editor exit 0，真实 DLSS active；38 MB `dlss.wpix` SHA `13ECD74EFC3C872CD37F8A2DEFC9602B43BA749D24D579E39D055CFAECAE1804`。
  PIX 2603.25 独立 playback、debug-layer playback 和 C++ export 均退出 0。此工具不输出 InfoQueue 计数，不以此替代独立 live GBV。
- 实际 C++/event export：Depth resource 15（R32_FLOAT）、MV 18（RGBA16F）、Color 296（R11G11B10）均为 512×256，进入 SR 时为 combined SRV；
  output 297（RGBA16F + UAV，768×384）由 seed RTV→UAV，SDK 后 UAV→combined SRV。
  同一 native list 在 `SuperResolutionRestorePreExposure` 的实际 Draw 之前重绑 scissor/viewport/RTV/root signature/PSO/topology/heaps/descriptor table/IB。
  这是实际 fullscreen consumer 的 host boundary 证据，不覆盖任意 native callback 的 vertex/compute/root-slot 或动态 blend factor 恢复。
- PIX **replay 图像等价 FAIL**：实际 FinalBlit Draw 174 的 DDS 对 live before/after 的 RGB8 RMS `2.72663 / 2.70581`、P99=7，超出 RMS≤1/P99≤2。
  已检查 `pix-review.png`；export 的 NGX marker 内没有可见 Dispatch。不能把 replay exit 0 视为 DLSS kernel/算法 replay 通过；失败图像、DDS、export 和日志均保留。
  R11G11B10 PNG `save-resource` 返回 `PIXTOOL99999 / 0x80070032`，直接导出 Draw 174 的 DDS 成功；按引擎 PngCaptureEncoder 的 transfer function 生成 review。
  因果尚未证明，不据此修改 renderer 或 SDK；官方 RTXPT 同样建议 Nsight，并提示其他工具的 Streamline/NVAPI 兼容边界：
  https://github.com/NVIDIA-RTX/RTXPT/blob/main/README.md 。
- `inputs_gbv_01`：driver/Editor exit 0，live GBV 579 frames/errors 0/warnings 288。read-only inspection 获取 9 个实际 mesh 的 108 个 world triangles；
  CPU Möller–Trumbore rays 不读取 GPU depth/IVP 来构造预期表面，按实际 SDK frame jitter 与稳定 VP 投影，对 16 帧 R32 depth 每帧约 280 个内部像素检查通过。
- 静止 MV 最大 `0.00003052 px`；双向单帧相机横移各只有 1 帧有效 MV，独立 geometry 重投影 P99 `0.007524 / 0.007603 px`（门限 `<0.02 px`）。
  反号 negative control 的 P99 `17.1466 / 17.1325 px` 被拒绝；反转 depth control 也被拒绝。16 个 projected UV/jitter/SDK 样本最大差 `0.0001143 px`（门限 `<0.001 px`）。
  这补足固定 opaque fixture 的 depth、MV 幅值/方向、jitter 单位和 Y 方向证据；不扩张到蒙皮/alpha/透明 deformation。
- 当前继续 `alpha_gbv_01` 的 HDR alpha-test/TAA/DLSS 材质与运动检查，后续验证实际 WaterTest 透明水和草；M2 仍 Partial，M3 未启动。
- 新的实际阻塞：`alpha_gbv_01` 完成 TAA/Bloom/static/motion 后，首个 Quality Evaluate frame 340 返回 0，但约 6 秒后 GPU TDR，
  InfoQueue `severity=1 id=232 / DXGI_ERROR_DEVICE_HUNG`；341 frames/errors 1/warnings 289；Editor exit 1，driver 因断管未结束 Promise 而 exit 13。
  这不是抓帧成功，也不能标作材质通过。`alpha_gbv_dred_01` 用同一旧 pair 开启 DRED 再现首个 Evaluate frame 346 后同样 TDR。
- 诊断发现：`ReportDeviceRemoved()` 仅在 Present/Resize/Upload 错误路径调用；本次先在 worker 提交/录制路径失败并 RequestExit，未输出 DRED。
  已给 `GpuCommandWorker::RunAsync` 的 std::exception 路径补现有 DRED report 调用（S_OK 只触发真实 device-removed reason；健康设备直接返回）。
  新 binary 仅用于接续诊断，不能继承原 pair 的完整验收。第一次 Debug 链接 LNK1201；旧测试 Editor 退出后已确认 PDB 独占访问可用，正在重试同一 preset。
- 测试 pipe helper 增加 incomplete-response close rejection，避免 Editor 死亡后悬空 top-level await 使 driver 跳过失败记录/恢复。
  现有 FSR 隔离 runner 仅新增 `EnableDred` 选项，作用于副本配置；原有 dirty 内容和用户配置保留。先诊断本阶段 GPU HUNG，不继续 WaterGrass 或 M3。
- 诊断 pair 01：Engine `EB02BC342E3499CB2310857BFA92B0C9F0E20143EA0C83C2054BF5211A0D5F3E` / Editor 沿用 `BDA05B36...E54B99`；
  `build-worker-dred-retry.log` Debug PASS，两个相同 smoke EXE 在诊断 DLL 上均 exit 0（对应 `*-diagnostic/result.json`）。
  `alpha_gbv_dred_02` 再现 HUNG，新的 report 生效：reason `0x887A0006`、page-fault VA=0、首个未完成节点 `completed=120/137, DrawIndexedInstanced`，
  其余多条后续 list 完全未执行；不能由 CPU Evaluate result=0 推断 GPU 已成功执行 DLSS。原 node/list 未命名，因此尚未定位具体业务 pass。
- `RpcCloseProbe.mjs` 的独立断管控制：旧 helper 2500ms deadline 后仍无响应（EXPECTED_FAIL），修正后明确 rejection、8 次有界尝试，1265ms 完成。
  `alpha_gbv_dred_02` 已能写 `driver-failure.json` 并 exit 1，不再 exit 13；失败进程均保留原目录且无强制终止。
- `alpha_debug_dred_01` 使用诊断 pair 01，保留 Debug Layer/DRED、仅关闭 GBV，仍 HUNG；首个未完成 Draw `56/63`。
  此故障路径未生成完整 native-validation report，不能报告为 errors 0；这排除了 GBV-only 假设。
- 诊断 pair 02：Engine `5C0046CD980AD68143B3671A3922D6E49CB7A24EE94E248E6B84AE1D9666E830` / 同 Editor；
  `build-dred-markers.log` Debug PASS。DRED 开关启用 native list 名和现有 PIX pass markers，不加载 capturer。
  `alpha_debug_dred_marked_01` 首个未完成节点为 `GpuCommandWorker[6-16] DeferredLightingPass`, `77/85 DrawIndexedInstanced`；
  后续 `[17-27] BloomDownsample_4` list 为 `0/171`。CPU Evaluate 返回 0 不能证明 GPU 已走到 SR；仅凭最后 group 名不能确定具体卡住的 pass。
- `alpha_debug_unbatched_01` 是无效的 batching 对照：`EnableCpuStateBatchedSubmission=false` 的字段当前没有源码消费点，DRED 仍为相同多 Pass list。
  此轮 HUNG 且最终强制结束（Editor exit -1），保留失败证据；不据此排除 batching。撤掉无效 runner 选项，改为 `DisableGraphicsJobs` 对应实际 `enable_graphics_job=false`。
  `alpha_debug_serial_record_01`（同诊断 pair 02、保留 render thread、实际 graphics jobs OFF）已正常退出：
  Debug Layer 1,121 frames/errors 0/warnings 290，793 次 Evaluate result 0；TAA/DLSS 三档共 15 组连续捕获完成、finite/尺寸通过。
  三档 vendor 最大 HDR RGB `1.2744/1.2749/1.2766`，Bloom 平均 RGB 增量约 `0.0353`；实际检查 contact sheet 可见镂空几何和运动。
  只证明串行逐 Pass 配置有界通过，不作为默认并行配置或完整视觉认证；问题已缩小到并行录制/共用 native list 路径。
- 诊断 pair 03：Engine `64FA5E98F10A28CC65F7803EF2763F1ABDE4854FA7550B9F497E16DBF81AE934` / 同 Editor；
  `build-dred-context.log` Debug PASS。启用现有 Settings1 breadcrumb context，将已有 PIX 标记加入 report。
  `alpha_debug_dred_context_01` 恢复正常 graphics jobs 后仍 HUNG，后续强制结束；context 证据为 `DeferredLightingPass` 从 breadcrumb 74 开始、未完成 Draw 位于 77。
  这将未完成 Draw 定位至实际 lighting consumer；`PostprocessOverlayDepth` marker 从 17 开始，不能将其当作已证明的直接故障点。
- 临时 lighting-rebind 探针（Engine `C477D348C0B631F5994EEB74AFF4467DE9AE9A59F95827A33A4C69E522AFBCD8`）：
  只在 lighting group 入口 `ResetGraphicsStateCache()`，保留正常并行/共用 list；Debug build PASS，但 `alpha_debug_lighting_rebind_01` 同位置 `77/85 DrawIndexedInstanced` HUNG。
  探针无修复作用，已撤回；patch/hash/失败产物留在 F:。不能保留无因果依据的每帧 cache flush。
- 临时 single-group-parallel 探针（Engine `6FC95E9F6D097A2E5855EEA382C915864E91696D76649498FDB65DE526856390`）：
  只将每条 native list 的 batch 改为一个 group，保留并行 jobs；Debug build PASS，`alpha_debug_single_group_parallel_01` 正常退出，
  1,377 frames/errors 0/warnings 290、973 次 Evaluate result 0；15 组捕获及 HDR/Bloom 数值检查通过。只缩小至同一 list 内跨 Pass 交互，未确认具体根因。
  正式 batching 已恢复，临时探针已撤回；`build-dred-restored.log` Debug PASS。
- 当前正式诊断源码的最终封存 pair：Engine `58B409A2A377D0E53D2E41CABEF3AD5289EEDE5A971E32F378636C60A4E0B717` / 同 Editor，
  `diagnostic-runtime-final/`；两个最小 smoke 都 exit 0（`*-dred-final/result.json`），新增 PowerShell/Node/Python 工具语法检查通过。
  这只记录最终诊断源码的 build/smoke，不继承旧 pair 的全部运行验收；生产 shader、batching 和 cache 行为未作猜测修复。
- 隔离 shader input probe：`PrepareLightingInputProbe.py` 仅修改 runner-owned clone，在 lighting 入口对 lights、probe capacity、GI flags 不符时输出 HDR sentinel。
  `alpha_debug_lighting_inputs_01` 使用诊断 pair 03、正常 graphics jobs/batching，正常退出；Debug Layer 1,951 frames/errors 0/warnings 290。
  TAA/三档各 4 帧后期 lighting 捕获均无 sentinel；新增早退控制流可能改变编译/反射，且这些捕获未覆盖最初过渡帧，故不能视为正常 shader 修复或排除输入问题。
  `alpha_debug_lighting_inputs_transition_01` 已正常退出，Debug Layer 1,949 frames/errors 0/warnings 290；最初 16 帧 output-size seed 从首个 Evaluate frame 536 开始，
  同样未观察到 sentinel。它仍然改变 shader 控制流/反射，不排除原 shader 下的可选 GI binding/raw CB/list resource 问题，也不构成正式修复。
  所有 shader 改写留在 F: clone，主仓库无此 probe。
- 收尾：本次扩展的 14 个隔离 case 的 workspace-integrity 均 Restored=true；失败/强制结束 case 和不完整 report 保留，未归并为 PASS。
  所有测试 Editor/driver 已退出。`extended-acceptance-matrix.json` 汇总输入/PIX、失败复现、单变量对照和诊断边界；
  `extended-tools/` 与 `extended-source-hashes.json` 固定工具/源码，原 `acceptance-matrix.json`、原封存 pair 及旧 FAIL 目录未覆盖。
  默认配置 HUNG 尚未修复；不继续 WaterGrass、蒙皮、Inspector 或 M3，不提供性能或完整视觉认证。

### 2026-11-07 · 用户要求排查未通过原因

- 诊断记录：[m2-failure-analysis.md](m2-failure-analysis.md)，产物 `F:/AiluEngine/TestArtifacts/streamline_m2_cause_20261107/`。
- 已确认源码链：GI 不可用/关闭 → Material snapshot 跳过 nullptr → RHI 未提供有效空 buffer table；lighting 原 shader 仍声明七个相关槽位。
  不改 shader/布局/jobs/batching，显式 null 绑定使三档/运动通过；同 binary 仅分配/复制/保活而不绑定仍 HUNG，DRED 再次指向 lighting Draw。
- 两个配对 GBV case：allocation-only 578 frames/errors 1/warnings 290、reason `0x887A0006`；绑定后 1,185 frames/errors 0/warnings 290，正常退出。
  另一个 binary 的 Debug 1,707 frames 和 GBV 1,245 frames 均 errors 0/warnings 290；三次正对照 HDR/Bloom/连续捕获检查通过。
  这定位本 fixture 的空绑定触发链，未证明七槽中的最小单槽或具体驱动预取机制。
- PIX：同一原 capture 的 seed Draw 97 / restore Draw 140 导出 DDS 全文件 SHA 相同，RGBA exact fraction=1、RMS/P99/max=0；
  与原 live 图像不等价一起证明该捕获/回放路径保留空间 seed，不能认证 NGX replay。捕获端与回放端丢失尚未区分。
- 探针首轮 Engine 编译失败：`D3DGraphicsPipelineState.cpp` 对 unordered_multimap 使用 `.at`（C2039）；改为遍历实际反射 binding map 后 Debug 构建通过。
  临时 C++ 探针已按字节备份恢复，未改生产 lighting shader；触碰恢复文件的时间戳后执行 `build-debug`，确保重新编译原文件，构建退出 0。
- 收尾：恢复后 Engine `4CF990C94E03B6B6976D36212CD87391782572768925699B10E9AEE8E125026C`，bridge/Camera 两个 smoke 均 exit 0。
  此结果仅为恢复后的 build/smoke，不继承诊断 binary 的 GPU acceptance。四轮 case 的工作区配置均恢复，测试 Editor/driver 全部退出。
  产物包含 `cause-analysis.json`、原始 DLL/source/patch/hash、GBV/DRED/captures 和 `restored-smoke-results.json`；
  生产 D3DGraphicsPipelineState.cpp 与排查前逐字节一致，默认配置故障仍待正式修复。

- SR 成功后再评估 RR 与 FG 独立接入计划；不在 M0 阶段创建空 Feature 接口体系。

## Outcomes

- [ ] M0 SDK & Hook 通过
- [ ] M1 原生命令/资源桥接通过
- [ ] M2 DLSS SR 图像闭环通过
- [ ] M3 工程稳定性通过

### 2026-11-07 → 2026-11-08 · 正式空 buffer / IA state 修复与默认配置复验

- 授权：用户明确选择“修复刚定位的问题”。源码实现与精确语义见 `m2-failure-analysis.md` 和 `Doc/architecture/rhi-dx12.md`。
  修改范围为 MaterialDrawState、graphics replay、DX12 shader snapshot/native view metadata/descriptor cache 及 DeferredLighting 的 Surfel 关闭路径。
  不改 shader、SDK、root layout、graphics jobs、batching；null staging descriptors 由既有 manager 持有，copy/retain/retire 沿用 recording owner 和真实 Fence。
- 新产物根 `F:/AiluEngine/TestArtifacts/streamline_m2_fix_20261107/`。全量 `cmake --build --preset build-debug` 退出 0；
  `RhiValidation --case BIND-NULL --gbv --warmup 0 --iterations 1` 的 `bind-null-gbv-02` 退出 0、完整 callback errors=0。
  同 list real/null/real 三次绘制五种 buffer SRV 的 192 通道精确等于 28/0/28；空 UAV 不误写旧资源，恢复后写 12。
  未赋值资源 negative control、local-null/global 优先级、旧 snapshot 不变性均通过。首轮测试的 CPU upload/UAV 读回 oracle 错误保留在 `bind-null-gbv-01`，
  修正测试后通过，未为此修改引擎。public-header boundary checker、CameraTemporalHistorySmoke 和 StreamlineDx12BridgeSmoke 均退出 0。
- 新 pair：Engine `47CD0CC14AB6A54D95971E221F0F17BF1E12CD04C53B73EE0BD925249919B73C`；
  Editor `1E79530DC9EADD99C2CCCD14C03A774ED8B21E5E5A54D5EF0E2795F73EEA8FCE`。
  `alpha-gbv-01` 使用原 AlphaTest fixture、Scene Camera、原 lighting shader（SHA `DB1C137B28C22B807CD0B8BD6A969F64BDD413AC4341A743AAD6B7275EA5875A`）、
  render thread/default jobs/batching；1,291 frames、GBV errors=0/warnings=290，945 次 DLSS Evaluate 返回 0。
  TAA 与 Q/B/P、HDR >1、Bloom 增加能量约 0.0353、静态和运动连续帧检查通过。Editor/driver 退出 0，无强杀，workspace-integrity 全部 Restored。
  已检查 contact sheet，所选样本无明显黑屏或整图损坏；完整视觉/运动/全部材质认证继续 Pending。
- active GI 回归：`gi-toggle-gbv-01` 因隔离包缺 FSR 运行库而主动中止；关闭窗口后 driver 连接失败，runner 最终强制结束，整轮不计作有效验收。
  FSR 文件已补入封存包；源码与 Editor/Engine SHA 未变化，SDK 清单记录在 `binary-hashes-with-fsr.json`。完整包 `gi-toggle-gbv-02` 流程及正常退出完成，
  但 1,173 frames/errors=1,062/warnings=292，全部 errors 为 ID 538，具体原因与补修见 `m2-failure-analysis.md`。
- IA state 补修后完整 `build-debug` 与三个 targeted targets 均退出 0；两个 smoke 在新 Engine 上再次退出 0。
  新封存 Engine `DE72D3E286865D07A319D2EF859573DC4D48DDB1009133B84469BD3B90908ACF`，Editor SHA 不变，位于 `sealed-runtime-state-fix`，
  SDK 清单为 `binary-hashes-state-fix.json`。扩展 `bind-null-gbv-03` 退出 0、完整 GBV errors=0，空绑定/像素/UAV/两次几何 SRV round-trip 均通过。
  `gi-toggle-gbv-03` 完成两次 Surfel 启停、DDGI 添加/移除及 GI-off TAA/DLSS/FSR：1,125 frames、GBV errors=0/warnings=292，
  742 次 DLSS、259 次 FSR Dispatch 返回 0；11 组/56 帧连续、finite、非黑 final output 与模式检查通过。
  Editor/driver 退出 0，无强杀，workspace-integrity 全 Restored；不认证 GI 图像质量。
  最终 pair 的 `alpha-gbv-02` 于 2026-11-08 完成：1,303 frames、GBV errors=0/warnings=290，952 次 DLSS Evaluate 全返回 0；
  TAA/Q/B/P、HDR/Bloom（平均增加能量约 0.0353）、静态/运动连续帧有界数值通过。Editor/driver 退出 0，无强杀，workspace-integrity 全 Restored。
  已检查最终 contact sheet，无明显黑屏/整图损坏样本；完整运动/全部材质视觉验收继续 Pending。
  当前分析器对旧 `gi-toggle-gbv-02` 保持 EXPECTED_FAIL，未放宽 errors=0 门禁。所有失败/中止产物保留，未删除或覆写。
  `VerifyFinalFix.py` / `final-fix-verification.json` 核对最终两轮同 pair、原 shader SHA、当前源码 hash、GBV、数值报告与工作区恢复，全部通过；
  最后 `git diff --check` 通过（仅既有 LF/CRLF 提示），无遗留本轮 Editor/RhiValidation 进程。
  本轮实际 `nvidia-smi` 为 RTX 5070 / 617.42（`gpu-environment.txt`）；上方旧环境表的 610.88 是历史记录，不作为本轮 driver 事实。
- 原 PIX replay FAIL、旧 opaque/input/fallback 的 binary 边界及 M0/M1 缺口保持原记录；M2 仍 Partial，M3 未开始。

### 2026-11-08 · PIX 同帧 GPU readback 与双版本对照

- 产物 `F:/AiluEngine/TestArtifacts/streamline_m2_pix_20261108/`，复用最终 DE72 Engine / 1E795 Editor，不重编或修改引擎。
  诊断范围与完整 SHA/结果见 `m2-failure-analysis.md` 的“捕获帧内的实际 GPU 输出对照”。
- `live-readback-2603-03`：128 帧 181..308 覆盖 PIX 捕获 frame 214；live vs replay 线性 RGB RMS 0.005594、max 0.20517，
  replay vs seed RMS=0、exact=1。旧回放器 FinalBlit RGB8 RMS 1.741/1.736、P99=3，原 RMS≤1/P99≤2 门禁 FAIL。
- 2610.28 直接打开旧格式被明确拒绝；`upgrade-gpu-capture --dest` 在副本转换并核验 hash 祖先后回放成功，图像仍与旧 replay 完全相同。
- `live-readback-2610-01`：portable launcher 和实际加载的 `WinPixGpuCapturer.dll` 版本/SHA 均核验为新版；
  128 帧 156..283 覆盖 frame 187，live vs replay 线性 RGB RMS 0.005658、max 0.24951，replay vs seed 逐值相同。
  FinalBlit RGB8 RMS 1.841/1.848、P99=3，保持 FAIL。Editor/driver/PIX launcher 全退出 0，无强杀、workspace-integrity 全 Restored。
- 失败/negative controls：`2603-01` 启动前写入超时并强制结束，无有效捕获；驱动补启动帧等待。
  `2603-02` 捕获 208，但读回只覆盖 176..207；严格同帧 guard 拒绝，不拿 207 冒充 208，窗口扩大到 128 后获得有效同帧证据。
  原 capture 没有 gold screenshot，CLI 明确返回 0x80004003；未使用缺失 screenshot 当证据。上述失败产物均保留。
- 新增 `StreamlineM2PixReadback.mjs`、`AnalyzeStreamlineM2PixReadback.py`，验证 native DDS 格式/长度、捕获 SHA、正常退出/恢复、唯一 frame、连续性及像素差异。
  runner 增加可选 `PixToolExecutable`，按隔离 exe 路径识别真实 Editor child，核验注入 DLL，分别记录 launcher/Editor 退出。
  PIX 2610.28 的微软签名已验证，工具只提取到 F: artifact，原已安装 2602.25/2603.25 保留；未更换 GPU driver。
- 本轮确认为 PIX 对当前 NGX 路径的记录/回放覆盖缺口；尚不能归因到某个私有函数或 PIX 内部单一环节。
  NVIDIA RTXPT 官方 Known Issues 对 PIX 与 NVAPI/Streamline 的兼容性说明仅为外部佐证，不替代本项目实际验收。
  M2 仍 Partial，M3 未开始；两处资源绑定/状态修复的既有通过结论不受此工具链问题覆盖。
- 最终 `VerifyPixDiagnosis.py` / `pix-diagnosis-verification.json` 核对三组结果、同 pair、转换前后各 DDS 全文件 SHA 完全相同、新 capturer 版本及既有源码 hash，
  诊断证据检查通过，PIX 图像状态仍为 FAIL；原引擎源码未变化。Node/Python/PowerShell 语法与 `git diff --check` 通过，无遗留本轮 Editor/PIX 进程。

### 2026-11-08 · 用户批准记录放行

- 用户原话：“记录放行”。执行 P016：仅放行本轮 PIX/NGX replay 图像等价项，状态 `WAIVED_BY_USER`；原 FAIL 和全部证据不改写。
- 已同步 README、当前 M2 的验收条目、本文件 Current Milestone/Validation/Blockers/Next Step 与诊断记录。
  本次仅更新文档；不修改分析器、门限、原始 artifact 或引擎代码，不重新运行已完成验证。M2 整体仍 Partial，M3 未开始。

## Resume Protocol

每次新 session 先读取 README、本文件和当前 mX，检查工作树；完成当前阶段前严禁跳下一阶段。重要变化写 Decision Log；构建失败及复现日志写 Validation/Blockers，保留未完成步骤。阶段完成后更新 `Current Milestone`、`Next Step`。
