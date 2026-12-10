# Incremental Terrain Editing — 地形增量编辑重构

> 执行对象：AiluEngine。基于用户上传的 `AiluEngine_Source(1).zip` 静态源码快照（SHA-256: `252df5fb725203ecfdff78f036b0ebe359e883ef9439132bbcfdb286a4fa0bf7`）。路径均相对于 `AiluEngine/`。行号是该快照的定位线索，不是后续版本的硬约束。
> 状态：COMPLETED。M1–M6 已按顺序完成；实际实现和验证证据见同目录 `progress.md`。性能数据与前台/交互测试按用户明确要求豁免，不代表性能或手势验收通过。

## Purpose

修复 TerrainAssetEditor 的三类实际故障：拖动画刷时没有地形反馈；释放鼠标后主线程明显停顿；一笔或数笔之后出现预算不足，无法继续编辑。将编辑成本从主要随全地形面积、累计操作数增长，收敛到主要随实际笔划影响范围增长。保留 AI Authoring 的确定性操作、可审查 Recipe、原子发布和编辑器统一 Undo/Redo。

## Scope

- CPU 操作核、局部验证与脏区统计；真实的预算估算和可诊断错误。
- Recipe 的持久化与运行时表示、笔划分组、可控历史增长。
- 编辑器统一命令管理器的有界历史；普通笔划 Delta Undo；非局部操作的显式预算策略。
- TerrainRenderer 的稳定资源身份、局部纹理更新、LOD/包围盒维护、帧协议。
- 拖动期间私有 Working Data 与可撤销 GPU 预览、提交/取消状态机、输入遮挡与碰撞更新。

## Non-goals

不重写 AssetSystem、RenderGraph、RHI 或调度器；不引入新的图形队列/线程；不做 GPU 画刷、地形流式分页、虚拟纹理、GPU terrain 旧实现迁移、地形尺寸变更、植被/水体大规模联动。不得为画刷另造一套算法、独立 Undo 系统或通用编辑框架。除确实缺失的子矩形纹理复制接口外，不扩展 RHI 设计。暂不改变普通画刷的强度、距离采样、平滑数值、坐标及保护规则。

## Architecture Constraints

1. `TerrainAsset` 已发布对象保持不可变；`SetData` 一次成功后封存。正式修改只能走 AssetSystem Authoring 发布与既有 GUID / edit revision / snapshot revision / residency pin 约束。预览不得发布、保存、触发正式碰撞或改变 AI 查询的已发布数据。
2. Editor/Automation 共用确定性 TerrainOperation 核。外部输入仍需完整验证、预算与失败原子性；局部快速路径只接受已验证的 owner-thread 候选及有界操作，不允许以性能为理由跳过 protected mask 规则。
3. Undo 仍由 `EditorCommandManager` 管理。每笔画刷一条命令；取消/无变化/失败无命令；Undo/Redo 发布新 revision，不回退 revision，不直接修改已发布数据。不得悄悄绕过历史冲突。
4. Renderer 只消费不可变帧输入或独立持有的数据包，不访问 Editor 对象或可变 Working Data。资源引用、Upload staging、命令录制/提交必须符合 FrameSlot、Fence、RenderGraph、GpuCommandWorker 现有协议。单队列顺序不是 CPU 对象可立即复用的证明。
5. 资产文件仍可持久化/加载 baked 数据；Recipe base 只允许显式 rebase/checkpoint 改变。不得默默丢失生成历史、降低重放精度或因 Undo 淘汰而删除 Recipe。旧资产必须可读，写新格式；算法版本与文件格式版本分开。
6. 保留 CPU/AI 编辑在无渲染/headless 模式下运行；GPU 失败不得污染已发布 CPU 资产；状态必须区分 pending/ready/failed/stale 与 preview。
7. 小范围变更优先复用现有设施，禁止无需求的 helper/manager 泛滥。命名：变量 `snake_case`，成员 `_snake_case`，静态变量 `s` 前缀，常量 `kPascalCase`，类型/函数 PascalCase；约 160 列。只增加关键观测点，按里程碑独立编译与验收。

## Baseline — 具体问题与证据

### B1. 延迟反馈是控制流的必然结果
`Editor/Src/Editors/TerrainAssetEditor.cpp:689–767`：Begin 调用 session.Begin 并 push 第一个采样；Continue 仅根据距离采样（间隔 `max(0.1, radius*0.25)`）追加 `_stroke_operations`；Finish 才 `Apply` 和 `Commit`。没有实时 Working Data 更新，更没有 GPU 预览发布。UI 的 private stroke 语义与此一致。

### B2. 预算锁死来自 Undo 全快照 + Recipe 膨胀 + 无淘汰
`Editor/Src/Terrain/TerrainEditSession.cpp:45–55,146–208,359–394`：每次 Commit 按 before+after 完整 TerrainData 的逻辑字节计费，命令强持有两个 TerrainAsset 与 pin；64 MiB 上限（`TerrainAuthoring.h:10`）；析构才减预算。`Editor/Src/Automation/AutomationCommand.cpp:93–181` 成功 Execute 才清 Redo；预算检查先于该行为，Undo 只是移动命令。当前每个编辑 context 还各自创建 `TerrainHistoryBudget`（UI、Automation），不是项目统一预算。

默认 1025² R32F 高度（4,202,500 B）+1024² RGBA8 权重（4,194,304 B）=8,396,804 B ≈8.008 MiB；Recipe v1 base hex 至少再占约 16.016 MiB（不含 header、操作、Mask）。已有 Recipe 的单个快照约 24.024 MiB，两份约 48.048 MiB。初始无 Recipe 时第一笔约 32.032 MiB，第二笔累计请求约 80.08 MiB >64 MiB。共享快照仍可能被重复计费。2049²/2048² 的 base raw 约32.016 MiB、hex 约64.031 MiB，单 base 已超过32 MiB Recipe 上限。以上为无 Mask 的估算，不是实际峰值分配量。

### B3. 批处理热路径做了过多全量工作
`Engine/Src/Terrain/TerrainAuthoring.cpp:304–355,605–902`：Apply 对源数据全量校验、估算预算、复制候选；普通操作后全量校验和可能的保护检查；Smooth 每次迭代复制整张高度图；保护检查还扫描各保护 Mask 的全图并检查四个角顶点和所有通道。`TerrainEditSession.cpp:213–317`：Begin 反序列化完整 Recipe + 全量 hash + Working copy；Apply 计算多次 hash，复制 recipe，重新序列化、再做 Difference；Commit 再校验、构造对象，Command::Publish 又构造对象。对于 128 个普通 dab，默认高度图仅逐 dab 校验约1.34亿高度样本，权重约5.37亿通道读取，未含其他操作。具体 CPU 热点排序须以 Tracy 实测。

### B4. 多重预算有不同生命周期
`TerrainEditBudget` 单次 4096 operation、64 Mi 次访问、256 MiB working（现有 preflight 按 source≤1/4）；编辑器单 stroke 4096 dab；`TerrainEditSession::Apply` 将 `_max_operations` 同时当 Recipe 累计限制；`SerializeTerrainRecipe`/`DeserializeTerrainRecipe` 使用 v1 4096 和32 MiB限制。Smooth 访问估算按整图×2×iterations，即默认图约31个单次迭代 dab 就接近64 Mi 次访问。必须区分瞬时工作、单请求、持久化历史、Undo 四种预算。不能用统一调大解决。

### B5. Renderer 以快照对象为资源身份
`Engine/Src/Render/Terrain/TerrainRenderer.cpp:58–80,104–154,187–275,430–461`：`_assets` 按 ObjectId 缓存，每个新发布对象创建两张纹理、全量 BuildTerrainLod、SerializeTerrainPayload 后 hash，重新加载图层引用；有 `_completed` 旧版本 fallback。`SceneRenderPreparation.cpp` 按 ObjectId 全扫高度 bounds，并以 asset revision 影响 instance epoch。资源 retention 与 ready 语义不能丢；不能只把 key 改成 GUID 就开始原地写入。

### B6. 输入和碰撞是后续放大器
`Editor/Src/Widgets/RenderView.cpp:620–760`：CPU raycast 已发布 TerrainData 后，每采样异步 GPU Pick ID，单 pending gate，回调要求 pointer down/current generation；MouseUp 直接 Finish 并使旧回调无效，快速点击可能丢失首 dab，pending 末尾采样也可能丢失。遮挡判断有价值，不可直接删除。`Engine/Src/Physics/3D/TerrainPhysicsShape.cpp` 已有129²顶点的128 cell tile shape 复用，但每次重建候选仍复制/比较全部 tile、重建 compound；不应在每个预览 dab 重建。GPU pick/physics 真实耗时尚未测量。

## Target Outcome

- 拖动下一可见渲染帧（允许现有流水线固定延迟）即出现变化；松开鼠标只提交一次，无重新执行整条 stroke；Esc、切场景、切资产、进入 Play、capture lost 均清除未提交预览。
- 默认地形连续 200 笔，以及 2049² 地形同类回归，跨过旧累计 4096 dab 限制；正常笔划不因旧历史锁死。历史满时可解释地淘汰旧前缀，真正超限（例如巨大导入）仍有清晰的安全退出或用户授权路径。
- 64×64 高度块的 before/after 约32 KiB（不含元数据），历史开销随触达块而非整图；实际计量共享 Recipe 保留量、pin 生命周期。
- 高度编辑不上传权重；材质编辑不重算 LOD/碰撞；局部编辑常态不新建 GPU 纹理，不遍历整个地形做逐 dab 校验。新资源或缺失版本链允许明确的全量 fallback。
- 手工/AI 同参数同序列结果一致；保护 Mask、Save/Load、Undo/Redo、Recipe 回放、旧资产迁移、不同场景共享 GUID 的实例行为有明确测试。CPU/GPU 状态与 hash 真值不得混淆。

## Relevant Files

| Area | 入口文件 |
|---|---|
| CPU | `Engine/Inc/Terrain/TerrainAuthoring.h`, `Engine/Src/Terrain/TerrainAuthoring.cpp`, `Engine/Inc/Terrain/TerrainAsset.h`, `Engine/Src/Terrain/TerrainAsset.cpp` |
| Editor | `Editor/Inc/Terrain/TerrainEditSession.h`, `Editor/Src/Terrain/TerrainEditSession.cpp`, `Editor/Inc/Editors/TerrainAssetEditor.h`, `Editor/Src/Editors/TerrainAssetEditor.cpp`, `Editor/Src/Widgets/RenderView.cpp` |
| Commands / AI | `Editor/Inc/Automation/AutomationCommand.h`, `Editor/Src/Automation/AutomationCommand.cpp`, `Editor/Src/Automation/AutomationTerrainService.cpp`, `AutomationTerrainAnalysis.cpp` (同目录), `Editor/Inc/Automation/EditorTestHarness.h` |
| Storage | `Engine/Inc/Assets/TerrainAssetDocument.h`, `Engine/Src/Assets/TerrainAssetHandler.cpp`, `Engine/Inc/Assets/generated/TerrainAssetDocument.gen.*`, 既有 AssetStorage/Authoring native sidecar 保存流程 |
| Renderer | `Engine/Inc/Render/RenderingData.h`, `Engine/Src/Render/SceneRenderPreparation.{h,cpp}`, `Engine/Src/Render/Renderer.cpp`, `Engine/Inc/Render/Terrain/TerrainRenderer.h`, `Engine/Src/Render/Terrain/TerrainRenderer.cpp`, `Engine/Inc/Terrain/TerrainLod.h`, `Engine/Src/Terrain/TerrainLod.cpp`, `Engine/Res/Shaders/hlsl/terrain_native.hlsl` |
| GPU | `Engine/Inc/Render/Texture.h`, `CommandBuffer.h`, `GraphicsContext.h`, `GfxCommand.h` (同目录), `Engine/Src/RHI/DX12/D3DTexture.cpp`, 现有 Upload/CommandGroup/RenderGraph 设施 |
| Input / Physics | `Editor/Src/Widgets/RenderView.cpp`, `Engine/Src/Terrain/TerrainQuery.cpp`, `TerrainInstanceQuery.cpp`, `Engine/Src/Physics/3D/TerrainPhysicsShape.{h,cpp}`, `Physics3DWorld.cpp` |

## Milestones

| ID | 文件 | 交付与退出条件 |
|---|---|---|
| M1 | [m1-cpu-kernel-and-history-guard.md](m1-cpu-kernel-and-history-guard.md) | 定位预算错误、建立基线、局部操作核与有界历史入口；默认地形不再因第二笔历史超限锁死；此时仍可能有 Recipe v1 限制 |
| M2 | [m2-recipe-storage.md](m2-recipe-storage.md) | Recipe 与 baked 分离，旧格式可读、新格式可保存；分组 replay 与显式 checkpoint；消除累计4096 dab与 hex 膨胀 |
| M3 | [m3-delta-undo.md](m3-delta-undo.md) | 普通笔划 Delta Undo，项目级预算、冲突保护；200笔可编辑，历史有界 |
| M4 | [m4-renderer-incremental-update.md](m4-renderer-incremental-update.md) | 正式提交/Undo/Redo 增量 GPU 更新与 LOD；资源/帧安全，不等 GPU 同步 |
| M5 | [m5-live-brush-preview.md](m5-live-brush-preview.md) | 实时私有预览状态机，提交/取消无重算，双线程/版本安全 |
| M6 | [m6-input-and-collision.md](m6-input-and-collision.md) | 修复输入首尾/遮挡，碰撞消费 dirty tiles，性能和回归验收 |

## Global rules / Validation

- 进入每阶段先读取本 README、progress.md 与该阶段文件；只对当前范围实施。未通过当前 Gate 不得进入下一阶段。发现基线不同，先修正计划/记录差异再实现。
- 编译/测试命令以完整本地仓库现有构建与 `EditorTestHarness` 为准。上传包只有 Editor/Engine 源码，没有可确认的完整构建配置、现成测试目标及运行场景；不得虚构命令、测试通过或性能数据。缺测试目标时加最小可执行用例到现有 harness，而非另建大型框架。
- 每阶段至少完成一次受影响目标的完整编译与指定验证，避免每改一小块就全量编译。若编译/运行环境不可用，记为 BLOCKED，提供静态证据与待执行命令，不能标 PASSED。
- 性能统一在相同分辨率、场景、画刷参数、编译模式、帧流水线模式和硬件上对比，采集 p50/p95/max、计数器与 Trace；不以固定硬件无关的毫秒值冒充通过。M6 给出初始预算目标。
- 保存、加载、依赖、保护、资产外部修改和并发生命周期属于硬正确性要求，不能为了性能降级为仅警告。遇设计冲突，明确记录替代方案及影响。

## Current Milestone / Progress / Decision Log / Surprises & Discoveries

统一维护在 [progress.md](progress.md)。M1–M6 的实现决策、发现、各阶段 Gate 与验证结果均记录在该文件；当前计划已归档。

## Known Follow-ups

GPU 画刷、超大地图虚拟纹理/分页、异步长时 AI replay 任务、Recipe 历史跨 checkpoint 可视化、自动化批量 edit 的更细粒度内存管理、真正的时间驱动连续雕刻（目前保持距离采样）、BVH 化 CPU 遮挡查询。均不纳入本次必须实现范围。若发现实际 GPU 更新接口、Save sidecar 生命周期或 Editor command 混合依赖无法满足方案，记录阻塞并先解决最小必要前置。

## Outcomes

M1–M6 的源码、测试与迁移验证已完成。性能数据/Tracy 与前台交互由用户豁免，未伪报为已采集或已验收；逐项结果和复现证据位于 `progress.md`。

## Resume Protocol

每次恢复：读 README + progress + 当前 mX；检查 git diff/status 和上次验证记录；确认当前分支/工作树、当前源码与里程碑依赖；从 Next Step 继续。只在当前 Gate 完整通过后更新 progress 将当前 milestone 标为 PASSED，记录证据及提交 ID，再推进下一阶段。长任务每完成一个可验证子步骤就更新 progress，不把进度只留在对话中。若上下文压缩，文件为权威工作记录。
