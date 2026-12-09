# M6 — GPU Driven Terrain (Measurement-driven)

## Purpose / Scope

在 M1–M5 完整正确性闭环上减少大型地形 CPU Patch Selection/提交开销，复用旧 GPU quadtree/MinMax/LODMap 思路并纳入 Graph-only rendering。首先测量瓶颈；CPU 路径作为 correctness oracle 和 fallback。无可证明收益时，可以在完成性能报告、对照及相关回归后选择保留 CPU（不是跳过验收）。不改变 TerrainAsset、Authoring、MCP、Physics 的数据语义，不做虚拟纹理/流式大世界/第二 RHI 或通用 GPU driven 框架重构。

## Relevant Files

阅读 `AGENTS.md`、`Doc/architecture/{terrain,rendering,render-graph,rhi-dx12,threading}.md`、`.agents/skills/{ailu-performance-profiling,ailu-render-frame-validation}/SKILL.md`。当前 M2 CPU selector、Terrain renderer、`SceneRenderPreparation` / `RenderPassContext`、`DrawSubmission` / RG buffer access / existing indirect/append/counter RHI utilities。旧 `GpuTerrain.h/.cpp`, `gpu_terrain.hlsl`, `gpu_terrain_common.hlsli`, `terrain.hlsl`；确认实际 indirect dispatch/draw、HZB、per-view/frame buffers、resource barriers 支持。不得复制一套 legacy command pipeline。

## Implementation

### 1. Baseline first / go-no-go

构造可重复性能场景（固定 seed、1025² 与 2049²、单/多实例、close terrain high-detail、far terrain、多个 camera/shadow views、静止与移动 camera；记录分辨率、相机 path、shadow setting）。使用已有 profiling harness、Tracy/PIX/frame capture（按仓库 skill），分别记录 warm-up 与稳定区间（建议 warmup 120 frames，sample ≥300，≥3 runs；如实际 profiler 开销需调整，在报告中固定方法）。

记录 main/render CPU 时间、Terrain extraction/selection/record time、frame p50/p95、GPU pass timing、draw count、patch/triangle counts、CPU/GPU memory、upload bytes、indirect dispatch count、fence/wait，分辨瓶颈是否在 selector、draw recording、geometry fill 或 texture sampling。不得只比较 FPS；固定 LOD threshold 与等价质量。如果 CPU selector 耗时已在噪声内，先提出 go-no-go 决策：只有真实 workload 存在可量化瓶颈才推进 GPU selector。

建议进入 GPU 实现的初始条件（设计门槛，非已测结果）：典型 2049² 多 view 场景中 Terrain selection/record 的 p95 CPU ≥0.5ms 或占 render CPU ≥5%，且场景实际受 CPU 限制。如果不满足，记录各 fixture、profiling 证据、为何暂不值得实现，执行本阶段保留 CPU 路线的验收。不要为达到数字人为制造不合理 workload。阈值可根据现有基准分辨率和实际目标经 Decision Log 调整，不能改完结果再设门槛。

### 2. Shared patch contract / CPU reference

保留 M2 的 `TerrainPatch` cell origin / lod / edge mask / instance index 和 shader sampling；CPU 与 GPU backend 只替换 selection/indirect submission，不拆成两套 geometry/material systems。使用简单 selector mode enum（例如 CPU/GPU/Auto，复用现有 render settings/feature override），不是虚继承 selector hierarchy。运行时可切换并在同场景对照；unsupported device/capability、allocation failure、超预算 fallback 需显式可观察。CPU-only Query/Physics/Editor 不依赖 GPU。

GPU 侧参数来自实例数据和轴向 resolution/spacing/size/translation、view projection、frustum、LOD threshold、bounds/error data、capacity、patch resolution。删除 `kNodeWidth[6]` / `kNodeCount[6]` / `kCenterOffset` 等 demo 硬编码；不将 terrain 限制为正方形或以世界原点居中。GPU CPU ABI 使用现有 `ShaderInterop` 策略，类型布局显式、static_assert/反射验证；避免把大量 Terrain editor header include 到全局 ShaderInterop。

### 3. MinMax/error 数据与 GPU quadtree

优先复用 M2 CPU 已经构建的 immutable minmax/geometric error hierarchy 上传（M2/M3 需要 CPU correctness reference）。GPU minmax generation 仅在 profiling 证明确有 asset-update bottleneck 时实现，并保持 conservative bounds；不能用平均高度 mip 代替 min/max。GPU error metric 与 CPU 同定义或明确 conservative alternative，记录差异与视觉质量。非规则边界/最后 sample 不能漏；所有 dispatch 对实际 dimensions 做 bounds check。

推荐简单 level-by-level bounded compaction：

```text
Initialize root queue and counters for current terrain/view/frame
for level from coarsest to finest:
    Dispatch current node list with bounded count
    if ShouldSubdivide(node, view, conservative_error) and level > 0:
        append 4 children to next queue
    else:
        append node to leaves
    declare all UAV writes and counter/args reads in RG
    swap queues, use indirect dispatch when supported
Balance neighbor LOD (difference <= 1); build LOD map or equivalent adjacency
Generate patch records with edge masks, then cull per-view
Build indirect draw args from validated visible patch count
Geometry RG passes consume patch SRV and indirect args
```

- 复用已有 Append/Consume/counter API，显式 reset；不要让 `Consume` 数超过有效 node count（旧 Shader prototype 不能直接照搬）。容量用最细网格上限和 instance count 计算，计数器 atomic bounded append/overflow flag；dispatch count 与实际 capacity clamp 只是防 OOB，不允许 silent draw holes。预先按预算选择 fallback（最安全）；GPU runtime overflow 意味该 view/terrain 结果不完整，应使用保守覆盖或明确失效、下一帧 CPU fallback 并诊断，不可假装 ready。
- GPU 邻居平衡必须收敛、有界（最多 lod count 若算法满足保证，实际测试验证）。LODMap 建议以 finest patch cells 为单位，所有覆盖区域写入；uninitialized sentinel/edge 处理明确，写相交区域不得 race。邻居关系在 cull 前确定；geometry edge stitch 仍使用 M2 几何代码。禁止为了 GPU 简单而取消 seam。
- Patch 生成与 frustum cull per-view，使用 conservative node AABB（包含 translation 和真实高度范围），shadow view 有自己的视锥/投影/patch list。支持多 terrain 资产、多相机、不同 resolution。首版不必让全部资产合并成单 indirect draw；每 asset/material group 一次或少量 draw 即可，遵循 RHI indirect API/command signature，而非直接 DX12 call。
- HZB occlusion 为 M6 可选子步：只有独立测量有收益才启用。使用已有 reverse-Z、view-specific HZB 与保守 projection/mip policy，处理 near-plane crossing、offscreen、camera cut、动态修改、resize、history invalid 等情形。用 previous-frame HZB 时避免 false negative（显露区域/快速移动采用保守关闭或已有 temporal policy）；shadow 不借主相机 HZB。默认先关闭，用 frustum/LOD 对照通过再开启。HZB 不达标就不交付该子功能。

### 4. RenderGraph / RHI lifetime

所有工作以 RG pass 记录（命名可用 `TerrainPrepareNodes`, `TerrainSelectLod`, `TerrainBalance`, `TerrainBuildPatches`, `TerrainBuildIndirectArgs` 等实际需要的最少 pass，不强制每 level 单独图节点如果现有 RG 支持明确的局部 barrier）。Buffer/texture persistent vs transient 明确；读写不同 version/handles；UAV→SRV 与 UAV→INDIRECT_ARGUMENT、copy counter、graphics/compute queue synchronization 交由正确 RG/RHI API，不在 shader 外绕开 barrier。若 async compute 缺少正确的 ownership/sync，首版同 graphics queue，不默认引入跨 queue。

- `GpuTerrain` 如被复用，仅负责 GPU selection 的注册/record 或最小 implementation；与 M2 geometry pass 共享 context。清理确已 unused 的 prototype shader/asset/type 必须审计旧 asset/reflection references；保留兼容设置时给出 deprecated/unsupported 状态，不留半生效路径。
- 每 view/frame 独立 transient nodes/counters/patches/args 或明确安全复用（fence proof）；GPU resources/persistent minmax cache 与 asset revision 绑定；resource retirement 按现有 frame lifetime。不能用 global static buffer 被第二 view 覆盖第一 view。
- Indirect draw 不进行每帧 CPU readback / wait。Debug capture 或异步统计可读取 counters，标注 frame/view/latency；不能把过时 count 标为当前准确结果。性能对比关闭 debug readback 和额外 capture 开销。

### 5. Dirty updates / telemetry

在 M3 局部编辑后优化 height/weight GPU 更新：复用 existing texture subresource/region upload，实际格式对齐/row pitch 正确；若 active resource 仍在 GPU read，使用合法 synchronization / replacement。MinMax/error 更新涉及受影响 node ancestors 及 border（确保 coarser LOD bounds 不变窄漏峰）；仅在有完整 dirty chain 时增量，否则 full upload/rebuild。不能用 dirty hint 替代 revision 校验。实例 transform 不重传 source textures；权重修改不重建 collision，若实际 shape 不受影响可推进 applied revision（记录理由）。

暴露 CPU vs GPU selector、LOD histogram、patch count、overflow、fallback reason、upload bytes、dirty tiles、frame/view revision。通过已有 performance/memory/debug facility 输出，不新建统计框架；M4 `terrain.describe/validate` 可以读取已采集状态（不隐式 GPU stall）。

## Validation / Acceptance Criteria

### GPU 实现路线（满足进入条件时）

| ID | Case | Pass 条件 |
|---|---|---|
| M6-A1 | baseline | 固定场景/配置/相机、重复测量、CPU/GPU 时间与 patch counts/memory 记录齐全；真实瓶颈和 go/no-go 决策明确 |
| M6-A2 | CPU/GPU selection oracle | 相同输入/LOD metric 的 patch coverage、LOD 邻居与 edge mask 相同或保守差异有证明；用 fixed LOD / no-cull 强对照，GPU list 顺序可不同，不要求不必要的原始 buffer bytes 一致；无 hole、OOB、overlap、counter overflow |
| M6-A3 | visual correctness | 多 terrain、不同尺寸、相机移动/LOD 边、正交/透视、shadow offscreen、depth/picking、材质混合无回归；对照 M2 fixture 的真实 captures，图像与数值均验证；HZB 启用时额外验证快速相机/遮挡显露/resize，不出现 false occlusion |
| M6-A4 | edits/lifetime | 连续提交多个 asset revision、局部边界变更、frame-in-flight、scene switch/Play/Stop/禁用/卸载；同一 view 全部派生 ready 状态真实；debug layer/validation 无新增错误；无 CPU readback stall in hot path |
| M6-A5 | overflow/fallback | 小 capacity/unsupported API/invalid data 的可控测试；不会越界或 silent draw holes；fallback 可见且正确，CPU selector 无 regression |
| M6-A6 | measured benefit | 在 baseline 确定的 CPU-bound workload，terrain selector/record p95 CPU 建议改善≥20% 且≥0.2ms；frame p95 不恶化超测量波动（建议 5% guard）；GPU 时间和显存新增成本可解释。固定视觉质量对比；若收益不足默认保留 CPU，不夸大结果 |
| M6-A7 | final integration | Debug build、M2 geometry/physics、M4 MCP、M5 benchmark 关键回归；Player shader variants/indirect capabilities 正确；无额外 direct DX12 或 legacy path |

### 保留 CPU 路线（证据驱动）

仅当 A1 的充分测量显示不存在值得优化的瓶颈，或 GPU 实验虽正确但 A6 无净收益，才能在 progress 记录 CPU-retain。完成至少：M2 CPU oracle/raster+physics 关键回归、M5 final scene 运行验证、现有 CPU 路径资源/性能报告、明确 GPU bottleneck/成本与下一次触发条件；清理未启用的临时实验和 debug-only hack，默认生产路径稳定。任何 correctness failure（尤其 A2–A5）不能伪装成 GPU 优化已交付；若保留失败实现需明确标记 experimental 且不默认构建/启用，优先删除。记录 no-go 并确认不留新不稳定路径后，才允许以 CPU-retain 结项。

## Outcomes / Completion

输出对比报告（测量表、frame captures、配置、artifact path、CPU/GPU mode 决策），更新 `Doc/architecture/terrain.md`、rendering/graph 实际支持状态。最终审查全部阶段：Engine/Editor 边界、asset lifetime、query/physics 同源、Undo/recipe/Agent 工具、旧 prototype 处置与代码规模。记录 unsupported/follow-ups；README/progress 中各阶段 PASS 证据齐全，移入 completed。禁止将“理论 GPU 更快”写成实测结论。
