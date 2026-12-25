# Progress

## Current Milestone

**M4 — Optimization & Backend Portability（可执行 DX12 Gate PASS；VK 当前不可用，技术验收 NOT_RUN；停止于 M4）**。M2 条件放行缺口、M3 选配边界保留；未启动 M5。

## Progress

- [x] [M0 Contract & Baseline](m0-contract-baseline.md)
- [x] [M1 Minimal GPU Emitter](m1-minimal-gpu-emitter.md)
- [x] [M2 Parity & Lifecycle](m2-parity-lifecycle.md)（用户接受条件放行；技术未满足项见 M2 补充验收）
- [x] [M3 Rendering & Modules](m3-rendering-modules.md)（核心 Gate PASS；选配边界与未测项见 M3 验收）
- [x] [M4 Optimization & Portable](m4-optimization-portable.md)（适用 DX12 Gate PASS；Vulkan 等后端恢复可用后补真实 validation）
- [ ] [M5 Optional Advanced](m5-optional-advanced.md)（非首版必选）

## Decision Log

- 2026-12-25（核心架构）：扩展现有 VFX 资产/编辑器体系，不另造 GPU 粒子编辑器；通用 GPU simulation 与无状态 world-cell producer（雪/雨）作为两个合法 producer 共享绘制契约。
- 2026-12-25（决策 1 — `DeviceCaps` SM 字段）：M0/M1 在 `RHI::DeviceCaps` 中补齐 Shader Model 查询字段（参照 `D3DDeviceCaps.cpp:25` 对 `E_INVALIDARG` 的旧运行时容错），并跑 `python Test/CheckRhiPublicHeaders.py` 校验无 DX12/Windows 泄漏。
- 2026-12-25（决策 2 — 新增 `bounds` 字段）：在 `VfxEmitterDesc` 新增可选 `bounds` 字段（`bounds_min`/`bounds_max`），保持 `schema_version: 1`；CPU 缺省不变并走现有 `ConservativeBounds`，编码时未设置省略以保持旧 CPU JSON roundtrip 不变；M1 GPU emitter 必须提供有效 `bounds`。`kLocal` 下转世界变换 8 角点；`kWorld` 推荐 `emitter-origin-relative` 并对移动发射器按位移扩张。
- 2026-12-25（决策 3 — GPU `spawn_serial` 与上限）：`PrepareSpawn` 用 `uint2 (serial_lo, serial_hi)` 维护 `spawn_serial`（软件 32-bit 进位，不依赖 64-bit UAV 原子操作），仅对 `accepted` 范围递增以严格匹配 CPU `VfxSimulator.cpp:855–862`（满池丢弃不递增）；对齐 `max_spawn_per_emitter_step = 4096` 与 rate→burst 截断顺序；拆分 `Spawn` + `UavBarrier` + `SpawnCompact` 处理余步死亡避免 `AliveOut` 留洞。
- 2026-12-25（决策 4 — `RenderPipeline` 调度与 `zero_burst`）：pre-view compute 必须在 `UIRenderer::Prepare()`（line 319）之后、`capture_jobs`（line 378）之前执行，去重收集 `ActiveScene()` ∪ `capture_jobs._scene_owner`；GPU runtime 用独立 `_initial_boundary_pending` 防止 `VfxPreview` 多次 `PrepareForRender(0)` 漏发/双发 `zero_burst`。
- 2026-12-25（决策 5 — 分层、Barrier 与无 Counter Args）：`Engine/{Inc,Src}/Vfx/` 保持设备无关，GPU pool/dispatch/packet 放 `Engine/{Inc,Src}/Render/Vfx/`；`VfxGpuRuntime` 提供显式 `ReleaseSceneGpuVfx(scene_id)`；使用 `GPUBuffer::CreateSync(const BufferCreateDesc &, ...)`（`kIndirect | kStorage`、`_create_counter=false`、`element_size=4`）；在 pass 内按阶段批量显式调用 `cmd->UavBarrier()`。
- 2026-12-25（决策 6 — M1 拒绝矩阵与 Shader 隔离）：不修改 `vfx_particle.hlsl`，独立新增按需 lazy 加载的 `vfx_gpu_particle.hlsl` 与 `vfx_gpu_*` pass 名；按 backend 放行 `HasVfxMaterialContract` 与 `BoundBuffers()` 白名单；GPU indirect 预算独立于 CPU `kMaxViewParticles`；M1 显式拒绝 CPU/GPU 混用 Effect 以及 GPU emitter 上的 `sort != kNone`、`parameter_bindings`、`trails`、`events`、`prewarm`、`preview seek` 与缺失 `bounds`。
- 2026-12-25（文档拆分）：按仓库 ExecPlan 规范拆分至 `Doc/exec-plans/active/AiluEngine_GPU_VFX_ExecPlan/`。

- M0 定案：`schema_version: 1` 的可选对象 `bounds: {bounds_min:[x,y,z], bounds_max:[x,y,z]}` 两角都必填、有限且逐轴 min ≤ max。缺省时 encoder 不写该键，CPU 继续使用原 ConservativeBounds；有 bounds 时目前只做保存与验证，不改变 CPU 裁剪。Local 是 emitter 本地 AABB，转世界包围盒要包含变换八角点；World 是 **emitter-origin-relative** 的世界轴偏移，不随 emitter 旋转/缩放。移动 emitter 时 M1 须包住存活粒子历次出生原点的包络，或显式采用安全界/禁用裁剪，不可把当前原点小框当成所有历史粒子的范围。
- M1 矩阵（仅冻结契约，未实现）：每 emitter 选 backend；CPU-only 保持现有模块。首个 GPU effect 只能全 GPU、world、point/box、billboard、恒定 curve/gradient、有效显式 bounds。混合 CPU/GPU、非 none 排序、参数绑定、Trail、event 两端、prewarm、preview seek 及其余 shape/space/renderer 均需给出定位到字段或操作的结构化拒绝。没有实际要求的 Shader Model/设备、indirect/UAV 路径就不能执行；未知能力禁止当作支持，不能静默伪装成 CPU 成功。M0 继续拒绝全部 GPU backend；不添加 scheduler、buffer 或 shader。
- ABI：`Render/Vfx/VfxGpuAbi.h` 是之后实现可复用的 80B/16B 粒子布局（5 个 16B lane）；直接复用 `Render::DrawIndexedArguments` 的原生 20B/4B 布局，不为 indirect 强加 16B 导致 stride 变 32B。并非已有 64B CPU render upload 的扩容。不宣称尚不存在的 HLSL shader 已经互操作。

## Surprises & Discoveries

- `Engine/Inc/RHI/Types/DeviceCaps.h` 当前没有 Shader Model 字段，仅含 binding/heap tier、描述符上限与 AS/RT/inline RT。
- `Engine/Src/Render/Buffer.cpp:85` 会把 `EGPUBufferTarget::kIndirectArguments` 自动 OR 上 `kCounter`；`Buffer.cpp:356–372` 已提供 `GPUBuffer::CreateSync(const BufferCreateDesc &, ...)` 且 `!HasCounter()` 时立即可用。
- `Engine/Src/Render/RenderGraph/RenderGraph.cpp:1343,1364` 只在 pass 前后调 `cmd->RequireState(...)`，不会自动插入 `D3D12_RESOURCE_BARRIER_TYPE_UAV`。
- `Engine/Src/Render/RenderPipeline.cpp` 中 `UIRenderer::Prepare()` 在 line 319 才将 `VfxPreview` 的独立 `_scene_owner` capture job 入队，晚于 line 276 的 `PrepareFrameViews`。
- `Engine/Src/Scene/Scene.cpp:2238`（`PrepareForRender`）和 `2261`（`LateUpdate`）都会触发 `kPostAnimation`；`Editor/Src/Vfx/VfxPreview.cpp` 有 8 处调用 `PrepareForRender()`。
- `Engine/Inc/Render/Shader.h:413` 限制 `ComputeShader::kCBufferSize = 1024u`；`CommandBuffer.cpp:1318` + `Shader.cpp:2096` 已在每次 `Dispatch` 分配独立 upload 切片。
- `Engine/Src/RHI/DX12/D3DContext.cpp:3306–3313` 在 `!cmd_disp->_bindings._is_ready` 时仅打 WARNING 并跳过，而 `RenderGraph::Execute()` 仍返回 `true`。
- `Engine/Src/Vfx/VfxSimulator.cpp:801–822` 对单步 rate 与 burst 均按 `_max_spawn_per_emitter_step = 4096` 截断；`855–862` 仅在未满池丢弃时递增 `_spawn_serial`。
- `Engine/Src/Vfx/VfxCodec.cpp:1206` 的 encoder 当前硬编码写 `"cpu"`；`1399–1401` 声明 `supported_backends: ["cpu"]`；`1573–1580` 描述 `backend`；`Editor/Src/Editors/VfxAssetEditor.cpp:1438` 硬编码字段列表（不含 `bounds`）。
- `Engine/Src/Render/Vfx/VfxRenderPass.cpp:140–154,525–535` 强制要求 `g_vfx_instances`(`t10`)/`_VfxBaseInstance` 且拒绝额外 `BoundBuffers()`；构造函数（line 325）当前急加载 `vfx_particle.alasset`。

- M0 在 BoomBac 核对源码立足点为 `a286d4ad`，不是计划初稿所列的 `cc73183d`。Foliage args 创建、DrawIndexedIndirect 和同 pass 的显式 UAV barrier 分别见 FoliageRenderer.cpp:422/543/610/630；RDG Import 只建当前 graph 的句柄，状态需求最终落在 command 的资源状态跟踪，不是跨 graph 的资源所有权或 fence；RenderGraph.cpp:131–132、1343/1364 没有为同态 UAV 访问自动插入内存屏障。graphics/compute 的 `kUseArtifact` 均在 cook 之外尝试 load/hydrate，冷 miss 经编译后 Store（D3DShader.cpp:874–954、1464–1557）。此为源码复核，非 cold/warm 性能测量。旧 M5 note 中 CPU 为唯一仿真 producer 的事实未改动。
- 原 HEAD 与仅改 SM 时，`CheckRhiPublicHeaders.py` 都报告相同两处历史 Render 实现层依赖（Shader.cpp、RayTracing/RayTracingShader.cpp 为构造搜索目录而 include D3DShaderCompiler.h）；公共头子集本身无违规。将原路径函数体原样归入现有 Render/ShaderDependencyPath.h，DX12 旧 API 转调，Render 调用方不再包含 DXC 声明。没改路径顺序、Cook 行为或审计白名单。修复后原脚本结果 17 roots/19 headers/30 audited seams/0 errors。
- 首轮全量 Debug 暴露 BlenderLiveLink 缺少 ShaderNameRegistry.h，补直接 include；VfxRuntimeAutomationSmoke 的已有 authoring 源表漏链 ComponentEditorHelpers.cpp，补入该测试 target（修复三个 UI helper LNK2019）。二者仅为既有基线解阻。首次新 ABI 测试误把 schema_version 写入 effect JSON，已修为检查 DescribeVfxSchema 返回的 v1 元数据；effect payload 格式没有扩宽。

## Validation

**2026-12-25 / BoomBac / master `a286d4ad` 工作树。M0 Gate PASS。**

| 层级 | 实际结果 |
| --- | --- |
| 源码、序列化与布局 | schema v1 的 bounds 缺省/存在/非法、CPU 缺省与 GPU 拒绝均在新 smoke 覆盖；粒子 80B/align16、indexed args 20B/align4 及各字段 offset 静态断言通过。原 CPU 粒子 shader 未变。 |
| 头隔离 | 原命令 `python Test/CheckRhiPublicHeaders.py`：17 roots、19 headers、30 native seams、0 errors。 |
| Debug 编译与链接 | 独立 F 盘源码快照仅重定向 preset 输出目录，`cmake --build --preset build-debug` 全目标 exit 0；6 个独立 smoke target 另行显式构建（Editor lifecycle 编入 Debug Editor），均链接成功。未使用 build-develop。 |
| 自动化 | `VfxGpuAbiSmoke`（真实适配器 SM 6.8 = 原生 0x68）、`VfxCodecSmoke`（546 checks）、`VfxSimulationSmoke`（含 seed 1234 的固定步确定性）、`VfxRenderDataSmoke`（原 CPU 绘制 ABI stride 64）、`VfxRuntimeAutomationSmoke`、`VfxRenderSmoke`、`VfxEditorLifecycleSmoke`（119 checks）7/7 进程 exit 0。 |
| 实际 DX12 渲染、数值与交互 | RenderSmoke 在 RTX 5070 的原 CPU 粒子→实际 DX12 RenderGraph 离屏绘制上生成 17 个捕获，双视口隔离、混合/HDR/软粒子等数值断言通过；0 native errors，36 条已分类 warning（3 cache miss、33 fixture clear）。未测 GPU simulation、GPU 性能、新 HLSL 或实机主观视觉；Editor 的 Win32 物理输入和视觉验收均 NOT_RUN。 |

**证据入口：** `F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m0\M0-acceptance.json`。全量构建为 `final/build-debug-joined.log`；smoke 构建为 `final/build-smokes.log`，GPU 报告在 `runs-final/VfxRenderSmoke/capture/`，最终 Editor 报告为 `editor-lifecycle/receipt2/report.json`。初次失败和修复前报告分开保留，不是最终结论。

产物目录：`F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\`。

默认构建命令：`cmake --build --preset build-debug`（禁用 `build-develop`）。

## Blockers

M0 无剩余 Gate blocker。Editor 原夹具只允许旧 M4 目录，现额外仅认可指定 M0 隔离项目的精确路径；原有保护和断言仍在。首次进入原生验收时，旧 `_after_update` 在 Seal 前调用同步 ReloadAsset 被延期，保存后的重载断言失败；仅将 VFX 夹具移到第二帧 `_before_update` 并等待提交边界，生产 ReloadAsset/fence 逻辑未改。复测真实 save/close/reload/reopen 通过。

## Next Step

等待用户指令；未进入 M2。

## Outcomes

M0 已交付并验收；GPU backend 仍明确拒绝，原 CPU 路径保持默认。未提交或推送。

## M1 2026-12-25 — BoomBac / master a286d4ad（功能 Gate PASS）

- 合同：CPU 仍默认；GPU 仅 world / point|box / billboard / additive|premultiplied / no sort / constant lifetime curves，bounds 必填。Schema、typed validation、GUI backend/bounds、原子 patch 与子事件拒绝同步。未知 GPU readback 不作为 CPU 统计。
- 设备无关 planner 独立于显存；固定步、出生 crossing range、4096 限流、初始 zero-burst 一次、epoch 失效。Renderer 消费一次 Scene packet；RenderPipeline 在实际视图录制前去重 active 与独立 capture owner。
- 独立 GPU Shader、80B AoS、alive ping-pong、显式 free stack/counters、reserve→spawn→compact，阶段 UAV barrier，固定 20B indexed indirect args 与 per-view 私有 visible/args。GPU 路径 lazy，原 CPU HLSL 未修改。
- 证据：F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m1\。DXC 11/11 初版、GpuInit 复测通过；公共头 0 errors；全 Debug 通过（后续修正 standalone 无生产帧时使用独立 graph context，GPU target Debug 重编译通过），CPU planner 66 checks、Codec/Simulation/RenderData/RuntimeAutomation exit 0。首次 GPU smoke 因 standalone 缺生产 frame context 失败，修复并保留日志；最终 gpu-second 实际 RTX5070 DX12 PASS，0 native errors/0 unclassified warnings。
- GPU readback：16 容量请求17→16 alive + 1 drop；65536 容量 10000→4096 alive + 5904 drop；256 短寿命当步死亡并完整回收，alive/free 唯一、不交叠且总计 N。双视图实际 indexed indirect 6 index/16 instance，第三视图 args=0；3张实际 HDR/PNG。10s 同确定性 CPU/GPU 运动 position 0.00008154m、velocity 0.00001568m/s。

### M1 Decision Log / Surprises & Discoveries

- SM >= 6.6 且资源绑定能力已知才加载 GPU Shader；本机实际 SM6.8。DX12 当前 backend，未知/不支持明确拒绝，不回退伪装 GPU。Graphics Pass 验证专用 state/visible SRV、混合/深度/资源白名单。GPU world position 在出生时变为绝对 world，bounds 依然是 emitter-origin-relative 合同；移动时不以当前 origin 小范围做错误的历史粒子粗剔除，实际 GPU 粒子逐个按位置剔除。
- 固定 slot + 16 uint counters，CPU f64 排出生 crossing，只上传 16B ranges（零出生无 range buffer）；GPU Reserve 按 capacity/4096 请求并分配双 uint serial。Compact 使用带生死标志的 slot，避免并发读取正在回收的 free stack；generation 初始化所有 slot/索引一次。计数 32-bit，超 UINT32 的原始 requested 以饱和表示；极端诊断累计跨 32-bit 未宣称支持。每 emitter 一个 compute RDG pass 内逐阶段显式 UAV barrier，未实现跨 emitter 的 phase batching。
- Frame 归属：主线程一次消费 Scene GPU packet，实际 RenderPipeline active+独立捕获场景的去重闭环通过。首次 standalone 测试缺 producing frame context，增加合法 standalone frame index；首次真实 Pipeline 测试缺 Application 的终点 SealSubmissionFrame，修复测试 harness 而非生产协议。两次失败及原始日志保留。末次追加边界测试的编译曾遇自有 CPU RenderSmoke 运行中的 post-build 文件锁，待其及 Editor 退出后重试成功。Jolt 首次隔离 configure 缺嵌套 .git，复制原 M0 pinned e77f175595e64cb44218cc9d9d56fc365ad0e36a Git 元数据后 clean 复核成功；没有放宽依赖锁。
- 诊断：submitted dispatch/indirect command 为实际录制计数，不等于粒子数；可选验证 readback 才产生 GPU 存活/visible 数。未启用时 GUI/Automation 明示 unknown/null，CPU 采样和 CPU packet 统计不伪造 GPU 数据。M1 不启用常驻 readback。

### M1 Validation（最终）

| 层级 | 实际结果 |
| --- | --- |
| Source / RHI / shader | 原脚本 17 roots / 19 headers / 30 native seams / 0 errors；M0 ABI 80B align16 / indirect args 20B align4；GPU DXC 11/11 初版、Init 全重置复测成功，实际 Engine kUseArtifact native 编译/执行最终版本。CPU 原 vfx_particle.hlsl Git blob b967e26431c71d43bac83453515590ee16cc2431 不变。 |
| Debug | build-debug-final.log exit 0，全目标；build-smokes-final.log exit 0；追加 Test-only GPU edges build-gpu-edges-2.log exit 0。未使用 build-develop。 |
| CPU / schema | VfxGpuAbiSmoke SM6.8=0x68、VfxGpuPlannerSmoke 66、VfxCodecSmoke 598、VfxSimulationSmoke、VfxRenderDataSmoke、VfxRuntimeAutomationSmoke 全 exit 0。 |
| 原 CPU 实际 DX12 | VfxRenderSmoke 17 captures、0 native errors/0 unclassified warnings，36 classified。冷 cache CPU VFX 9/GPU VFX 0；M1 冷 CPU 和实际 pipeline CPU artifact SHA 9/9 相等；M0/M1 9 个 artifact 的可执行 DXIL/native signature chunks 哈希逐字节集合相同，完整文件 SHA/key 由于隔离绝对路径及 debug metadata 不同，不宣称文件逐字节相同。 |
| Editor 业务生命周期 | 119 checks，0 failure / complete / exit 0；真实 native Editor 中 save/close/reload/GUI drafts/Undo 等。用户物理输入或主观画质验收 NOT_RUN。 |
| GPU pool / boundaries | RTX5070 / DX12，gpu-edges 最终 PASS：16/256/65536、17→16+1 drop、10000→4096+5904 drop、死亡同 tick 回收、loop 全死后同 epoch 复用 16 slot，累计 spawned32/died16/serial32、停止发射后实际 alive0/free16、零发射、seed change 新 epoch、resize 同 view id、Scene 弱引用释放、zero-burst 去重、pause/resume/clear/restart；5 张实际 HDR/PNG，0 native errors/0 unclassified warnings（23 classified）。10s CPU/GPU deterministic position 0.000081539154m，velocity 0.000015676022m/s。 |
| 真 RenderPipeline | pipeline-second PASS，初始 active+独立 preview 2 pools、4 views、22 dispatch、4 indirect、0 rejected；重复同 publication 8 cull dispatch、4 indirect、owner simulation 不推进。3 张真实 pipeline PNG，native errors0；整管线常规 PSO/MRT warnings 有原始日志，不同于针对性 smoke 的 warning gate。 |

**性能实测**（BoomBac RTX5070/617.42，Debug+DX12 Debug Layer，1280×720，低 overdraw world box 12×6×0.1m、0.02m billboard；每档48预热+300个各自独立的 GPU fence 完成后的原始 timestamp；不使用 profiler 滚动平均。实际存活/可见均为目标 N，计时窗口禁用 readback。每帧6 dispatch、1 indirect。）

| 粒子数 | 模拟 median/P95 ms | ViewCull median/P95 ms | Draw median/P95 ms | 同帧总 median/P95 ms | 逻辑池 bytes |
| --- | ---: | ---: | ---: | ---: | ---: |
| 16K | 0.01814 / 0.02384 | 0.00464 / 0.00986 | 0.01683 / 0.02762 | 0.04064 / 0.05373 | 1589332 |
| 64K | 0.02918 / 0.03654 | 0.00618 / 0.01779 | 0.05277 / 0.06189 | 0.08986 / 0.10758 | 6307924 |

nvidia-smi 实测计时段 P0 约1942–2047MHz、memory 14001MHz；原始 CSV 包含 300 个不同 graphics frame 和 fence。结果仅限此受控低 overdraw workload/RTX5070；没有把逻辑池当 committed/resident，没有以此代替 CY GTX1050 门槛或 256K 扩展测试。No subjective visual acceptance / native manual input。M2（local/复杂 module/完整 parity/async production stats）未做，非 M1 范围。

**证据入口**：F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m1\M1-acceptance.json；实际日志、原始 CSV、readback JSON、PNG 均在 m1 目录，源文件 SHA256 manifest 比对实际主干与隔离构建源码一致。未覆盖 m0、未提交或推送。M1 Gate 到此停止。

## M2 2026-12-25 / BoomBac / master a286d4ad — 条件通过，停在 M2

### 实现 / Decision Log
- CPU 默认路径、schema v1、原 `vfx_particle.hlsl` 保持不变；M2 GPU 支持 local/world、point/box/sphere/circle/cone、volume/surface、实际固定步 typed 参数（7 target）、Component seed、非恒定 size curve/color gradient、stretched billboard/flipbook。Local 状态存局部，绘制位置/速度转换及 LossyScale 遵循 CPU；World 已出生位置冻结。Curve/gradient 用 8B/32B StructuredBuffer，保留 M1 world/constant/plain billboard 无扩展查询的 fast path。GPU 仍拒绝混合 backend、alpha/sort、mesh/trail、child/events、prewarm/seek（不进入 M3）。
- `VfxGpuTickPlan.h` 固定边界提交 typed parameter snapshot；未消费队列有界（256）。`VfxGpuRuntime` 按 scene/emitter/epoch 独立 native pool，真实 shader/asset snapshot revision、资源 pin 与故障后 restart epoch；Scene::Shutdown 主动释放，旧 callback 以 generation/weak token 丢弃。StopEmitting 仅在实际 completed alive=0 后 finished，不再用寿命估计。
- 生产低频 readback：每 60 个渲染帧/首次、drain 或 debug，计数 64B、per-view args 20B；真正 fence callback 更新，Update/Inspector 不逐帧 WaitGPU。公开 requested/scheduled/submitted/completed、staleness、alive/free/spawn/accepted/drop/death/invalid、view visible/args、逻辑 bytes、CPU upload/recording、asset/shader revisions、lifecycle event；physical resident/committed 与每 emitter GPU pass ms 不可靠归因，明确 null。专用 GPU timestamp fixture 另行验证 M1 性能。RenderGraph 保留 VFX/Simulate、ViewCull、indirect draw 标记。
- GUI/Automation 保持 canonical schema/template 一致，新增 gpu_fountain（原五 CPU 模板不变），GPU preview 仅当前时刻，不支持 seek。CPU-only authoring 可 validate/roundtrip GPU 元数据，未初始化 Graphics；GPU 实际分配仅 render owner。

### Surprises & Discoveries
- bare Application 不注册 RenderPipeline，首次 M2 lifecycle 在最后 Scene::Shutdown 测试处暴露 fixture owner 缺失；其余实际 native 生命周期断言已过。改用同 M1 native pipeline fixture 的 scoped production RenderPipeline registration，执行原 shutdown 断言后 PASS；未修改生产路径来掩盖测试。
- Planner fixture 首次字面换行排版错、后续 Bool parameter range 错设 [0,8]，均仅修正测试（原合同 [0,1]）；最终 95 checks PASS。VfxAuthoringSmoke 既有 shared automation source 缺 ComponentEditorHelpers.cpp，移入共用 target sources 解决 LNK2019，原失败日志保留。隔离 Copy-Item 保留 mtime 导致 MSBuild 可能漏重编，最终刷新隔离文件时间戳并实际重编 Engine/Editor 和显式 smoke targets，无源码内容变化。
- DX12 现有 engine 设备移除为终止诊断路径，未提供真实 live device recreation service；M2 实现 GPU runtime 逻辑失效/清池、seed 初始 tick/epoch 重建、显式 resume，并用健康设备实测；实际设备移除/重建 NOT_RUN。不可把逻辑恢复当硬件恢复。
- 原 CPU shader Git blob b967e26431c71d43bac83453515590ee16cc2431 未变。最终 45 个 modified/untracked source SHA256 主干与隔离副本一致；原 dirty 变更保留，未提交、未推送。

### Validation / Gate
| Gate / deliverable | 证据与结论 |
| --- | --- |
| 源码、ABI、RHI、DXC、Debug | 原 RHI 公共头检查 17 roots/19 headers/30 seams/0 error；DXC 14/14；同一 F 盘隔离 Debug preset 强制重编全目标 exit0，13 个显式 VFX tests exit0，最终 fixture 重编 exit0；未用 develop。ABI 80B/align16、20B args/align4、SM6.8 实测。 |
| 旧 CPU 包 roundtrip / GPU capability | CPU-only Authoring、RuntimeAutomation、Codec 787 checks、Simulation、RenderData、ABI、Planner 95 checks 全通过；official Debug package_player suite 437690b4...（静态 imports、8 files）及 VfxAuthoringSmoke --package-only source-free PASS；未运行 Player。原 CPU Native Render 17 captures、0 native errors/未分类 warning；codec 拒绝矩阵与 unknown SM 明确，不声称在另一块低 SM GPU 运行。 |
| 确定性 / completed tick | Native M2 lifecycle 实际 readback 通过，requested/scheduled/submitted/completed/stale epoch 断言、StopEmitting actual alive0/free16、固定 tick30 对照。M2 shape 六组 4096 粒子统计通过。 |
| 30/60/120 FPS / 双 view、相机变化 | M2 lifecycle 30/60/120 同 fixed tick30、粒子状态匹配；M2 Local rotation55°、非均匀 scale、curve+gradient+typed size+stretch CPU/GPU HDR IoU=1.000，ROI RGB MAE 3.9736e-8，118 pixels each；World frozen 与 flipbook 4 帧逐像素 PASS。M1 GPU edge 回归含双 view/resize 与 cam 差异；真实 RenderPipeline active+independent preview 4 views PASS，无重复 simulation；M2 扩展材质的每个 viewport/FOV/resize 组合未逐一复测，不能宣称全部实际 context 验收。 |
| Hot reload / scene unload | M2 native：asset capacity 16→256 新 epoch、旧 immutable snapshot、Component seed 不改 asset、显式/weak/真实 Scene::Shutdown active pool count/逻辑 bytes=0；真实 fence 与 stale callback 断言 PASS。物理 resident/committed 未量化；全 GPU streaming/Undo/Redo 的每种组合没有单独实测。 |
| M1 性能不退化 | 同 RTX5070/617.42 Debug DX12 1280×720 低 overdraw、48预热+300帧原始 fence timestamp；16K 同帧总 median/P95 0.040640/0.053728→0.040704/0.050592ms（+0.16%/−5.84%）；64K 0.089856/0.107584→0.088032/0.101792ms（−2.03%/−5.38%）。逻辑 bytes 完全一致 1,589,332/6,307,924；每帧 6 dispatch/1 indirect；GPU P0 1905–2010MHz/mem14001；native errors=0/unclassified warnings=0。指定 M1 benchmark 无有意义退化，不代表所有 M2 扩展模块性能。 |
| 编辑器与 API | 实际独立 Editor 生命周期 124 checks / 0 failures / complete / exit0，六模板 canonical validate、原 GUI drafts/Undo/Redo/保存真实 reload；CPU-only authoring 通过。GPU current-time preview API 支持，未声称人工视觉验收或所有扩展 GPU GUI 输入组合实测。 |
| 尚未满足/条件性缺口 | 每 emitter GPU pass ms、physical resident/committed 无现成可靠接口；实际 device removal 与 live device recreation 未运行且 engine 无恢复服务；扩展 GPU 材质全视图/streaming/Undo/redo 的组合覆盖不完整。M2 核心已实现，指定通过项均有真实证据，但不能把 M2 全部 deliverables 标为无条件 PASS。停止在 M2，等待下一步明确指令。 |

证据根目录：`F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m2\M2-acceptance.json`。源 SHA manifest `source-hashes-acceptance.json`；全量强制 Debug `logs/build-debug-forced.log`，显式 smokes `logs/build-vfx-smokes-forced.log`、最终 fixture `logs/build-fixtures-final.log`。M2 GPU 7 captures `runs/m2-native-first/capture`（32 已分类消息，0 native errors/0 未分类），M2 lifecycle `runs/m2-lifecycle-final/capture`（61 已分类、0 errors/0 未分类）；M1 GPU regression 26、CPU native 36、性能1416已分类且均0 errors/未分类。原始性能 CSV、Editor report及 package receipts 全在 m2；未覆盖 m0/m1。


### M2 补充验收（2026-12-25 / BoomBac；最终）

**文档 Gate 的准确边界**：M2 Deliverables 的四视图、Asset/Scene clone、Undo/Redo、streaming、hot reload、device removal 清理及从 seed/tick plan 重建、逐 emitter GPU pass ms 和 bytes+resident 均属于要求；只有 device recovery 明文“不承诺恢复全部历史”。该条不豁免真实设备移除；没有 per-emitter timing/resident 可用性豁免。实际缺省 unknown 是诚实输出，不是完成交付。

| 项目 | 补充实测 / 约束 |
| --- | --- |
| 四类 viewport + FOV/extent | 专用 `VfxGpuPipelineSmoke --m2-extended`，实际 local/stretched/非恒定曲线/typed GPU material，生产 RenderPipeline SceneView（含真实 GizmoPass）/GameView/独立 Preview/Capture 五 views、两个 owner。初始 24 dispatch（14 simulation +10 cull）/5 indirect；重复与 Camera 位置/FOV/192×96 渲染目标改动后均 10 cull-only dispatch/5 indirect、completed tick0/alive1 per owner，active 4/preview 2 view telemetry samples（包含新 target）。0 native errors。未在 camera-only 无 dispatch 的帧重新拉取位置数组；证明该帧仅只读 cull、无 simulation 写入，且实际 completed time/survival 不变。 |
| GPU asset Undo/Redo | 独立真实 Editor 134 checks/0 failures/complete/exit0。新增 GPU template asset、GUI draft 改 capacity/local/stretch/curve、Apply 单一 command、Undo/Redo 完整 typed canonical description、旧 immutable snapshot 未变；未把同步编辑期间每个旧 native command 的 fence 交叉状态作为已实测。Scene clone 已在生产 PlayMode 场景 fixture 实测；独立 asset clone 菜单/命令未单独复测。 |
| 显式 Manual streaming | 之前引擎安全 allowlist 实际拒绝 VfxComponent，不只是欠测试。审核 serialization、VfxAsset RuntimeRequired group references、BindAssetReference 与资源 revision、owner Reconcile/ReleaseEntry、GPU PrepareScene empty packets release 后，最小扩充 `SceneStreamingSystem.cpp` 文档 validate 与 `EntitySerializer.cpp` runtime components，仅允许显式 Manual VfxComponent（含 disabled 标记）；保留 inherited 默认 required-resident 及 Distance/bounds 和其他组件安全限制。既有 SceneStreamingSmoke 352 checks PASS；RTX5070 真 CPU/GPU Manual group load→release→reload PASS，依赖 pin 回落、fresh ECS identity、GPU epoch1→2、GPU fence 后 active pool count=0/logical bytes=0，CPU 不分配 GPU emitter pool。Distance VFX 不宣称支持。 |
| Native allocation charge（opt-in） | 复用既有 backend-neutral `QueryNativeResourceBackingInfo` 按 managed allocation ID 去重，明确 committed/placed bytes、覆盖完整与 sample frame；只在现有 debug/test `SetReadbackEnabled(true)` 低频或 buffer topology change 采样，默认路径不遍历。实际16容量 fast pool logical 1600B，6个 managed placed allocation 合计393216B（6×64KiB），dedicated committed=0；容量256 logical24640B，placed仍393216B。数值是 allocation charge，不是完整 heap capacity、不是 resident；每个 emitter 的 physical resident 仍 null，未用进程级 DXGI 数据冒充。 |
| 逐 emitter GPU pass ms | 精确阻塞：`RenderGraph.cpp:1351` 重名 profile block，`Profiler.cpp` name slot复用、elapsed历史值/rolling average；`IGPUTimer::GetElapsedMS(timerid)` 不携 frame/epoch/完成身份。DX12 内部 fence callback 真实，但公开接口不保留 sample identity，必须另做 tagged completion/query lifetime contract。当前 null 不满足该 deliverable；原 M1 专用 timestamp fixture 真实。 |
| Device removal / actual resident | `VfxGpuRuntime` 健康 device 逻辑 invalidation/restart epoch/rebuild from seed实测，真正 DX12 device removal/live recreation 未运行且 engine 缺底层恢复服务；physical residency 现接口只有 process segment usage/budget/reservation，无 per-resource residency，不能完成此 Gate；active logical pool 和 dependency pin 返回虽已证实，不冒称全部 physical VRAM 已无泄漏。 |

按五条正式 Gate 最终核对：①旧 CPU source-free package roundtrip 和 codec/capability matrix PASS（未实际在低 SM GPU 验证）；②completed tick query PASS；③30/60/120 与真实多视图/FOV/extent 不推进 simulation、completed tick/survival 稳定 PASS（无 camera-only raw position 新读回）；④真实 asset hot reload、Scene/Manual streaming unload、旧 epoch 隔离、实际 fence+逻辑池/依赖 pin 回落 PASS，**physical VRAM 无泄漏原文要求尚不能无条件验收**；⑤前轮同画质/硬件 M1 benchmark PASS，追加仅 opt-in allocation（默认无额外遍历）、Manual streaming及 fixture，未按要求重复完整性能测试。最终整体仍为 **条件通过**，不是所有 mandatory deliverables 无条件完成。

补充故障实证：第一次实际 SceneView 触发 D3D12 null shader，bare Application 不运行 EditorApp BillboardMaterials 注册；fixture 采用同一生产 billboard shader/icon 初始化后 SceneView 实际 GizmoPass 通过。Streaming 第一轮被原 allowlist 阻止；最小放开显式 Manual 后，fixture 直接 Update 未过 Transform phase 引发 _world_dirty 断言；修正 fixture 帧顺序后联合 native PASS。原失败日志保留。

最终证据根目录 `F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m2\M2-acceptance-final.json`；追加 source hash `source-hashes-m2-final.json`（47/47 一致）；GPU 视图与 streaming 联合 JSON `runs/m2-extended-streaming-final/capture/`（18 native frames，292 warnings/0 errors）；真实 allocation `runs/m2-allocation-lifecycle/capture/managed-allocation-receipts/`，Editor `editor-lifecycle-followup/receipt/report.json`；既有 CPU streaming `logs/scene-streaming-cpu-regression.stdout`；追加完整 Debug `logs/build-debug-m2-followup.log`、`logs/build-debug-m2-streaming.log`、专项 `logs/build-m2-streaming-targets.log` 和最终 fixture `logs/build-m2-streaming-fixture-final.log` 均 exit0。未提交、未推送、未进入 M3，等待用户明确指令。


2026-12-25：用户明确接受 M2 条件放行并授权 M3；M2 原始证据和未满足的 per-emitter frame/epoch/fence timing、physical residency/leak attribution、实际 DX12 device recreation、Asset Duplicate/交叉测试全部保留，不记作技术全 PASS。

### M3 详细验收（2026-12-25 / BoomBac RTX 5070 / DX12）

**实现边界与 Decision Log**

- 原 additive / unsorted 路径不改。仅 opt-in back_to_front 使用 view-local bitonic：16B/记录，capacity 向二次幂 padding，depth 降序和 64-bit serial 升序 tie；无效 slot sentinel。独立 sorted draw 不绑定 unsorted visible SRV。多 emitter/普通透明 mesh 不保证严格全局排序。64K 额外137 dispatch、排序0.182ms，按需求决定是否排序；M3 不提前做 radix 或 M4 优化。
- Mesh 和 billboard 复用同一个 simulation pool / view-cull；独立 renderer args 保留实际 submesh index_count/start_index/base_vertex，mesh args 不复制 simulation。GPU codec 支持 mesh GUID/submesh、alpha、back_to_front；schema_version=1，CPU 默认保持不变。 
- World-space wind opt-in response s^-1 默认0；按同一 fixed tick immutable WindFieldSnapshot 使用实际世界位置采样，CPU/GPU 一致，不叠加 cloud_speed_scale，birth partial dt 一致。选配只读碰撞采取 world plane、clamp + restitution，collision local 明确拒绝；box/terrain/exposure provider 留作未做扩展，不宣称支持。原 M1 uniform/default GPU kernel 和无风 CPU 路径继续使用。
- soft depth 沿既有 fragment 真实深度 fade；GPU premultiplied billboard 的可选 medium 变体复用 ApplyVolumetricFogPremultiplied，实际粒子深度只合成一次 T*Cpremul + alpha*L，必须提供真实 fog/atmosphere L/T 三个 SRV，否则明确拒绝，不绑定假资源。默认关闭，未做实际雾+M4 开启的完整画面验收。
- Stateless world-cell producer 是雪原型，不是天气系统：CPU double/负坐标 signed64 floor、完整 cell hi/lo 与 slot hash、fixed tick reduced phase、累计 double world wind + fall、按视图选择和距离 fade；bounded 每视图 4096 cells / 65536 particles，GPU 一次生成共用 quad renderer/args，0B persistent simulation pool、无 free-list/compaction。相对 anchor 仍用 float 渲染，巨大世界 camera 未验收。未做积雪、生产天气和美术验证。

**Surprises & Discoveries**

- 首次 sort 的反向画面 fixture 误把 Camera::LookTo 后的方向被 RecalculateMatrix(true) 的默认 quaternion 重新覆盖；保留 m3-native-first exit1 和原始数据，以明确 quaternion 和 forward 断言修复测试后 m3-native-second PASS，未改变生产算法来修图。
- 真实高覆盖 16K alpha unsort 的 draw 0.638624ms，低覆盖0.016704ms（约38倍）；排序开销对低覆盖更突出。2s 时钟采样 P0/P3/P5/P8 混合；GPU 未锁频，不能把单次 Debug absolute timing 当成 release 或硬件 fragment 计数。单 emitter/view raw fence-completed timestamp 不等于 M2 尚缺的生产 per-emitter attribution。
- 原 CPU shader blob b967e26431c71d43bac83453515590ee16cc2431 完全不变；主干与 F 盘构建快照最终57/57 source SHA256 一致。首次 snapshot robocopy exit1 表示有文件成功复制，最终 hash 证实完整匹配。没有覆盖 M0/M1/M2 证据，没有提交或推送。

**Validation / Gate**

| 实际项目 | 证据与结果 |
| --- | --- |
| 代码、ABI、Build | 真实 `cmake --build --preset build-debug` full exit0；13个显式 smoke target 和最终 fixture recompile exit0；不使用 develop。RHI 公共头检查17 roots/19 headers/30 seams/0 error；DXC 25/25 entries（world-cell CS 也通过）。ABI 80B/align16、20B args，SM6.8 native。 |
| CPU 回归 | Codec807 checks、Simulation（wind/plane analytical）、RenderData、RuntimeAutomation、Authoring、ABI、Planner95 全 PASS。原 CPU native VfxRenderSmoke 17 HDR captures：alpha/additive/premul、soft intersection/front/far/unavailable depth、flipbook、双 view、非等比旋转，0 native errors/0 unclassified，36 分类 warnings。 |
| 模式 A/B / 两视口 sort | M3 native 6 PNG，54分类消息、0 errors/0 unclassified。五粒子正视序列 serial 2,4,3,0,1；反视 0,1,3,2,4；同深度稳定 tie、3 padded sentinel、真实 alpha pixel oracle、unsort 无 sort dispatch 均 PASS。跨 emitter/普通透明 mesh 顺序限制明确。 |
| 同一 pool 多 renderer | 实际 mesh submesh1（三个 indices）+ billboard（六个 indices），一次共享 simulation、两个 indirect draw，CPU vs GPU HDR IoU=1 / ROI RGB MAE=0 /137非背景像素。 |
| 非可见仍模拟 / 选配 world module | 无 view 仍完成60 fixed ticks；constant wind+plane CPU/GPU position max error 1.192e-7m、velocity1.397e-9m/s；turbulent 3.073e-8m/1.192e-7m/s，同一静态 snapshot；关闭风基线误差0。未测跨 owner frame 动态风一致性。medium 缺 SRV 真实拒绝、native unchanged background PASS；有效真实 medium 画面 NOT_RUN。 |
| 双视口 world-cell 原型 | Native DX12 35分类消息/0 error、两个真实 HDR capture；1600/1600 slots，交集1248；anchor 重建位置误差2.384e-7m、累计风/fall shared slots1392，位置误差2.384e-7m、速度误差0；negative signed64 floor、长时钟 reduced phase 误差0、实际读回和 view fade PASS。large-world float 相机 NOT_RUN，持久 pool 0B，非天气美术验收。 |
| 实际 GPU compute vs overdraw | 9×180（每组48帧预热）原始 GPU timestamp，debug layer 开启、计时窗外 readback；4179分类消息/0 native errors/0 unclassified。16K低 coverage additive/alpha unsort/alpha sort total median 0.041952/0.040576/0.138656ms；sort 0.108640ms。16K高 0.658272/0.658240/0.788320ms；sort 0.108736ms，sorted draw 0.661312ms。64K低 0.089376/0.090816/0.300064ms；sort 0.182368ms。低覆盖排序主导；高覆盖 pixel draw 主导。普通 fast-path 6 dispatch/1 indirect、16K sorted 112 dispatch/64K 143，16B record/view。不是硬件 overdraw fragment count；量化估算 quad 全屏面积层数0.0594/8.56。 |
| M1/M2 native 回归 | 旧 GPU VfxGpuRenderSmoke 5 captures、47分类消息 / 0 errors；VfxGpuM2Smoke 7 captures、53分类消息 / 0 errors，local curve/gradient/stretch HDR IoU=1，ROI RGB MAE3.9736e-8（保持原结果）。未重复 M2 全生命周期组合、native device recreation，旧强制项缺口仍保留。 |

**M3 Gate**：M3 文档三项核心 Gate（模式 A/B、非可见模拟/排序限制和开销，双视口与无额外通用 pipeline 的 stateless snow 原型，区分实际 compute 与覆盖率瓶颈）均有实机证据，核心 PASS。明确不是完整天气、真实 medium 美术/Editor 手工交互、巨大世界相机、box/terrain、radix 或后续优化验收。保留用户放行的 M2 mandatory 技术缺口。M4/M5 未启动，等待用户明确指令。

证据入口：`F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m3\M3-acceptance.json`；源码 SHA manifest `source-hashes-acceptance.json`；完整 Debug 和 targets 日志 `logs/build-debug-final.log` / `logs/build-vfx-smokes.log`；M3 native `runs/m3-native-second/capture`；world-cell `runs/world-cell-first/capture`；性能 `runs/m3-perf-first/capture/perf-*-raw.csv` 和 summary 同名文件。性能工程笔记 `Doc/performance/2026/2026-12-25-gpu-vfx-m3.md`。原 dirty changes 全部保留，没有 git commit/push。

### M4 详细验收（2026-12-25 / BoomBac RTX5070 / driver617.42）

**Decision Log / 设计边界**

- 三种 threadgroup 64/128/256 共用同一 HLSL 函数体，单独 opt-in compute asset；各宽度真实 DXC NumThreads 验证与 CPU dispatch ceil 对齐，不假定 warp size。默认128不变。基于两轮22组真实 interleaved GPU 结果，64/256无跨负荷一致收益，不设默认。
- Opt-in sparse128 每 pool 加12B explicit DispatchIndirect args，不创建 implicit counter；Init/Finalize 从实际 alive 写 max(1,ceil(alive/128))，Update及ViewCull indirect，其他更新/spawn/compact 不增加 dispatch；UAV barrier、明确 StorageWrite→IndirectRead 与下一次写入状态、RDG资源声明保留。边界与双视口 correctness实机PASS，但 sparse/满池实际总时长差异不稳定（低占用并未获得预期显著收益），保留诊断候选，默认direct无额外参数buffer。
- PS candidate B 只允许 no-soft/no-flip/plain billboard、默认材质、无 medium/sort；原 sampleLOD0/alpha/blend/硬件depth 保持，省掉无效分支和 depth SRV。C 把每 draw 恒定的真实1×1 exposure query移动到VS nointerpolation，额外VS计算未取得稳定优势。恢复 M3 原 graphics shader GPU byte-identical，21 pass；B/C的6pass独立 `vfx_gpu_particle_benchmark.alasset`，仅显式benchmark选项+合格draw懒加载编译；不扩大面板。默认pixel0和原CPU shader完全不变，所有候选都不默认启用。
- 没有证据表明 AoS 带宽为瓶颈，未引入 SoA；未证明 queue overlap，不开启 async compute；按 scene/entity/emitter pool 与120帧 inactive view TTL保留，未大改合批/LRU；WBOIT 有近似合成及额外RT成本，未实现。优先控制真实粒子的屏幕覆盖，未经美术A/B不以降低视觉质量强行拟合时长。
- Vulkan 专项按用户已有明确暂停；当前主干没有可执行 Vulkan GPU backend。静态 ABI DrawIndexedArgs 20B/firstInstance0、DispatchArgs12B、Storage|Indirect 无 implicit counter、Compute storage write→DrawIndirect read 及 Compute→Vertex SRV，不依赖 multiDraw/特有 root 参数；实际VK同步 validation NOT_RUN，不恢复另一专项、不声称 Vulkan实机通过。

**Surprises & Discoveries**

- 首次真实 sparse零粒子初始化失败：direct free512，sparse free0，实际GpuInit已Dispatch且 native error 0。根因是旧 DX12 `ParseBindVariable` 只按size初判float vector，`LoadAdditionalShaderReflection` 读取顶层文本纠正uint4/int4；thin include入口缺少声明导致`SetInts`不写capacity。保持全局RHI/旧 shader artifact schema，不扩改其它shader：四个顶层声明/pragma一致，共享单一函数体，新增 `Test/CheckVfxGpuShaderEntryAbi.py` 严格一致性检验，真实稀疏复测通过。原失败目录、exe退出1及counter回读保留。这也解释为何静态 DXC PASS 不代表真实 runtime binding正确。
- B/C 在同原GPU graphics source内虽然默认不执行，但 eager编译会多6个pass；最终分离成独立lazy shader，默认素材完全回到M3 byte-identical，M1真实native消费报告47分类消息（第一轮combined 53），不在默认shader额外编译候选。两轮实际22组一致：高coverage简化PS指令仍几乎不降 draw，故这不是主要可优化瓶颈。真实RDG timestamp非硬件fragment/ROP counter，不能据此断言某一具体硬件单元。
- M4 不解决 M2 生产 per-emitter frame/epoch/fence timing、physical residency/leak attribution、真实 device recreation、asset duplicate/交叉组合缺口，原用户接受条件放行记录保持。M3真实有效medium美术、完整天气与大世界未测边界不变。

**Validation / Gate**

| 实际项目 | 证据与结果 |
| --- | --- |
| 完整 Debug / RHI / shader ABI | 只使用 `cmake --build --preset build-debug` 初始、首轮final、reflection修复、lazy分离最终完整构建均exit0，显式 smoke targets 链接通过。公共RHI17 roots/19 headers/30 seams/0 errors，ABI检查四entry同声明/15 shared kernels；最终实际runtime-profile cs_6_1 DXC60/60，分离pixel候选6/6。源SHA69/69一致，CPU shader Git blob b967e26431c71d43bac83453515590ee16cc2431 不变；默认GPU graphics SHA256 BE93746B0E863A8CD240B5BF1880C45175AA0AC9E3BAEA40B5F447563689E10C 与M3完全一致。 |
| 模拟与draw正确性 | Sparse两轮修正后实际0/1/129/dense512/death/reuse、初始化与多fixed tick、两视图真实args/80B state/HDR parity PASS，16 raw captures，最终124分类消息0 error。22组两轮共44组真实 GPU benchmark，48warm+180samples/组，same workload interleave round、按serial native state hash等价、计时窗外readback、真实GPU args，每轮10902分类消息/0 native errors/0 unclassified。 |
| Threadgroup性能 | 最终16K alpha total median 64/128/256=.042144/.041440/.042880ms，64K满池 .088544/.092096/.091040ms，64K capacity/4K alive .033344/.032000/.034688ms，无一致赢家；维持128。 |
| Sparse性能 | 最终64K/4K direct/indirect .030240/.030112ms，paired median ratio +0.89%；64K满池 .091328/.092608ms，paired -0.73%；首轮同样无稳定优势。虽然间接减少空组（4K alive只需32 group），launch/indirect/resource开销抵消，保留opt-in，默认不分配12B。 |
| PS高/低 coverage成本 | RTX5070 Debug真实 textured premul 16K，low A/B/C draw=.016832/.015872/.016064ms,total=.043360/.039712/.040352ms；high scalar draw=.641984/.641120/.641184ms,total=.665536/.664288/.663584ms；high actual bindless EV history draw=.642432/.641120/.641440ms,total=.666560/.665056/.664096ms（EV scalar fallback设为1证明真实EV采样）。B/C低paired total−5.63%/−5.14%，高真实EV−0.31%/−0.27%。高coverage draw仍.64ms，优先像素/覆盖率但当前候选无显著效益。不测release/hardware counters，不承诺锁频结果。 |
| HDR等价 | 最终3组 raw HDR A/B/C与A/A均PASS；low max≤1.1921e-7、high scalar≤2.9802e-7、high actual EV≤2.3842e-7，处于A/A误差量级。真实技术fixture图，不为雪美术/Editor人工验收。 |
| 原CPU与先前GPU路径 | 7 CPU/ABI/Planner通过(Codec807/Planner95/SM6.8)，旧CPU实际Native RenderSmoke 17 HDR captures，36分类(3cache miss/33 clear)/0 errors，alpha/additive/premul、soft depth/flipbook、双view保持。原 M1/M2/M3/world-cell实际回归全部通过；分离最终额外M1 47消息/5HDR、M3 54消息/6HDR、sparse124消息/16HDR 0 errors。最终18/18实际验收步骤exit0，首次反射失败留作独立证据。 |
| 可移植性 | DX12真实 validation PASS；主干没有可执行VK backend、专项继续暂停；静态usage/ABI/stage-access一致，VK sync validation NOT_RUN（Gate为可用时运行）。 |

**M4 Gate**：实际 RDG GPU timestamps 的优化前后对比和性能工程笔记齐全，重点测PS coverage，拒绝无意义收益默认接入；CPU画面行为不变；DX12 validation layer通过；Vulkan条件项当前不可用，明确保留待实际可用时硬件验收。**适用DX12 Gate PASS**，不意味着 Vulkan已验证或 M2技术缺口已修复。M5未启动，等待用户指令。

最终证据：`F:\AiluEngine\TestArtifacts\AiluEngine_GPU_VFX_ExecPlan\m4\M4-acceptance.json`，`source-hashes-acceptance.json`；两轮原始 perf CSV `runs/m4-perf-first/capture` / `runs/m4-perf-final/capture` 和 `paired-performance.json` / `paired-performance-final.json`；首次失败 `runs/m4-sparse-native-first/capture`，最终native `runs/m4-sparse-native-final/capture`；性能笔记 `Doc/performance/2026/2026-12-25-gpu-vfx-m4.md`。原dirty changes与M0–3证据保留，未提交、未推送。