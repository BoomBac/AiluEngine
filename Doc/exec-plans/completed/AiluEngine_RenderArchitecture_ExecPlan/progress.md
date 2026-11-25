# Render Architecture ExecPlan — Progress

## Current Milestone

**已于 2026-11-25 归档。** M5 按 D022 标记为 USER_RELEASED，M1/M3 保持 USER_RELEASED，M2/M4 保持 Accepted。M3 剩余原生交互由用户自行验证。

## Progress

| Milestone | 状态 | 验收证据 | Commit |
|---|---|---|---|
| M1 清理旧路径与立即缺陷 | USER_RELEASED | Engine/Editor/Player 与 acceptance targets 编译通过；既有 TAA/Probe/Layer/Resize GPU 验收通过；Editor 帧图像检查确认天空、阴影和 ToneMapping；透明场景与 Debug Graph 面板图像未验收，ShadowCastPass 深度 PNG 抓帧失败。用户明确放行进入 M2，不将未验收项改记为 PASS | — |
| M2 RenderPath 与 Feature 合约 | Accepted | 2026-11-24 `build-debug` PASS；`RenderPathContractSmoke` 6 cases PASS；重建后 `TaaGpuAcceptance --feature-policy` PASS / D3D12 errors=0（`...\taa_feature_policy_recheck`）；RhiValidation RG-CONTRACT PASS（新增 M2 resource-order edge PASS）；后台 Editor Deferred/PathTracing final images captured | — |
| M3 Scene/View 数据与生命周期 | USER_RELEASED | 用户明确放行，剩余验证由用户自行完成；原有 GPU/数值记录及本机 Debug build、Picking 跨 Scene/主线程 GPU 回归和正常退出 PASS 不变；搜索/清除等未完成项仍未验收 | — |
| M4 Capture / 输出 / GPU 提交 | Accepted | 2026-11-24 最终默认 Debug / Player / PNG PASS；生产 Bake 8 captures；Capture GBV / Volume 数值；Picking 63 帧与 Offscreen 最终 73 帧自然退出；真实场景 HUD 5000 帧自然退出、PNG 40 checks 及同 PlayScene 色彩测量 | — |
| M5 回归与硬切收尾 | USER_RELEASED | 干净 Debug 构建、主要 GPU 回归、Player 非图像回归和后台 Editor 抓帧通过。剩余性能基线与原生工具验收见 M5 文件 | — |

M1 Release Note：

- 用户于 2026-11-24 明确授权越过 M1 未完成的 Editor 图像门并开始 M2。
- M1 代码/build/runtime 已有证据不变；透明材质场景、RenderGraph Debug 面板视觉验收、ShadowCastPass 深度 PNG 抓帧和改动前图像仍为未验收/缺失。
- 不采集 Player 图像基线或 Player 图像验收；不得将 USER_RELEASED 写成 M1 Accepted。

M3 Release Note（2026-11-24）：

- 用户明确要求“M3放行，之后我自行验证”，解除 M3 未完成原生验收对进入 M4 的门槛。
- Graph 搜索/清除、独立 View 来源切换和最终原生收尾仍未验收，交由用户后续自行验证；不自动恢复 Computer Use。
- M3 状态为 USER_RELEASED，不能将该授权写成新增测试 PASS 或完整 Accepted；该放行时点 M4 尚未开始实现（后续结果见 M4 Accepted 记录）。

M2 已完成 TODO（历史）：

- [x] 单点 RenderPath 解析：Deferred / PathTracing 按 Camera/Probe、用户请求和 `RayTraceGI::PrepareForView()` 结果决议；Forward 未实现时不被选择
- [x] `ResolvedRenderViewConfig` 固定单 View Path、Purpose、Projection、Shadow/Postprocess、Sky、Scene/Cubemap 与 Shading 状态
- [x] Renderer 基础 Pass 编排拆分为 Deferred、PathTracing、Probe、Overlay helpers
- [x] 全部内建、Editor 和 acceptance Feature 改为 `SupportsView` / 新 `AddRenderPasses(..., view_config)`；删除 `EFeatureViewPolicy`
- [x] requested/scheduled 分离；Editor checkbox 编辑 request，Editor 与 Automation 查询上报 last-view scheduling
- [x] `build-debug` 与 `TaaGpuAcceptance --feature-policy`、`RenderPathContractSmoke` 通过
- [x] `RhiValidation --case RG-CONTRACT` 新增并通过 producer/consumer resource dependency smoke；核心 pass 的 Fog version 由 TAA feature policy Graph 快照检查
- [x] 后台 Editor 完成 Deferred/PathTracing ToneMapping/FinalBlit 图像抓帧；不采集 Player 图像

## Decision Log

M3 implementation checkpoint (2026-11-24):

- 字段清单见 `m3-field-audit.md`；包含所有旧字段、写入者/消费者引用及 Graph/DDGI/history ownership 约束。
- `SceneRenderPreparation::Prepare/PrepareScene` 已移除 RenderRequest 参数；场景 IBL 开关折入场景固有强度，请求开关只读取现有 ViewCB `_RenderFeatureFlags`。移除 `g_EnvironmentEnabled`，保留等尺寸 padding，避免 CB layout 偏移。
- 阴影索引/矩阵改写到 FrameResource 持有的 per-scene/per-view CB；面光源 shadow patch 使用本地副本，保持 Scene base 不变。
- `IsPrepared` 检查 Scene identity 与 frame；重新准备 Scene 时清空旧 cull views，避免跨 Scene 复用。
- 第一批新增生产路径 CB 隔离断言到 `TaaGpuAcceptance --feature-policy`，已 PASS，D3D12 errors=0；证据 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M3_20261124\batch1_feature_policy\run.log`。首次使用错误 CLI 参数 `--engine-root` 退出 2，已改为实际参数 `--engine-res-root` 后通过；保留失败日志。
- 第二批类型拆解、Scene 快照缓存、Scene 材质缓冲、View 栈上下文、全部 Pass 签名迁移和 Pipeline 显式返回输出已应用（88 文件）。审查补丁和源文件审查树位于 `...\context_batch`；编译日志 `...\build-context-batch2.log`。历史适用性、缓存淘汰、完整运行/图像回归尚未完成。禁止进入 M4。
- 自动审批最初拒绝跨约 92 个源码文件的未验证正则迁移；被拒绝的迁移未执行。用户随后明确回复“授权分批迁移并验证”；完成本批常量隔离验证后，继续按字段清单分批迁移并编译验证。

| ID | 决策 | 原因 | 日期 |
|---|---|---|---|
| D001 | 不保留旧 Pipeline/FramePacket 兼容入口 | 旧路径已退出主流程，兼容只会增加复杂度 | 2026-11-20 |
| D002 | RenderGraph 是唯一常规 Scene 渲染路径 | 避免 RenderPass 双 API 与数据两套生命周期 | 2026-11-20 |
| D003 | 暂不合并全部 View 到单一 RenderGraph | 减少一次改造范围，同时能独立验收 View 作用域 | 2026-11-20 |
| D004 | 每一阶段强制编译和测试后才推进 | 破坏性改动可控且容易定位回归 | 2026-11-20 |
| D005 | Shadow View 使用加载的 `EngineConfig::ShadowCaster` mask；普通 View 使用 Camera mask | Tag layer 是单选 layer bit；`Application::NameToLayer` 返回未初始化的 `_object_layers` 槽（运行实测 `0xCCCCCCCC`），不能作为 ShadowCull mask 来源 | 2026-11-20 |
| D007 | 图像验收只使用后台启动的 Editor 与 render-frame-validation 抓帧流程；不采集 Player 图像基线或 Player 图像验收 | 按用户要求让图像证据来自同一 Editor RenderGraph/窗口捕获路径；Player 编译和非图像测试记录仍可作为独立证据 | 2026-11-24 |
| D008 | M1 未验收图像门经用户明确授权 USER_RELEASED 后进入 M2，不改记为 M1 PASS | 用户在 2026-11-24 明确放行；保留所有未验收项并继续新的独立里程碑 | 2026-11-24 |
| D009 | `IsFeatureRequested` 表示用户/Editor 请求；`IsFeatureScheduled` 依当前已解析 View 配置和 `SupportsView` | 避免 requested 被 Probe、PathTracing、Projection 等 View 条件混淆；Editor/Automation 显示两个状态 | 2026-11-24 |
| D010 | PathTracing 不可用或未请求时解析为 Deferred；Forward 仅保留枚举、不对外声称已实现 | 基于当前已支持路径显式 fallback；路径解析一次后供 BasePass 和 Feature 共用 | 2026-11-24 |
| D011 | M3 直接迁移全部调用方，不保留 RenderingData alias/overload | 字段审计后，用户明确授权分批迁移并验证；使用 Frame/Scene/View/Graph 组合上下文 | 2026-11-24 |
| D012 | draw/dispatch 快照同时验证 Shader 与资源 readiness；DDGI 更新在资源分配及就绪后开始 | GBV 发现 Primitive/TLAS 根参数未绑定；单个 Bind 静默跳过不能保证整次 GPU 工作安全 | 2026-11-24 |
| D013 | Picking readback 使用已渲染 Scene identity，回调时重新核对 active Scene | 不跨异步 readback 借用 Scene 指针，不将旧 Scene 的实体索引解释为新实体 | 2026-11-24 |
| D014 | Picking 只在 worker 复制 packed 回读值；Scene identity/alive entity 解析及 Selection 完成函数通过既有 dispatcher 在主线程执行 | 实际日志证实原完成函数在 JobWorker 调用 Selection；新增 GPU 回归在修复前以 main-thread 断言失败，修复后通过 | 2026-11-24 |
| D015 | Editor rendering owner 销毁前统一停止 render thread 并等待 GPU，不能以 EditorLayer 存在为条件 | hidden-compat batch 没有 EditorLayer，但 ImGui 仍持有在途 GPU buffer；隔离运行出现报告 PASS 后进程 0x87A 崩溃，提前统一 drain 后退出码为 0 | 2026-11-24 |
| D016 | M3 经用户明确授权 USER_RELEASED，剩余验收由用户自行完成，允许后续进入 M4 | 用户明确表示“M3放行，之后我自行验证”；保留未完成验证与历史失败，不将其改记为 PASS | 2026-11-24 |
| D017 | Capture 先收集值快照，再由 Pipeline 在本帧 Setup 后执行六面与尾 Graph；on_recorded 不等于 GPU 完成 | 避免 Scene RenderData 提前借用上一帧资源；SH Readback 依实际 fence 回调发布 | 2026-11-24 |
| D018 | Camera 快照持独立 Object identity 并保留 RuntimeId，Probe 逻辑源身份来自稳定 output identity | 避免隐式 Object copy 注销源对象、历史按地址每帧重置以及临时 Camera 造成缓存增长 | 2026-11-24 |
| D019 | 保留 Terrain/Voxel authoring 类型及属性，明确未实现的 Graph-only 路径 SupportsView=false | 不将删除传统 Pass API 扩成全新算法/indirect renderer 实现；记录 dormant 功能而不声称运行通过 | 2026-11-24 |
| D020 | M4 以 Native Debug/GBV、Graph snapshots 与独立数值/readback oracle 验收 Capture→Filter/SH→Readback 顺序，不要求本轮 PIX 交互会话；Cube/SH 与 VolumePreview 对应检查采用实际 GPU 数值证据 | 区分验收方法与图像层级，不声称存在 PIX 会话；D007 保持 Editor-only 图像、Player 仅构建和非图像 | 2026-11-24 |

| D021 | M5 启动沿用 M1/M3 的明确放行及 M2/M4 Accepted | D008/D016 已解除推进门槛，保留各自未验收项 | 2026-11-25 |
| D022 | 用户明确授权归档整个计划，M5 标记 USER_RELEASED | 重构前性能基线、历史内存差值归因、原生 Frame Debugger 和纹理冻结交互仍有证据缺口 | 2026-11-25 |

新增决策请追加 ID、原因和替代方案；不要直接改写旧决定而丢失历史。

## Surprises & Discoveries

- [M4 构建] MiscPasses.cpp 常量快照指针上传触发 C2665；仅 mutable 修复不足，后续同步去除本地 const。Editor PDB 写入触发 LNK1201，旧 PDB 保留于 pdb-before-relink；重新链接后还暴露 Camera::sSelected 的 DLL 定义/导出缺失并修复。原始失败日志均保留。
- [M4 构建] MotionVector 夹具残留传统 Execute override 导致 C3668；移除旧 body，并将 Camera 地址判断迁移为 RuntimeId。合批构建曾出现并发 DLL 拷贝失败，不能当作运行通过；后续已成功构建的目标记录与最新复建分开保存。
- [M4] 首轮 GPU 用例全部颜色/SH 为零且 D3D12 errors=0，不能计 PASS。GPU 夹具先初始化 multi-thread=true 后切 false 会使 worker Stop 丢掉 pending uploads，改为初始化前 false；原生 Editor 保持独立 multi-thread 配置。
- [M4] 即使修正夹具，首次 per-face area buffer 仍未 ready，Lighting 被跳过；FrameResource 首次同步分配及 allocation-only readiness 修复后真实六面/PBR emission/SH 通过，未放宽 readiness 或数值阈值。
- [M4] 单线程 after_render 尚未 Present/RunSync 提交；生产 bake 夹具改在下一帧等待实际 fence 和 worker 后控制 dispatcher，且晚切 Scene 后通过公开 SceneMgr::Tick 完成目标 Scene 更新。
- [M4] 新 Bake 文件若只用 entity handle，会在不同 Scene 的相同 handle 间覆盖；现按 persistent Probe GUID 命名，保留旧资产格式和旧文件。
- [M4] `production-bake-final-review` 首次 Clear 回归失败保留：LightingSystem 的 DECLARE_SYSTEM inline ID 在 Engine 与 Editor/Test DLL 边界分别分配，GetSystem 返回 null。仅将 LightingSystem::StaticSystemTypeId 导出并在 Engine 提供唯一实现后，8-capture 回归通过；未泛化重写全部 ECS System ID。
- [M4] 较早 Editor startup 使用 exit-after=6000 时 RPC 尚未就绪即超时；原 startup/timeout 产物保留且不计 PASS，图像比较来自后续有效 current/baseline-valid 会话。
- [M4] Picking 旧退出挂起定位到 Shader 实例集合并发修改；构造/析构/keyword 遍历统一加锁，并仅注销实际注册的实例。修复后默认/目标构建和 Picking 自然退出通过，旧 stack/整体 FAIL 不覆盖。
- [M4] Editor Play HUD 三轮失败并非字体 atlas：default_ui / _MainTex 绑定 handle 414/415 stale。SceneView Play 分支不更新旧图，presentation 闲置 120 帧淘汰而 Image/DrawNode 仅持裸指针；RenderView 持有 source Ref 修复已落地；后续原生尺寸 HUD 图像与 Play/Stop 路径通过，旧失败保留。

- [静态分析] `Scene.cpp` 持续注册旧 `OnAddRenderObject`，旧队列的消费已被注释。
- [静态分析] `Renderer::Cull` 当前忽略 `_layer_mask`；`ScenePrimitive` 没有 LayerMask 字段。
- [静态分析] `RenderingData::_pre_width/_pre_height` 没有默认初始化。
- [静态分析] Scene CB 的环境光启用状态依赖第一份 RenderRequest。
- [静态分析] Probe GPU 产物与 Readback 存在执行顺序要求。
- [实际实现核对] Tag 编辑器将 `_layer_mask` 保存为单个 layer bit；ShadowSystem 的 `Application::NameToLayer` layer table 未初始化，M1 改用已加载的 `EngineConfig::ShadowCaster`。
- [环境] checkout 没有用户实际 Editor 项目/场景；基于工程空模板建立了 F 盘隔离测试项目，完成合成场景 GPU 运行验收。改动前无法使用该 fixture 采集视觉基线。
- [Editor 图像验收，2026-11-24] 后台启动 `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`，加载 `F:\AiluEngine\AiluTestProj\rg_acceptance.ailuproject`。`02_RedFloor_WhiteWall` 的 FinalBlit 4 帧（engine frame 830–833）、DeferredLightingPass 3 帧（2394–2396）、ToneMapping 3 帧（3453–3455）和 1 帧 MainWindowUI 均完成；`03_Shadow_Blocker` 的 FinalBlit 3 帧（1175–1177）和主窗口图像完成。图像可见天空与 ShadowBlocker 落影；Postprocess ToneMapping 资源存在且可捕获。输出尺寸均为 832x448，窗口图像为 1396x856。
- [限制] 所选场景无透明对象，`TransparentPass` 300 帧内未出现；`ShadowCastPass` 深度输出因 `GetCopyableFootprints failed` 无法转 PNG，但最终颜色图中可见阴影。窗口截图没有打开 RenderGraph Debug 面板。该项目是既有 GPU fixture，不是用户实际工程；没有 Player 基线或图像验收，也没有改动前运行图像。

## Validation

### M4 构建与证据范围（2026-11-24）

提交点与 ownership 审计见 `m4-submit-audit.md`。以下路径均相对证据根
`F:/AiluEngine/TestArtifacts/RenderArchitecture_M4_20261124`，失败、中断及旧版本产物均保留，不用新 PASS 覆盖。

`build-debug-final.log` 是最新修复前的默认 Debug PASS，review-fixes/review-fixtures 等中间记录继续保留。
最新 `build-m4-exported-system.log` 的默认 `cmake --build --preset build-debug` PASS；
`build-m4-final-acceptance-targets.log` 的 TaaGpuAcceptance、MotionVectorGpuAcceptance、RhiValidation、GameUIM4AcceptanceSmoke 与 Player 目标 PASS。
Shader 生命周期修复后的默认构建 `build-m4-shader-lifetime.log` 与目标构建 `build-m4-shader-lifetime-targets.log` 均 PASS；
显示纹理所有权修复记录保留于 `build-m4-view-output-owner.log`。最终 `build-m4-final-clean.log` 默认 Debug 与
`build-m4-final-player-png.log` 的 Player/PNG 目标 PASS；随后 Editor ViewCapture 显示色彩修复的
`build-m4-display-capture-final.log` 默认 Debug PASS。原 `png-transfer.log` 与最终 `png-transfer-final.log` 均为 40 checks / 0 failures。

### M4 GPU、数值与非图像回归

| 检查 | 已观察结果 | 证据 |
|---|---|---|
| Camera / RenderPath CPU smoke | PASS；RenderPath 6 cases，含 Camera 快照/Object 注册与规范 Cubemap 投影断言 | `cpu-smoke/camera.log`、`cpu-smoke/render-path.log` |
| Feature / Scene / View | 160 帧 PASS；D3D12 errors=0，双 View、顺序/尺寸/Scene/Feature flags/历史隔离 | `feature-policy/run.log`、`feature-policy/exit-code.txt` |
| Layer / Shadow / CustomVP | 10 个实际用例 PASS，D3D12 errors=0 | `layer-mask/run.log`、`layer-mask/exit-code.txt` |
| Resolution state | 6 个交替 Camera/尺寸用例 PASS，D3D12 errors=0 | `resolution-state/run.log`、`resolution-state/exit-code.txt` |
| Motion Vector | `rg_first` 生产 Graph 捕获完成，D3D12 errors=0；不外推全 Motion 阶段或 Editor 视觉验收 | `motion-vector/run.log`、`motion-vector/exit-code.txt` |
| TAA RG 原数值 analyzer | PASS，85 pairs / 64 jitters / 静态连续帧；current-only、factor0、flat 与 jitter 方向门均未放宽。正确/反号 jitter RMS=0.00380409/0.213173；flat max=0.015625 | `taa-rg/analysis.json`、`taa-rg/observations.csv`、`taa-rg/exit-code.txt` |
| Capture jobs + Volume，原生 GBV | PASS，36 帧；2 有效请求、拒绝请求 completion=0，36 面中心像素、54 SH 分量；prefilter mip0 颜色/方向通过，diffuse irradiance 仅有限值/非黑 smoke。Volume color/depth、主线程发布、Remove 后回调冻结及 Ref 释放通过 | `capture-jobs-gbv/capture-jobs.json`、`capture-jobs-gbv/capture-graph.csv`、`capture-jobs-gbv/capture-pixels.csv`、`capture-jobs-gbv/capture-sh.csv`、`capture-jobs-gbv/volume-preview.json` |
| Capture GBV 诊断 | errors=0 / warnings=220；ID 677×4、679×16、971×191、974×8、1361×1，无已记录的状态/生存期警告。不是零 warning | `capture-jobs-gbv/native-validation.json`、`capture-jobs-gbv/warning-ids.json`、`capture-jobs-gbv/native-validation.json.messages.log` |
| Capture jobs + Volume 最终 GBV 复验 | PASS / exit 0，36 帧；同范围 36 面像素、54 SH 分量及 Volume smoke 通过；errors=0 / warnings=219，ID 677×4、679×16、971×190、974×8、1361×1，仍无已记录的状态/生存期警告；旧 220 条记录保留 | `capture-jobs-final-gbv/capture-jobs.json`、`capture-jobs-final-gbv/native-validation.json`、`capture-jobs-final-gbv/native-validation.json.messages.log`、`capture-jobs-final-gbv/exit-code.txt` |
| 生产 StaticDiffuseProbe 旧回归 | 历史 PASS：42 帧 / 6 captures / 36 faces，双遍 revision、同组 restart stale、Scene alias stale、独立资产及源 revision 保留；仅代表旧范围；最新修复由下行独立结果覆盖 | `production-bake-scene-tick/production-bake.json`、`production-bake-scene-tick/production-sh.csv`、`production-bake-scene-tick/exit-code.txt` |
| 生产 StaticDiffuseProbe 最新回归 | PASS / exit 0：46 帧 / 8 captures / 48 faces；first Clear、restart/Scene stale、双遍 revision、独立资产/源 revision、保存失败保留、DB 持久化、稳定 handle publication 均 true；seeded revision=1000，restart revision=1005 | `production-bake-exported-system/production-bake.json`、`production-bake-exported-system/production-sh.csv`、`production-bake-exported-system/exit-code.txt` |
| Native Buffer readiness / readback | PASS 76 checks，含真实队列 gate 下 allocation-only 即时 ready、Append/Indirect counter fence 与初值回读 | `buffer-readback/buffer-readback-summary.json`、`buffer-readback-exit.txt` |
| RenderGraph contract | PASS 29 checks / 0 failures / 12 GPU subresources，immediate interleave=true；独立 GBV 产物保留 | `rg-contract/rendergraph-summary.json`、`rg-contract-final-gbv/rendergraph-summary.json` |
| Sky Cubemap | PASS 77 checks / 3 生产 Graph routes / 18 faces / 90 native pixels；无 filter 像素数值 oracle 或 Editor 视觉结论 | `sky-cubemap/sky-cubemap.json`、`sky-cubemap-exit.txt` |
| GameUI cooked runtime 非图像 | `--no-image-capture` exit 0，cook/manifest/加载/HUD 输入、500×3 stress、popup/error/perf 记录通过；日志明确跳过 PNG，不作为 HUD 图像或性能收益验收 | `game-ui-run.log`、`game-ui-exit.txt`、`game-ui/m4_trace.log` |
| GameUI 非图像复验及 Editor 源夹具 | `--no-image-capture --preserve-editor-fixture` exit 0；同范围非图像复验 PASS，package 删除原 SourceProject/Assets 前已复制 EditorSourceFixture，Editor HUD 的原生尺寸图像由下述独立会话验证，不从该非图像运行推定 | `game-ui-editor-only-run.log`、`game-ui-editor-only-exit.txt`、`game-ui-editor-only/EditorSourceFixture/GameUIM4.ailuproject` |
| Editor 当前主路径图像对照 | 对有效 M3 基线：FinalBlit / DeferredLightingPass / ToneMapping 各 3 帧连续、896×512。8-bit 像素单位：Final RMS=0.0991295 / max=1 / p99=0；Lighting 完全相同；ToneMapping RMS=0.102474 / max=2 / p99=1 | `current/image-comparison.json`、`current/FinalBlit-status.json`、`current/DeferredLightingPass-status.json`、`current/ToneMapping-status.json` |
| Editor Window / Scene / GameView transport | Window PNG 1491×902、tone_map_hdr=false；SceneView 896×512、GameView 800×450 PNG 输出有效。该组抓图后仅追加 LightingSystem DLL ID 导出修复，渲染实现相同；HUD 不由此推定通过 | `current/window/session_6/capture.json`、`current/scene-status.json`、`current/game-status.json` |
| Editor Picking 历史用例报告 / 整体运行失败 | 用例报告 PASS：63 engine / GPU / present frames；进程未自然退出，owner 抓主线程栈后强制终止 exit -1，整体不可记 PASS。栈位于 GpuResourceRegistry::Clear → D3DShader/Shader 析构 → std::set erase/distance 迭代，主线程 CPU 忙 | `picking/report.json`、`picking/hang-main-stack.json`、`picking/hang-cleanup.txt` |
| Editor Picking 修复复验 | PASS，63 engine / GPU / present frames；进程自然退出 exit 0，旧挂起/强制终止失败仍保留 | `picking-fixed/report.json`、`picking-fixed/exit-code.txt` |
| Editor Offscreen 实际输出 | PASS / exit 0，61 engine / GPU frames；window_bound=false、swapchain_count=0、present_count=0；FinalBlit PNG 1600×900，父代理目视确认红地、白墙与天空 | `offscreen/report.json`、`offscreen/exit-code.txt`、`offscreen/graph_capture/session_1/capture.json`、`offscreen/graph_capture/session_1/offscreen_graph_final_0000.png` |
| Editor Play HUD 历史失败 / 所有权修复 | `hud-editor`、`hud-diagnostic`、`hud-no-resize` Play 后失败，exit 1；default_ui slot 3 / Texture2D handle 414/415 stale，继发 live packet / RTTI 异常。RenderView 已持有当前 source 强引用；新运行的长帧/原生尺寸图像证据与 resize 瞬态限制见下行 | `hud-editor/bin/FileAppender_log.txt`、`hud-diagnostic/bin/FileAppender_log.txt`、`hud-no-resize/bin/FileAppender_log.txt`、`build-m4-view-output-owner.log` |
| Editor Play HUD 旧 resize 单帧限制 | `hud-final` Play/Stop 与 edit/game/window 捕获成功，跨 394 帧超过旧 120 帧淘汰窗口，Stop 恢复 Scene revision=7；Game PNG 1280×720。按钮文字与 75% HealthBar 可见，但 HealthText/AmmoText 未显示；后续诊断确认是强制 resize 引起的新字号 atlas pending 瞬态，不代表长期缺字。旧单帧限制保留；exit-code.txt=0，旧会话仅保留 exit-code=0 事实，最终退出由后续独立会话验证 | `hud-final/play-hud-status.json`、`hud-final/stop.json`、`hud-final/observe-before.json`、`hud-final/observe-after.json`、`hud-final/exit-code.txt`、`hud-final/project/Saved/Automation/ViewCapture/session_2/view_2_0000.png` |
| Editor HUD 原生尺寸路径 | `hud-native-size` 800×450 GameView PNG 由父代理目视确认 75/100、42/120、75% HealthBar 与四按钮，Stop 后 HUD 移除；架构路径 PASS。exit-code.txt=0 已存在，该早期会话退出细节不外推；最终自然退出/几何背景由下述独立会话验证 | `hud-native-size/play-hud-status.json`、`hud-native-size/stop.json`、`hud-native-size/exit-code.txt`、`hud-native-size/project/Saved/Automation/ViewCapture/session_1/view_1_0000.png` |
| HUD resize 缺字诊断 | 两 Text 初始 6 glyph、content rect 正确、atlas resolved=true；强制 1280 capture 引起 contentScale/字形 metrics 改变，atlas true→false→true。原生尺寸文字显示正常；临时 Basic trace 已删除，字体/UI 实现未改 | `hud-text-diagnostic/bin/FileAppender_log.txt` |
| PNG transfer CPU oracle | PngCaptureEncoderSmoke 实编译运行 PASS：40 checks / 0 failures；sRGB8 原字节、linear UNORM 仅 sRGB transfer、float/half 按选项 Reinhard，含 RGBA/BGRA、alpha 与 row pitch | `png-transfer.log`、`png-transfer/` |
| Editor Offscreen 最终色彩复验 | PASS，73 engine/GPU frames、自然 exit 0，window_bound=false、swapchain_count=0、present_count=0；UNORM PNG transfer 修正后的 1600×900 FinalBlit PNG 有效，父代理目视红地/白墙/天空 PASS | `offscreen-final/report.json`、`offscreen-final/exit-code.txt`、`offscreen-final/graph_capture/session_1/capture.json` |
| Editor HUD 最终真实场景 | `hud-transfer-final` 5000 帧自然 exit 0；完整 75/100、42/120、75% 血条与四按钮叠加红地、白墙、天空，父代理目视 PASS；Stop 移除 HUD、恢复 edit / revision 13；HealthFill=(236,124,124) | `hud-transfer-final/play-hud-status.json`、`hud-transfer-final/stopped-status.json`、`hud-transfer-final/image-analysis.json`、`hud-transfer-final/exit-code.txt` |
| HUD 最终 Native Debug | errors=0 / warnings=244，GBV=false；ID 677×4、679×16、971×215、974×8、1361×1，保留全部 metadata 警告，不声明零 warning 或全局无泄漏 | `hud-transfer-final/native-validation.json`、`hud-transfer-final/warning-ids.json`、`hud-transfer-final/native-validation.json.messages.log` |
| 同 PlayScene 场景→HUD 输出色彩测量 | FinalBlit DDS DXGI_R11G11B10_FLOAT 与 GameViewOutput sRGB PNG，在 HUD 外 324096 像素 RMS=0.333763 / p99=1 / max=2（8-bit 单位）；非同帧，原 1-byte equality=false 保留，不声明逐像素一致；错误额外 Reinhard oracle RMS=12.7131。Play/Stop 跨状态 RMS=23.8704 不作色彩 oracle 或新回归结论 | `hud-source-final/same-scene-color-analysis.json`、`hud-source-final/source-status.json`、`hud-source-final/game-status.json`、`hud-transfer-final/image-analysis.json` |
| PNG transfer 最终精确 oracle | PngCaptureEncoderSmoke PASS 40 checks / 0 failures；Editor ViewCapture 对显示线性输出显式 tone_map_hdr=false，避免再次 Reinhard | `png-transfer-final.log`、`png-transfer-final-exit.txt`、`build-m4-display-capture-final.log` |

这些 synthetic GPU/数值与独立 runtime 结果不替代 Editor-only 图像门；Player 图像仍不采集（D007）。 M4 按 D020 使用 GPU 数值与独立 readback oracle 验证六面/SH/Volume，Editor 图像门由上述真实 Editor 会话满足；未采集 Player 图像。


| 阶段 | Build | Smoke | Debug/Graph | 回归 | 结果/证据 |
|---|---|---|---|---|---|
| Baseline | 通过 | 未运行 | 未运行 | 未运行 | 源码改动前 `cmake --build --preset build-debug --parallel` 成功；当前 dirty snapshot；未采集真实项目画面 |
| M1 | 通过 | 通过 | 通过 | 部分 | 既有 TAA/Probe、LayerMask/Shadow/CustomVP、per-camera resize 运行证据通过。Editor-only 帧/窗口图像清单在 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M1_20261124`；可见天空与 ShadowBlocker 阴影、ToneMapping 与 RenderGraph 颜色输出。TransparentPass 未出现在所选场景，ShadowCastPass 深度抓帧失败，Debug Graph 面板视觉检查未完成 |
| M2 | 通过 | 通过 | 通过 | 通过 | `cmake --build --preset build-debug` PASS；`RenderPathContractSmoke` PASS 6 cases；`TaaGpuAcceptance --feature-policy` exit 0 / D3D12 errors=0；`RhiValidation --case RG-CONTRACT` exit 0 / errors=0，新增 resource ordering edge PASS；Editor `DeferredLightingPass`, `FinalBlit`, `ToneMapping` PASS。PathTracing final output image PASS；中间 `RayTrace GI` selector 未命中，路径选择和 pass presence 由 TAA Graph snapshot 测试确认。证据在 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M2_20261124` |
| M3 | 通过 | 通过 | RG 29 checks / raster GBV 通过 | GPU/数值/Editor 图像通过；剩余交互由用户自行验证 | USER_RELEASED，见 D016；不是完整验收 PASS |
| M4 | final-clean 默认 / final-player-png / display-capture-final PASS | Capture GBV、生产 8 captures / 48 faces、Buffer 76、PNG 最终 40 checks PASS | RG 29 / 12 subresources；Sky 3 / 18 / 90；Volume 25/64 samples PASS | 既有 Feature/Layer/Resize/TAA、Picking 63、Offscreen 73 与 HUD 5000 帧自然退出、Editor 图像/色彩证据 PASS | Accepted，旧失败与 warnings 保留 |
| M5 | 见 M5 记录 | 见 M5 记录 | 见 M5 记录 | 见 M5 记录 | USER_RELEASED，归档见 D022 |

记录每轮：命令/配置、执行时间、退出码、错误摘要、日志文件路径、截图/PIX/RenderDoc 或自动化捕获结果、问题号。

## Blockers

### M4 checkpoint（2026-11-24，Accepted）

- M4 无未解决阻塞项；最终默认/Player/PNG 与显示 capture 修复构建 PASS，旧 build/首次 Clear/Picking 挂起/HUD stale 等失败与栈全部保留。
- Capture 最终 GBV 36 帧、errors=0 / warnings=219；8-capture / 48-face 生产 Bake、76 buffer checks、RG 29 / 12 subresources、Sky 3 routes / 18 faces / 90 pixels、PNG 40 checks 通过。
- Picking 修复后 63 帧自然 exit 0；Offscreen 最终 73 帧自然 exit 0，无 window/swapchain/present，实际 1600×900 PNG 通过。
- HUD source Ref 修复后，最终真实红地/白墙/天空场景上完整 HUD 5000 帧、自然 exit 0；Native Debug errors=0 / warnings=244。Stop 移除 HUD 并恢复 edit / revision 13。
- 同 PlayScene 非同帧源 DDS 与 GameOutput PNG 的测量 RMS=0.333763 / p99=1 / max=2，1-byte equality=false 保留；精确 transfer 由独立 CPU 40 checks 证明。Play/Stop 跨状态 RMS=23.8704 不作为色彩 oracle。
- TexturePreview 以生产 VolumePass 的 GPU color/depth 25/64 samples、UI target callback、remove 后 callback 冻结与 weak release 通过；不外推 M3 鼠标交互。GPU 顺序验收方法见 D020，未声明 PIX 会话。
- 新尺寸 capture 的字体 atlas 瞬态、native PSO metadata warnings、静态 Type allocator 警告保留为 Known Follow-ups。M3 用户接手项仍由用户验证。

### 本机续做 checkpoint（2026-11-24）

旧机器产物不要求在本机存在，不据此撤销历史记录。本轮证据根目录为
`F:\AiluEngine\TestArtifacts\RenderArchitecture_M3_Local_20261124`；最终独立二进制在 `bin/`，与构建输出一致，配置和缓存也位于该任务目录。

- **已修复**：`PickFeature::GetPickID` 原本从 GPU worker 查询 Scene/registry 并调用 Selection。现在只复制回读值，投递主线程后才校验 Scene 和解析实体；SceneView 完成 lambda 去掉未使用的 `this` 捕获。
- **已修复**：batch 无 EditorLayer 时，`ShutdownEditorServices` 原本在 GPU drain 前释放 ImGui。现将停止 render thread / WaitForGpu 提至所有 Editor rendering owner 的销毁之前。
- **已修复**：Graph 搜索框使用 `InputBlock(String{})`，不再以字面量 `placeholder` 作为实际初值；键盘搜索/清除尚未完成最终原生复验。
- **Build PASS**：最终 `cmake --build --preset build-debug`，`build-shutdown-fence.log`；此前 `build-picking-main-thread.log` 等保留。新增夹具首次误用 Quaternion 常量的编译失败已修复，不覆盖失败日志。
- **GPU regression PASS / process exit 0**：`picking-final-shutdown-fixed/report.json` 和 `exit-code.txt`，67 engine frames / 66 GPU frames。`FileAppender_log.txt` 记录 `source_pick=PASS pending_before_switch=true aliased_entity=4294967298 stale_pick=REJECTED destination_pick=PASS main_thread=PASS`。新旧 Scene 使用完全相同的实体 handle，确保身份校验确实必要。显式 Debug Layer/DRED 配置；本轮不是全功能 GBV 或 DXR 验收。
- **失败复现保留**：`picking-worker-repro/report.json` / exit 1，以 `Picking completion ran outside the main thread` 失败；`picking-final-isolated` 虽用例报告 PASS，但自然退出 2170/0x87A，`crash.log` 指向 ImGui DX12 buffer 释放，不能计整体 PASS。前两轮 offscreen 夹具缺少 Editor gizmo/图标资源的 shader-null 断言也保留；用例最终明确使用 hidden-compat。
- **原生 Picking/Preview**：墙体、地面、空背景选择正确；A/B 相机选择激活/切换 Preview，选择非 Camera 后 Preview 关闭；AssetBrowser 双击成功切换到 5-entity 第二 Scene，新 Scene Picking GUID 正确。这些输入证据来自本轮线程修复前的原生实例；修复后线程及跨 Scene 正确性由上述 GPU 回归证明，最终原生复验仍需补齐。
- **原生 Graph**：Dark 下选择 `_CameraDepthAttachment` 后实际显示几何深度与 Pass Access；Dark/Light 均可冻结/恢复。`native-analysis.json` 确认两次冻结均为 frame 20731，preview ROI `(922,243)-(1778,642)` RGB 差为 0；窗口抓帧均为 1779×1068。此项不外推为全部控件或多 View 来源切换通过。
- **未完成**：最终二进制的 Graph 搜索/清除、独立 View 来源切换与相关原生收尾。较早键盘尝试未改变搜索内容，期间发现用户输入/窗口遮挡，不能据此断定产品键盘路由缺陷，也不能记 PASS。用户随后允许短暂前置，最后通过物理 Esc 停止了 Computer Use；此后没有继续原生输入。
- 最后启动的独立 Editor PID 为 `53980`，exe 为上述 `bin/Editor.exe`，工程为 `project/M3Local.ailuproject`。它只用于隔离 fixture，未保存测试场景；继续前先核对进程是否仍存在。两主题测试已恢复 Dark；源码仍未提交。

**当前门槛**：用户随后按 D016 明确放行 M3；剩余原生验收转由用户自行完成，不再阻塞 M4。M3 为 USER_RELEASED，不是完整验收 PASS。旧 checkpoint 的 CUA 初始化拒绝只描述旧机器，不再描述本机状态。

### 旧机器 checkpoint（保留历史）

M3 checkpoint（2026-11-24）：证据根目录 `F:\AiluEngine\TestArtifacts\RenderArchitecture_M3_20261124`。

**待验收**：原生 Picking（含 readback 期间切 Scene）、Preview 激活/关闭、Graph 选择/冻结/清除等鼠标交互。CUA 初始化被系统拒绝：`GetCursorPos 0x80070005`。这不是 USER_SKIPPED/USER_RELEASED，M3 不得改记 Accepted。

已完成：

- 字段清单 `m3-field-audit.md`；用户明确授权分批迁移。全部调用方使用 RenderPassContext，无旧 RenderingData 类型、alias 或 overload。Frame/Scene/View/Graph 分域，Renderer 隐式 current 状态移除；Scene/frame 一次准备，View CB/area lights 独立。
- TAA/Exposure/SR 校验 ViewID；Fog/RayTraceGI/Clouds 使用独立 View 状态；FrameResource 与 output/cull/scene 缓存按既有 fence/idle 窗口回收。DXR 直接绑定完整 ViewCB；当前硬件不支持 DXR，仅编译通过。
- 默认 Debug build 与显式 Player PASS：`build-final-complete.log`、`build-final-player.log`；最后 UI 修改的默认构建为 `build-final-graph-columns.log`。
- `final_two_view_taa_full/run.log`：160 帧 PASS，D3D12 errors=0。frames 31–50 两相机均实际包含 TemporalAA；交替分辨率、相反 LayerMask/IBL flags、相反顺序、两 Scene 独立缓冲、Camera/Scene 销毁及超过 120 帧 idle 窗口通过。双 PathTracing 记录数各 1；12 个实际 cube face 和 12 份独立 CameraCB 通过。
- `final_taa_shared_readiness`：85 对 production TAA Graph 输入/输出通过原 analyzer：有效输入、64 jitter、连续帧、first/toggle/cut/resize/FOV/rotation current-only、factor0、平坦区域和 jitter 方向。正确/相反 jitter RMS 约 0.00380/0.21314，未降低阈值。
- `final_raster_gbv_ready_v2/run.log`：Debug Layer/GBV/DRED 明确启用；14 帧 raster-only、单 Probe PASS，D3D12 errors=0；DDGI 更新及 3 项 bindings 通过。该分组跳过 Clouds/Ray，不等于全功能 GBV；完整正常 GPU 范围由 160 帧用例独立证明。
- `final_rg_contract_ready/rendergraph-summary.json`：29 checks / 0 failures / 12 GPU subresources / immediate_interleave=true。`render-path-smoke.log` 6 cases、`final_layer_mask` 10 cases、`final_resolution_state` 6 cases PASS。
- 隔离后台 Editor 的 exe/DLL hash 匹配构建输出；场景为 02_RedFloor_WhiteWall。`editor/acceptance-*` 四组各 3 帧（832x448），含 Deferred/Lighting/ToneMapping/Compute PathTracing；Light/Dark 原生 Graph 窗口均捕获。Camera/path/theme 已恢复，Scene revision 保持 9；未保存场景、未采集 Player 图像。分析为 `editor/acceptance-image-analysis.json`，PathTracing 按关闭积累时的自身噪声对照解释。
- 最终 Graph 面板修复 Texture/Pass stretch 列被挤到零宽的问题，沿用原生横向滚动；`editor/columns-graph-light`、`editor/columns-graph-dark` 截图确认两主题的资源名、Pass 名和完整 ViewID 来源标签可读。`columns-theme-restored.json` 与 `columns-scene-after.json` 记录恢复结果；此项只证明显示，不代替控件交互验收。
- 同姿态 M2 图像对照：Deferred Final RMS 0.06380、Lighting RMS 0.00211（8-bit 像素单位），两者 p99=0；PathTracing 对照 RMS 14.71586，与本轮非积累相邻帧 RMS 14.81602/14.79700 同量级，不宣称逐像素一致。
- Picking readback 捕获已渲染 Scene identity，回调重新核对；Gizmo 读取当前 Scene；outline handles 由当前 Graph executor 持有。Source/build 通过，原生跨 Scene 输入仍待验收。

保留的故障记录：

- 旧 `final_view_gpu*`、`diagnostic_two_ray*`、`final_raster_gbv*` 的 FAIL/中断均保留；旧 `887a0006/7` 不记 PASS，0xCDCD index 地址是设备移除后的次生症状。最终修复包括首用 buffer readiness、独立 ReSTIR history-valid、共享 draw/dispatch snapshot readiness、geometry readiness、DDGI 分配/更新顺序以及逐 Pass BlueNoise 绑定。后续完整 GPU 与 raster GBV 均通过。
- group-state 清空与单 group/native list 的调度诊断无效，已撤回；默认 render thread、graphics jobs 和增量绑定未改。串行对照不计默认范围验收。
- 旧 TAA --rg 夹具只有 Execute，超时无样本；迁移 Graph 入口并直接导入解析 HDR fixture 后修复黑输入；toggle 从 HashCode 改为 RuntimeId。所有旧失败和原数值阈值保留。
- LNK1201：约 61 GB 空闲；单次关闭增量链接重试无效。旧 Engine/Editor PDB 留在 `pdb-before-relink`；正常 Debug 重新生成 PDB 后通过，未改全局构建选项。Fixture 既有缺失 sprite/surfel_disk.alasset 警告不算已验收特性。

## Next Step

后续验收事项见 `m5-validation-and-hard-cut.md`。历史内存差值再次出现时，保留现场并采分配调用栈。

## Known Follow-ups

`capture_view` 指定新尺寸的首帧不等待新字号 atlas ready；`hud-final` 的 1280×720 缺字截图保留为瞬态限制。
`hud-text-diagnostic` 的 metrics 与 atlas true→false→true 及原生 800×450 完整文字证据说明，不能据单帧判断 HUD 长期缺字；本轮不改变 capture 等待或字体策略。

Native PSO metadata warnings 与静态 Type allocator 警告继续保留，不将 errors=0 或自然退出外推为全局零 warning/无泄漏。
完整 Debug/回归矩阵、性能与最终硬切收尾见当前 M5 文件。Forward+、多后端、异步 Compute、Parallel Recording 属于后续任务，见 `README.md`。

## Outcomes

**M1 USER_RELEASED，M2 Accepted，M3 USER_RELEASED，M4 Accepted，M5 USER_RELEASED。计划已归档。**

M5 已通过干净 Debug 构建、Player 非图像回归、Probe/Capture、透明材质、主要 RHI GBV 和后台 Editor 抓帧。修复后保留原测试阈值。RHI benchmark 复验三次 PASS。历史 M3→M5 约 264 MiB private commit 差值在四组后续对照中均未重现，分配来源仍未确定。重构前性能基线与原生工具交互验收仍缺证据。

M4 最终构建、GPU/数值、独立 readback、Editor-only HUD/Window/Offscreen 图像及自然退出证据已完成；具体范围与非同帧色彩测量限制见 Validation / D020。D007 保持：Player 只构建及非图像测试，共用 GetGameViewTarget/transfer 路径与 Editor/CPU oracle 提供对应 HUD 合约证据，不声明 Player 图像验收。

最终审查 `review-final/files.json` 记录相对 pre-dirty 的 M4 delta 共 83 文件（含正常 codegen 行号更新）；旧 API 搜索无活跃 hits、diffcheck PASS。全部 owned Editor/Taa/GameUISmoke 已结束；Dock 自动保存漂移按 HEAD+preM4 patch 恢复且 hash 匹配，保留原 dirty。

旧失败、非零 warnings、字体新尺寸首帧瞬态与静态 Type allocator 警告均保留。各阶段放行和验收结果见状态表。归档记录基于当时工作树及已记录的测试工件。

## Resume Protocol

后续处理遗留项时，先阅读 `README.md`、本文件和对应阶段记录，再核实当前源码、构建及验证证据。
