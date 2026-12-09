# M5 — Composite Effects / Gameplay / Agent Acceptance


## Final user release — 2026-12-09

**USER_RELEASED_FUNCTIONAL_PERFORMANCE_SKIPPED.** The user explicitly said “性能检测可以跳过”.
M1–M4 and M5 B1–B5 retain their recorded functional acceptance; the remaining optimized performance check is **USER_SKIPPED_NOT_VALIDATED**, not PASS.
No Release configure/build, new performance native run, GPU simulation or new milestone was started. The actual local CMakePresets.json is unchanged.
This final decision supersedes older NOT_ACCEPTED / PERFORMANCE_GATE_PENDING, NOT_STARTED and active-coordination wording retained below as history.
Original thresholds, failed attempts and experiment/physical-input/art/platform/allocator limitations remain in the existing evidence.
See [final outcome](m5-outcome.md) and [user-release receipt](F:/AiluEngine/TestArtifacts/VFX/M5-20261209-performance-prepare-01/user-release-decision.json). The plan is archived under `Doc/exec-plans/completed/AiluEngine_VFX_ExecPlan`.
Do not automatically resume skipped tests or infer authorization for optimized builds. No commit/push/merge.

## Purpose / Scope

从基础粒子拓展到实用的复合游戏特效，向 Agent 暴露组合、材质、动态参数与 gameplay 播放能力，并通过真实创作任务衡量能力缺口。保持 CPU 模拟，复用现有模型/材质/动画/光源/场景设施；不为 VFX 重写通用系统。

## Baseline / Relevant Files

M1～M4 已验收的资产、Authoring、Simulator、Scene、RenderFeature、Preview、GUI；现有 Mesh/Material/Shader/AssetRef、Prefab、Lua 脚本绑定（`Engine/Inc/Framework/Script/ScriptSpriteRenderer.h`、`ScriptScene.cpp` 等实际导出设施）、AutomationGameplayService、E2EGameAcceptance/AutomationBatchRunner。若最新 checkout 已有 Trail/程序化建模/材质参数设施，优先复用，避免重复。

## 1. Output Extensions

### 1.1 Mesh Renderer

同一 emitter 可有多个 outputs，读取同一粒子模拟结果。Mesh output 指定 mesh/material GUID、scale/rotation/alignment、submesh 或明确默认规则。优先复用现有 Mesh + instanced draw/Material；不可逐粒子创建 Entity/Mesh/Material 或发起独立 draw。先支持 unlit/透明输出，opaque/lit 若现有路径自然支持再接入，不承诺阴影/GBuffer/RT acceleration structure。明确 Billboard 的 2D size 到 Mesh scale 的映射；自定义材质使用既有 Shader 机制。测试相同 emitter 同时绘制 billboard 与 mesh 时不会额外 simulation。

### 1.2 Trail / Ribbon（有限范围）

先实现 per-particle trail 或 emitter trajectory trail 的一个明确模式（建议 emitter trajectory trail 优先覆盖剑气/飞行拖尾，再按实际任务补 per-particle trail；二者均不要求 GPU）。数据拥有者为对应 runtime instance，采样按 simulation time/移动距离，而不是 render frame；固定容量 ring buffer 或现有 trail 设施，无逐点分配。参数：point lifetime、min_distance/sample_interval、max_points、width curve、color gradient、UV mode、space、material。粒子死亡后 trail 按明确规则 drain；StopClear 清除，Pause 冻结；Teleport 超过阈值断开，防止巨型三角形。

- CPU 构建中心线，使用 camera-facing side = normalize(cross(view_dir,tangent))；退化 tangent/平行 view 时使用稳定备用方向，宽度 curve 沿归一化长度/age（明确区分）。每个点两顶点，相邻点连接成 quad；避免重复点、NaN、错误 winding、UV 随点数抖动。初期 UV 按累计距离或归一化长度，标明单位；支持固定材质与 alpha/additive。
- CPU vertex/index 生成使用帧 allocator/既有动态几何提交路径；限制 points × active trails，总容量纳入预算/统计；按 View 生成 facing 数据但不改变采样。多 View 和 preview motion path 验收。
- 不新建通用 spline/mesh editor；已有程序化 primitive/Blender Link/mesh asset 可以由 Agent 检索并引用，缺少通用造型能力时记录 follow-up。不得在 VFX 内另造建模器。

### 1.3 Material / Motion Modules

新增低成本模块时优先真实任务：简单 noise/风场、size/rotation/speed over life（如前期未实现）、renderer UV scroll、明确的 shader custom parameters。Noise 采用可复现的连续空间/时间函数，不能每帧随机抖动方向；CPU 更新中的单位、force/velocity 语义和 seed 固定，验证无 NaN。材质参数在 runtime/每 draw override，不写共享 Material asset。支持合法已有 shader/material 资产作为 output；若无满足 distortion 的现有材质/颜色拷贝时序，则标 unsupported，另建独立任务，不在本计划重构透明/refraction pipeline。自定义 HLSL 模拟仍延期；材质 Shader 可编程着色不属于 GPU simulation。

## 2. Composition / Events / Public Parameters

### 2.1 Effect Composition

以多 emitter 的 start delay、duration、loop、Burst 和 renderer 为主体。对于 Shockwave/Magic Circle，可用 1 个粒子 + Mesh renderer + size/rotation/color curve 实现；灯光、场景 mesh、声音等可通过现有 Prefab、Animation、Lua 与特效实例一起组合，不为每种对象增加 VfxNode 类。

提供最小的事件/子特效能力：
- effect/emitter completion、particle birth/death（按需启用）、显式 gameplay trigger；本期不做 physics collision 事件。事件带 source emitter id、position、seed/serial、event time，可关联 child VfxAsset 或同一 effect 的目标 emitter。优先选择一种简单实现（推荐 child asset + emitter trigger 配置，实际需要决定是否两者都实现），不新建事件图语言。
- 按 step 收集、稳定顺序处理；子特效在下一明确 step 产生，禁止在当前粒子循环中递归更新；需要 world position 时进行一次明确变换。事件列表有上限、child depth/instance cap（如 depth≤4），校验 asset 引用图中的环/自引用，动态失败时记录 dropped_event/why。默认不为所有粒子生成无消费者事件。
- 事件 spawned child 生命周期归属明确：父 stop_emitting 后不再产生 child，现有 child 正常 drain；StopClear/场景销毁清理所有拥有的 child；避免 raw pointer 与跨 scene 实例。独立保存/加载资产依赖。
- 公开参数用 typed `VfxParameterDesc`（稳定 ID、name、type、default、range/unit，可选 tooltip），实例 override 存储在实例或持久化组件配置（明确区别）。支持 float/vector/color/bool，先提供少量明确可绑定目标：emission rate multiplier、size/color multiplier、velocity/force、material exposed value。资产定义绑定关系，运行时以 resolved slot/index 访问，不逐粒子按字符串查询。不能允许任意反射路径写 runtime memory。
- 参数在模拟 step 边界生效，不直接修改 asset。明确 birth-only（只影响后续出生）与 update/output（影响所有存活粒子）语义。实例覆盖独立，同 asset 两个角色不同颜色/强度可共存。

### 2.2 Lua / Agent Gameplay

复用当前脚本导出、Entity 绑定和反射生成路径；新增轻量 `Play/Pause/Resume/Stop/Restart/SetFloat/SetVector/SetColor/SetBool/GetState`（按实际脚本命名约定）和 one-shot spawn helper（使用现有 scene entity/Prefab 创建能力，不另造对象系统）。脚本 target 失效时安全返回错误；禁止跨 scene 或在 render thread 直接修改状态。Lua 测试：按键/技能 trigger 播放、重复播放、参数动态修改、完成后 auto_destroy；不允许绑定逐粒子数据容器作为生产 API。

Agent 端扩展 `vfx.control` action=set_parameter 等，schema 包含类型、默认、范围、instance vs asset distinction；`vfx.patch` 支持 public parameter/renderer/trail/event/child asset 的增删改；`vfx.describe` 报告支持能力和模块组合限制。Agent 可通过 `asset.query/inspect` 找到可用素材、创建特效资产，通过已有 scene/prefab/脚本接口放置/触发；不新增每个属性一个 MCP 方法。M3 Preview 可预览子特效、公开参数 override 和受控 emitter motion；M4 GUI 同步支持相关创作字段。

## 3. AI Native End-to-End Acceptance

### 3.1 Test assets and tasks

在独立测试工程/目录建立小型 VFX benchmark，提供可自由使用的基础 white/soft sprite、可选火焰/烟雾 texture、合法 simple mesh（已有素材优先；不得要求网络下载）。记录可用素材与版本，让 Agent 自己查询。每个任务提供文字目标和可选参考图，不提供答案资产、参数或实现代码；任务在实际 Editor Automation/MCP 接口执行，不能直接编辑引擎或绕过 authoring。测试 Agent 可以使用现有合法 asset/material/scene/script tools。

| Task | 目标 | 能力检查 |
|---|---|---|
| T1 喷泉 | 连续上喷、重力回落、粒子大小/淡出自然 | shape/rate/lifetime/gravity/curves |
| T2 篝火 | 火焰、火星、缓慢升起的烟，多层不互相覆盖 | 多 emitter、HDR、alpha、flipbook、时间组合 |
| T3 雨/雪 | 盒状覆盖区域、速度方向拉伸或飘动，预算稳定 | 大量 CPU 粒子、bounds、budget、cull |
| T4 爆炸 | 瞬时闪光、扩张、火星、烟雾延迟消失 | Burst、delay、drain、mesh/素材 |
| T5 剑气/魔法 | 移动轨迹/Trail + Mesh/粒子 + 可改颜色/强度 | trail、motion preview、组合、公开参数 |
| T6 Gameplay | 技能触发复合特效，播放完释放；可反复触发 | Lua、生命周期、子特效、参数、销毁 |
| T7 诊断修复 | 提供已知错误资产（透明/容量/资源/时间），不直接告知原因 | discover/inspect/capture/sample/patch/对比 |

T1～T4、T7 至少使用一次时间序列 capture（如 0.05、0.2、0.5、1.0、2.0 秒，按效果调整）；T5/T6 使用多时刻或实际 scene capture。所有任务输出可保存、可重新打开、可通过 GUI 编辑的资产与结果证据。

### 3.2 Controlled experiment（区分引擎缺口与模型能力）

至少选 T2、T4、T5 进行 A/B；同一模型版本、提示词、素材、起始工程、seed/camera/time、可用迭代预算（建议最多 3 次 revision 或约定 tool budget），独立会话，不让 A 的答案泄漏给 B。

- A: 同样的 create/patch/describe/inspect 能力，但不提供 preview/capture/runtime diagnostic，只能按经验一次或多次编辑。
- B: 完整工具集，允许独立预览、视觉和数值反馈，再修正。
- Human/reference: 人类使用同一套公开模块或手写结构化合法 asset，作为 capability ceiling；不允许为 reference 临时添加引擎代码。若素材或审美目标无法完全量化，记录主观评分依据，不伪造客观分数。

建议评价：visual quality（形状/层次/颜色/动态/连续性，0–5 分每项）、task constraints（时长/预算/生命周期）、API call 数、失败/重试数、迭代次数、实际用时、asset 存储与运行是否成功、CPU simulation/render stats。保留初稿和最终截图、tool trace、schema snapshot、错误日志，便于复盘。性能成本与视觉评分分开。

失败归因规则：
1. Capability gap：人类/手写合法资产也做不到目标，或工具 schema/执行明确缺失/不支持，记录最小缺失功能；不要归咎模型。
2. Exposure gap：GUI 可以做到，Agent 不能通过合法接口完成同一操作；视为本期缺陷，补齐并回归。
3. Observation gap：无法获得真实画面/时间/诊断，或结果过时导致误判；先修复反馈，再重复任务。
4. Model/design gap：同一工具和素材的人类/参考可以完成，模型多次正确调用但参数设计/视觉审美较差；记录模型局限、提示或模板改进，不能因此盲目新增通用抽象。
5. Engine bug/performance gap：数值、资源、渲染、生命周期错误或预算不符合；先复现最小场景、修复实际问题。

若条件不足（没有可运行 Agent、模型不支持实际图像读取等），如实标 blocked，并给出可复跑任务包与日志；不能声称 AI 创作验收通过。

## 4. Performance and Regression

在实际 Windows/DX12 工程内记录 Release/Development（固定分辨率、相机、场景、TAA/Bloom 设置、GPU/CPU 配置）与必要 Debug validation。

- 对照场景：空 scene；1 emitter 1k/10k/50k particles（capacity 合法），多 emitter 同总粒子数；alpha vs additive；两个 View；Trail 场景。逐步扩展至实际预算，不强求 CPU 达到 GPU 粒子规模。记录 p50/p95 CPU sim/sort/extract/submit、GPU draw time（如已有可靠 timestamp）、draw calls、particle payload/allocated capacity、upload bytes、dropped counts；标明测量单位和采样区间。无历史数据不设虚假固定 FPS 门槛。
- 复用现有 profiler/MemoryTag/Payload 面板，长时间循环、反复 create/destroy/scene reload、多个 preview 打开关闭、hot reload、脚本重复触发；观察 allocation 是否稳定、有无 GPU validation 错误和帧间引用悬挂。不能把 allocator 合理保留页误判泄漏。
- 只优化经 Profile 确认的瓶颈（必要时 reserve、缓存 lookup、减少 upload、view sort scratch、分批提交）。禁止为“现代”默认重构 SoA/SIMD/JobSystem/多线程、池化、GPU allocator 或 Renderer。
- 构建 Player/打包或使用已有最小 game acceptance，确认 VfxAsset、texture/material/mesh、child asset 依赖齐全、Lua API 可用。Editor automation 不进入 runtime player 依赖。

## Validation / Acceptance Criteria

- [x] Mesh / Trail 输出可用，实际项目支持的模式有清晰 schema、GUI 和 Agent 等价入口；移动轨迹、零速度、Teleport、Stop/Drain、不同 View 正确。非本期能力不伪装可用。
- [ ] 多 emitter/child effect 组合与循环限制、事件预算/环检测/生命周期通过，公共参数每实例独立、类型/范围校验、birth/update 语义正确；Lua 游戏场景播放/停止/销毁成功。
- [ ] Agent 不依赖 GUI 或源码完成 T1～T7，提交实际 asset、图像、日志、统计；不存在缺失的关键创作能力、观察或保存通道。主观效果分数可有差异，必须如实记录，不以 Agent 首稿不够漂亮直接认定引擎 bug。
- [ ] A/B 对比至少完成三组；对失败逐项归因，所有 exposure/observation/engine blocker 修复并复测；确需超出 scope 的 capability gap 写 Known Follow-ups，不隐瞒。
- [ ] CPU 压力、multi-view、反复创建/释放、Player build、debug layer 检查通过；保留可复跑命令与 artifacts。
- [ ] 最终检查 GPU extension contract：资产与创作不依赖 CPU 存储；scene tick 与 view draw 分离；render packet 独立；诊断允许异步/unknown；不存在假 GPU 后端、未使用的虚基类或不必要的接口。编写一页 future GPU integration note（如何新增 scene-level compute scheduling / buffer packet / GPU diagnostics），不实现。

## Known Follow-ups

GPU simulation（可先 slot pool，后续 alive/dead list、indirect draw/dispatch、GPU sort）、跨 graph persistent resource sync、GPU 异步诊断；自定义 GPU HLSL simulation、可编程 CPU 扩展、VFX Graph；通用 procedural mesh/texture authoring（与场景搭建/Blender Link 收敛）；Distortion/refraction、lit particles、collision、vector field、particle motion vectors/reactive mask、全局 transparent sorting、按 profile 的 SoA/JobSystem/LOD。均需独立评估后再启动，避免为了未来功能膨胀当前代码。

## Outcomes / Resume

更新 progress.md：所有阶段是否通过、源码/接口/资产、测试命令与路径、A/B 评分及归因、性能基线、GPU 接入说明、未完成/风险。交付简短使用说明与真实工具调用样例；停止于当前任务范围，不自行启动 GPU 实现或 VFX Graph。

B1/B2 的首项功能门槛证据见 [Mesh](m5-b1-mesh.md) / [有限 Trail](m5-b2-trail.md)。其余 M5 门槛保持未通过；首项通过不等于整个 M5 通过。
