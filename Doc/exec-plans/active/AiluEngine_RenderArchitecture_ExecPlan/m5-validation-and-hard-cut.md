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

M4 Accepted 后启动。首个动作是检查每个旧入口和阶段验收工件，不能直接删测试。

## Progress

- [ ] 所有配置 Clean Build
- [ ] 正式/离屏/Probe/Editor/Automation 验证矩阵通过
- [ ] Graph Debug 与 GPU 状态检查
- [ ] 内存/帧时间可比较且退化有结论
- [ ] 遗留 API 清零，架构和现状说明同步
- [ ] `progress.md` 更新 Accepted / 最终 Outcomes

## Decision Log

- “可维护性变好”不能代替 GPU 正确性和画面一致性测试。
- 允许合理行为改正带来截图差异，但必须能指向 Layer、Request 或资源生命周期修复；无法解释的画质变化不得默认接受。
- 未经可重复测量不以性能主张推动大规模旁支改造。

## Surprises & Discoveries

- RenderGraph 因 RecordPass 顺序变化可能改变无依赖 Pass 的执行顺序；新增 validator 应把业务依赖显性化，而不是靠固定拓扑排序偶然保持旧顺序。
- Frame Capture、GPU Readback、Editor 纹理指针和 Resource Cache 的真正销毁时机可能受到 GPU Fence 限制；不允许只用 C++ 引用计数判定资源立刻可回收。

## Validation

最终验收门槛：

- [ ] M1–M4 验收记录、各 Milestone 对应 commit 完整可追溯。
- [ ] Engine + Editor + 实际支持的 Player/Offscreen 全配置至少成功 Clean Build，自动生成文件/Shader 按项目要求更新。
- [ ] 回归矩阵每一项有 Pass/Fail + 证据路径；失败项有明确修复或**经用户明确接受**的已知限制，不得假定通过。
- [ ] Runtime 没有新 D3D12 validation error、资源泄漏、严重闪烁或 Capture 顺序错误。
- [ ] 内存/性能回归有对比数据；若退化，给出函数/资源定位与接受理由。
- [ ] 无旧渲染路径、无兼容 Adapter，所有新结构/接口拥有者明确；正式架构说明与源码一致。

## Known Follow-ups

Forward+（独立项目）、Vulkan/Metal、ViewFamily 资源共享、Graph 并行录制、Async Compute、GPU Driven 可基于本次干净边界另开 ExecPlan；不隐性追加到 M5。

## Outcomes

待执行。最终输出应包含：验收结果、基线性能对照、API/所有权约定、未解决问题、验证证据与最终 commit。计划本身不代表完成。

## Resume Protocol

先检查 `progress.md` 中 M1–M4 Accepted，才能执行 M5；否则退回未通过的阶段。完成后标记 `Current Milestone: Completed`，以实际证据记录结果。
