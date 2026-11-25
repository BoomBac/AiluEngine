# M5 — 全调用方收口、验证矩阵、破坏性迁移完成

## Purpose

在前四阶段已经拥有唯一有效渲染数据流后，删除剩余历史 API / 隐式耦合，完成运行时、调试工具、图像、GPU 资源、性能和构建的系统性验收，为下一阶段 Forward+/第二 Backend 留下干净基线。

## Scope

- 清除旧接口、旧命名、过渡字段和不必要的 include；消除 Engine ↔ Editor ↔ RHI 非法依赖。
- 建立可重复的 RenderPath/View/Capture/Output 集成测试。
- 验证 Editor Feature 动态注册/注销、Frame Debug、RenderGraph Snapshot、Preview 与 Automation 关键工作流。
- 对比重构前后性能、CPU/显存占用、资源数和重复数据准备次数；修复明显退化。
- 补充最终最小架构说明和后续 Forward/Mobile 扩展指引；不扩建管理框架。

## Non-goals

- 不做新的 GI/后处理算法质量提升；不借验证机会加入 Async Compute / Parallel Record。
- 不重新引入 Legacy API 或兼容 Wrapper 以躲避测试失败。
- 不基于局部帧时间浮动做没有证据的大型优化。

## Architecture Constraints

- 只有一个真实主数据流：Frame → Scene → View → Path/Feature → Graph → RHI/Present。
- `RenderPipeline` 不应持有 Primitive/Cull 内部算法，`Renderer` 不应直接决定 Editor 工具生命周期；Feature 不应访问可变的全局 CurrentCamera。
- `RenderGraph` 仍然具有自包含的依赖、Barrier、Debug Snapshot 逻辑；RHI 不能 include Editor 或高层 Renderer feature。
- 不允许存在 `#if LEGACY`、`TODO re-enable non RG rendering` 等默认死路径。

## Baseline

- 本压缩包中 `RenderPipeline.h` 持有旧数据与 Vector<Renderer>，`Renderer.h` 暴露完整旧 API，Editor 和 Automation 多处依赖 `GetRenderer()` 与 `GetRenderGraph()`。
- M1–M4 完成后的实现必须形成阶段日志/截图/性能基线；M5 不能替代之前的验收。

## Target Outcome

- 代码中零活跃旧 RenderObject/FramePacket、传统 Pass Execute、Legacy Graph Off、静态 TaskPass、伪多 Renderer 容器。
- Build + Render + Probe + Capture + Editor UI + Graph Debug 功能通过；CPU/GPU 性能可解释且无明显无界资源增长。
- 未来新增一个 Forward RenderPath 的主要改动点可以清楚定位，不需要重写 Pipeline/SceneRenderPreparation/RenderGraph。

## Relevant Files

- 前四阶段的所有变更文件与所有调用方（Engine/Editor/Automation/Resource/Scene/RHI）。
- `Engine/Src/Framework/Common/Application.cpp`, `Engine/Src/RHI/DX12/D3DContext.cpp`, `Engine/Src/Render/RenderGraph/*`
- Editor `RenderView`、`EditorLayer`、`RenderGraphTextureWindow`、`PickPass`、`EditorDebugFeature` 与截图自动化。
- 项目实际使用的 Build 工程文件、资源脚本、Shader 编译脚本与已存在测试工程（执行阶段核实，不假定目录结构）。

## Milestones

### 实施顺序

1. **接口清点**：全仓 `rg` 旧符号与非预期 `Renderer`/`RenderingData`/`RenderGraph` 直接依赖。逐条分类为“删除/迁移/保持”，且在 PR 说明保留的每个暴露 API 原因。
2. **编译屏障**：在实际支持的构建配置中跑完整 Clean Build；工程里若有自动代码生成/Shader 编译，必须执行生成后的构建。不允许只验证增量编译。
3. **场景矩阵**：至少验证主 Deferred、PathTracing 开关、正交/透视、Wireframe、透明/不透明、Shadow、双 Camera、Scene Preview、LayerMask、不同 View Size/Viewport、TAA/Exposure/Bloom、SSAO/Fog、DDGI/Surfel（按已有可运行功能范围）。
4. **Probe/离屏矩阵**：普通 RenderTexture、Cubemap 六面、ReflectionProbe、StaticDiffuseProbe 多遍/中断、ImageCapture、WindowCapture、Offscreen；核对失效/重新创建后的 GPU/CPU 资源引用。
5. **Editor/Automation**：动态 Feature Attach/Detach、Pick、Gizmo、TexturePreview 实时/冻结、RenderGraph Debug Snapshot、Game UI/Player 输出与窗口多 BackBuffer 行为；测试自动化接口的前后响应语义。
6. **Graph/RHI**：使用现有导出的 DOT/Graph Debug、PIX/RenderDoc 或项目可用工具，检查至少一次完整帧的 Pass DAG、资源版本、跨 Graph 后台命令、状态转换、Fence 和显存分配/释放。
7. **性能与内存**：对比 Baseline 的 CPU PrepareScene / Cull / GraphCompile / Execute / Present、GPU FrameTime、Pass Count、资源个数、Resize 后缓存大小。报告条件变化（分辨率、VSync、冷启动、Shader Cache）。先修明显退化，不新增无数据支持的优化任务。
8. **最后的硬切**：删除所有为了 M2/M3 迁移保留的临时字段/支路与无意义包装；改进头文件依赖，生成一张简洁的正式调用链示意（纯文本），完成代码审查。
9. **记录结论**：将最终 API 列表、构建/运行证据、已知限制及后续需求写回 `progress.md` 和 `README.md` 的 Outcomes / Known Follow-ups。

### 推荐回归矩阵

| 维度 | Case | 必要观察 |
|---|---|---|
| Single Camera | 默认 Deferred + HDR Postprocess | 颜色、深度、MotionVector、Shadow、Graph |
| Two Cameras | 不同 Layer / Size / Exposure，交替顺序 | 无交叉状态与 History 污染 |
| View Purpose | SceneView + Preview + Probe | Feature 支持条件与 ViewId 不冲突 |
| Path | Deferred ↔ PathTracing | 基础 Pass 选择正确，状态重建正确 |
| Feature | TAA / SSAO / Fog / DDGI / Surfel on/off | UI/调度/Graph 一致，没有隐藏副作用 |
| Capture | Cubemap 六面 / SH / Readback | 资源依赖顺序、结果稳定、取消有效 |
| Output | Editor GameView / Player / HUD / Window / Offscreen | Linear/sRGB 正确，图像没有重复清屏 |
| Tool | Pick / Gizmo / Graph Snapshot / Texture Preview | 显示与数据可定位到准确 View |
| Lifetime | Scene switch / Camera Destroy / Resize / Bake Cancel | 不悬挂、不跨帧持有 RGHandle、不无限缓存 |
| GPU | 状态验证 / DOT / PIX | DAG 合法，No use-after-free，资源状态正确 |

## Current Milestone

**USER_RELEASED，2026-11-25 已归档。** 用户按 D022 放行 M5。构建与验收证据位于 `F:/AiluEngine/TestArtifacts/RenderArchitecture_M5_20261125`。

## Progress

- 已审计 Engine/Editor/Player/Test 的旧入口并移除空的 `CommonRenderPipeline` 子类、未调用的 `BeforeReslove` 和 Pipeline 生命周期旧入口。EditorLayer 的 PickFeature 仍由 EditorLayer 注册和注销。
- DX12 worker 经 `Application::CleanupSubmittedRenderFrame` 进入现有 Pipeline 回收，立即录制经 `Application::WaitForPendingRenderFrame` 进入原有同步点。DX12 头文件不再引入 Pipeline 与 Renderer。
- `cmake --build --preset build-debug --clean-first` PASS，含 AiluHeadTool、反射生成、Engine、Editor 和默认 Smoke targets。Player 为 EXCLUDE_FROM_ALL，使用同一 preset 的显式 targets 构建并核对产物。
- Sprite 首次可见和实例容量增长使用既有的 `GPUBuffer::CreateSync` 完成 allocation-only readiness，实例数据继续通过现有 `SetData` 版本上传。生产 Sprite、Picking 和资源预览使用同一 Batcher。

- [x] 仓库 Debug preset 干净构建，含显式 Player target、代码生成与验收目标
- [ ] 正式/离屏/Probe/Editor/Automation 验证矩阵通过
- [x] Graph 资源与版本、GPU 状态和独立读回检查
- [ ] 内存/帧时间可比较且退化有结论
- [x] 已审计的旧渲染入口清零，架构说明已同步
- [x] `progress.md` 记录 USER_RELEASED 与最终 Outcomes

## Decision Log

- 当前仅用仓库允许的 Debug preset 验证构建。独立的优化性能采样不能由 Debug 结果替代。
- M5 复用 M1/M3 用户放行语义。保留各自的验收缺口。

- “可维护性变好”不能代替 GPU 正确性和画面一致性测试。
- 允许合理行为改正带来截图差异，但必须能指向 Layer、Request 或资源生命周期修复；无法解释的画质变化不得默认接受。
- 未经可重复测量不以性能主张推动大规模旁支改造。

## Surprises & Discoveries

- 当前机器可访问 M1–M3 证据目录。M4 历史证据目录没有出现在本机 F 盘，历史验收以已有记录为准，当前重跑用例提供 M5 的独立证据。
- `HEAD` 为 `8cc61d39`，源码仍含重构前的多 Renderer 入口。M1 前有未提交改动，不能直接把该提交视为经过确认的逐项性能基线。
- 首轮 Probe Bake 被 M4 日期写死的路径校验拦截。已把校验改为隔离工程与输出位于同一个 F 盘任务目录，仍使用 canonical 路径判断。
- 初次 Capture Jobs GBV 在 GTX 1050 发生 DEVICE_HUNG。DRED 报告 `EnvmapGen`，随后资源分配异常，完整 GBV 报告未写出。测试房间只依赖自发光，复验显式使用 fallback 环境以隔离默认程序天空烘焙，实际 Cube Filter、SH 和 VolumePreview 用例留在矩阵。
- 与 RHI 运行重叠的首轮测试夹具重编触发 Engine post-build DLL 文件占用。复建在首轮矩阵退出后串行运行。
- RHI benchmark 的复制夹具缺少 `ShaderFeatureInterop.h`，原 Native 用例 exit 0 但 benchmark 汇总按 DXC 错误判 INVALID。已同步复制两份共享头，从同一 Debug preset 重建并复验。
- Windows `Application::GetWorkingPath()` 取可执行文件目录。原计划放到进程工作目录的 Editor 配置没有覆盖启动配置。Picking 复验不能归因于关闭 PSO prewarm，首次 DXGI 比对也因此早退。
- 透明用例在默认和同步 PSO 两轮都只缺 Sprite 首次可见帧的 reactive coverage（样本 128）。实例缓冲首次异步创建时无法在本帧 draw snapshot 中通过 readiness。改为同步分配后，普通配置和原验收阈值通过。

- RenderGraph 因 RecordPass 顺序变化可能改变无依赖 Pass 的执行顺序；新增 validator 应把业务依赖显性化，而不是靠固定拓扑排序偶然保持旧顺序。
- Frame Capture、GPU Readback、Editor 纹理指针和 Resource Cache 的真正销毁时机可能受到 GPU Fence 限制；不允许只用 C++ 引用计数判定资源立刻可回收。

## Validation

| 检查 | 结果 |
|---|---|
| 旧 symbol 审计 | 无活跃 RenderObject、FramePacket、传统 Pass Execute、Graph 开关或静态 TaskPass。保留 ECS ComponentManager::ViewEntity、承载新上下文的 RenderingData.h 和现行单实例 GetRenderer |
| RHI public header 静态检查 | 16 roots、18 headers、26 native seams、0 errors |
| 依赖审计 | 保留 DX12 的 RDG frame-debugger metadata 解码及命令绑定桥。RenderPipeline 的直接依赖已移除 |
| 默认 Debug 干净构建 | PASS，退出 0。见 `build-debug-clean.log`、`build-debug-clean.exit.txt` |
| 显式 Debug targets | PASS，退出 0。Player、CameraTemporalHistorySmoke、PlayerBootstrapSmoke、TaaGpuAcceptance、MotionVectorGpuAcceptance、RhiValidation、GameUIM4AcceptanceSmoke、PngCaptureEncoderSmoke。见 `build-debug-targets.log`、`build-debug-targets.exit.txt` |
| CPU 与 Player | RenderPath / Camera history / PlayerBootstrap 退出 0。GameUI cooked HUD、Focus、stress、resize 非图像测试退出 0，使用 `--no-image-capture`。见 `matrix-results.jsonl`、`game-ui-player/m4_trace.log` |
| Scene / View | Feature Policy、LayerMask、Resolution State、Motion Vector `rg_first` 退出 0。TAA RG 原数值分析器退出 0，85 pairs、64 jitters、静态连续性及 resize/cut controls 通过。见 `taa-rg/analysis.json` |
| RHI + GBV | RG-CONTRACT、SKY-CUBEMAP、RESIZE-CHURN、FRAME-POOL、DEVICE-INTEGRATION 全部 PASS / errors=0。RG-CONTRACT 为 29 checks、12 GPU 子资源，覆盖即时命令交错。见 `rhi-*/result.json` |
| Editor Offscreen | 35 frames、34 GPU frames，window_bound=false、swapchain/present=0，进程 exit 0。目视确认 1600×900 FinalBlit 的红地、墙面与天空。见 `editor-offscreen/report.json` 及 `graph_capture/session_1` |
| Picking | 首轮 50 frames 到达用例时限，exit 1。复验 67 frames 自然 exit 0，生产 RenderThread 路径覆盖 source hit、切场景前 pending、拒绝旧回读、destination hit 和主线程 callback。两轮使用同一二进制目录配置，首轮超时原因未证实。见 `editor-picking*/report.json` |
| Probe Bake | 8 captures，双遍、重启、切 Scene、跨 Scene 资产隔离及保存失败的事务语义均通过。D3D12 errors=0。见 `taa-static-probe-bake-retry/stdout.log` 和 CSV |
| Capture Jobs / VolumePreview | 隔离默认天空后 GBV PASS，36 帧、0 errors、217 warnings。两个 Capture Job 的六面、Filter/SH、13 个 Graph snapshots 及 Preview color/depth 各 25/64 样本通过。移除输出 Pass 后 callback 停止且弱引用可释放。见 `taa-capture-jobs-isolated-gbv` |
| Wireframe Preview / PNG | Editor Offscreen Wireframe Preview 18 frames 自然 exit 0。PngCaptureEncoderSmoke 40 checks、0 failures。见 `editor-wireframe-preview/report.json`、`png-transfer/run.log` |
| Editor 图像 / Graph | 02_RedFloor_WhiteWall 的五组 RenderGraph 抓帧各 3 张，832×448。MainWindowUI 的 Graph 面板另 1 张，1491×902。总计 16 张，组内 engine frame 连续。Deferred Lighting 与正交 FinalBlit 的相邻帧像素相同，Deferred FinalBlit RMS 0.064–0.066，关闭积累的 Compute PathTracing RMS 14.740–14.762（8-bit 单位）。目视复核几何、网格、Gizmo 及可读取的资源、版本、pass 表。场景 edit revision=9，相机和路径设置已恢复。Editor 收到关闭请求后 exit 0。见 `runtime/editor-capture/image-analysis.json` 和各 session |
| Offscreen resize | Editor 13 frames / 12 GPU frames，0 swapchain、0 present，自然 exit 0。见 `editor-offscreen-resize/report.json` |
| 透明材质数值 | 修复后以初始配置重跑，784 样本、3136 captures、D3D12 errors=0、分析器 exit 0，所有原判据通过。Sprite 最小 reactive coverage 1659 pixels。保留首轮和同步 PSO 对照的失败。见 `taa-transparent-first-use-final/analysis.json` |
| Debug CPU 与进程内存 | 同场景归档 M3 与当前 M5，各 120 帧。帧中位数 35.43→35.20 ms，P95 38.84→41.03 ms。Scene 准备入口 4→5 次/帧，实际 BuildPrimitives 持续 1 次/帧。采样的进程私有内存峰值 1952.3→2212.1 MiB，working set 1264.9→1515.8 MiB。两组实际加载默认 Editor 配置。这是单次 Debug 诊断，当前差值尚未归因。见 `profile-comparison.json` |
| 串行 Debug DXGI 复验 | 同场景、同序列化配置，M3/M5 各 60 样本，原生验证 errors=0。逐帧中位数：private commit 1540.52→1804.09 MiB，working set 831.58→1077.31 MiB，DXGI local usage 579.42→579.34 MiB，queue 状态项 184→178。Draw/dispatch/list 均为 293/8/46。CPU validation interval 49.53→49.35 ms，DIRECT queue timestamp interval 50.60→49.68 ms。进程私有内存差值复现，无对应的显存增长。采样窗口内范围平稳，分配来源尚未定位。见 `profile-dxgi-comparison.json` 和 `profile-dxgi-*-retry` |
| RHI Benchmark 复验 | 修正复制夹具后 Compute65 三次独立运行全 PASS，均预热及采样 120 帧，输出 golden 相同。CPU probe 中位数 33.36–33.75 ms，DIRECT queue interval 中位数 33.58–33.98 ms，后者包含 idle gaps。见 `benchmark-compute65-retry`。重建后的 RG-CONTRACT / SKY-CUBEMAP GBV 也 PASS / errors=0 |
| 最后 Debug 构建 | Sprite 修复后默认 build-debug 和 Player、TaaGpuAcceptance 显式目标均 exit 0。最终 `git diff --check` 与 RHI public header 检查通过 |
| 2026-11-25 私有内存归因复验 | M3/M5 的 Editor 与 Engine DLL 均匹配历史 SHA-256。同一场景每组采样 60 帧。复用本地缓存、空本地缓存、重放原启动顺序、统一布局与 EngineConfig 四组的 M5−M3 private commit 中位数分别为 −0.13、−6.00、−5.00、−4.16 MiB。原启动顺序的默认配置私有内存采样峰值为 M3 1955.15、M5 1950.43 MiB。同期 `VirtualQueryEx` 暖缓存 MEM_PRIVATE 提交中位数为 M3 1507.76、M5 1507.58 MiB，未重现 +263.57 MiB。见 `memory-attribution-20261125/memory-replay-summary.json` 和各组的 `maps.jsonl` |

最终验收门槛：

- [ ] M1–M4 验收记录、各 Milestone 对应 commit 完整可追溯。
- [ ] Engine + Editor + 实际支持的 Player/Offscreen 全配置至少成功 Clean Build，自动生成文件/Shader 按项目要求更新。
- [ ] 回归矩阵每一项有 Pass/Fail + 证据路径；失败项有明确修复或**经用户明确接受**的已知限制，不得假定通过。
- [ ] Runtime 没有新 D3D12 validation error、资源泄漏、严重闪烁或 Capture 顺序错误。
- [ ] 内存/性能回归有对比数据；若退化，给出函数/资源定位与接受理由。
- [ ] 无旧渲染路径、无兼容 Adapter，所有新结构/接口拥有者明确；正式架构说明与源码一致。

## Known Follow-ups

Forward+（独立项目）、Vulkan/Metal、ViewFamily 资源共享、Graph 并行录制、Async Compute、GPU Driven 可基于本次干净边界另开 ExecPlan；不隐性追加到 M5。

- 找到可核对的重构前构建与同项目性能基线。现有两组对照从归档 M3 开始，可作为量化诊断。
- 原始 +263.57 MiB 保留为历史观测。原始 CSV 只有进程总量与 GPU 计数，缺少内存地址和分配调用栈。四组复验均未重现差值，因此尚无具体分配来源。待有带差值的运行时再抓取分配栈。当前 Windows 会话查询 ETW 状态得到 `0x80070514`，本次复验通过进程计数和只读内存映射完成。两份归档 Engine DLL 与现有候选 PDB 的 `symchk` 均未匹配。
- 完整的原生 Frame Debugger 与纹理冻结交互尚未验收。M3 的用户放行和既有静态 Type allocator 警告保持原记录。

## Outcomes

硬切、Debug 构建、主要 GPU/Editor/Player 回归及当前 Debug 性能工件已落地。M5 经用户放行归档。历史进程内存差值尚未归因，四组复验均未重现。完整重构前性能基线、原生 Frame Debugger 和纹理冻结交互仍缺验收证据。

## Resume Protocol

后续处理遗留项时，先核对 `progress.md` 中的 D022、对应测试工件和当前源码。空白验收项保留其原有状态。
