# Blender Live Link — 大场景性能与诊断 ExecPlan

> 状态：**M4 RESUMED（2026-12-14）**。用户明确要求继续；当前先集成 actual 指纹与每 End checkpoint，并补齐 Player ABI。最新状态见 progress。
> 本次收窄烘焙子阶段已交付有限二维recipe/逐通道路由、Standard Lit逐槽UV与有证明的输出共享，见m4-bake-scope.md；R8未做，完整M4门槛仍OPEN。
> 交接入口：[HANDOFF-M4-20261214.md](HANDOFF-M4-20261214.md)。M3 historical scoped PASS保留，M4及整体计划尚未完成。
> entity04 driver206及正常退出、CPU189通过；完整The Shed full04在CreateCommandList时再次#834失败，无End。新诊断边界Debug/STATE25/UPLOAD2696及原前缀2512回放通过，仍不证明OOM已解决。
> shed-receiver-full01已按用户停止：590bake/2360完整records/last2361，无End/source refs；原始FAIL/WinError10054保留并另记USER_STOPPED，不是新的自然故障。
> actual四流/拓扑摘要、每End checkpoint与strict durable reopen已应用并Debug构建：本次小场景冷暖各141项、10步增量、fresh durable reopen和代表近景26项通过；完整The Shed仍待完成。
> 旧schema2受控cohort（早于后续RHI/consumer修复）warm Apply降低90.942%，cold增加8.793%；新无SDK M3 cold guard FAIL保留。固定512材质表缺陷经GPU53和原失败前缀回归通过。
> 不追认旧M2总成本或完整The Shed成功。M0–M2用户放行原限制保留，真实运行、owned状态和恢复入口见`progress.md`。
> 执行入口：先读本文件、`progress.md`、当前 `mX-*.md`，以及其中列出的真实代码和现有架构文档。不要一次加载全部里程碑。

## Purpose

解决 Blender Link 在复杂场景 Full Sync 中的工作量膨胀、重复持久化和冗余更新问题，并使每次同步都可解释、可定位、可比较。用户报告 The Shed 首次/当前同步耗时 30–60 分钟，实际冷暖状态、运行版本、材质/资源数量、阶段占比尚未知。不要将该报告当作已复现基准。

## Scope

- 建立统一的 Blender / Transport / Engine Apply / Engine Maintenance 耗时与工作量报告，复用现有 runner；支持任意 `.blend`，包含 cold、warm、incremental 三类用例。
- 保持 2048px AUTO 默认和现有材质保真策略，减少 Blender 会话内重复材质分析、集合复制、非目标烘焙资源、重复纹理转换；优化 Engine 材质引用者查找。
- 将场景文档编辑与软件 TLAS/GPU Scene 失效语义分离，减少非几何修改的派生数据重建。
- 在 AssetSystem/AssetEditor 内实现安全的索引写入省略和有界批量持久化；接入 Live Link，而非在插件中绕过资产系统。
- 同一工程、同一来源的跨 Full Sync 资源复用，避免无变化资源的重新创建、持久化和烘焙（已有缓存应验证，不重复实现）。

## Non-goals

不降低默认质量；除用户2026-12-14明确授权的Standard Lit纹理UV缩放/偏移外，不改变shader表达能力、光照、UV语义、坐标转换、透明度或实例协议。
不引入新渲染器/全局GPU Scene架构，不将bpy/Cycles移到线程，不默认GPU Bake/BC压缩/多Blender进程，不全面重写AssetSystem/Registry/RHI。
不以禁用Residency、关闭渲染、无限队列/缓存换取数据；不强制迁移旧项目，不修改原blend，不以UI进度条代替完成。本次R8明确暂不做。

## Architecture Constraints

1. Blender RNA、depsgraph、operator、Cycles 仍由 Blender 主线程拥有；PNG worker 只处理复制后的普通字节。缓存不跨越不安全的 Blender RNA 生命周期，异常必须清理。
2. Engine 场景、AssetSystem Authoring/Registry 按现有 owner-thread、Main/Render 边界执行；GPU 资源由现有 RHI/FrameSlot/Fence 管理。禁止新增独立 GPU 线程、裸跨线程发布、同步等待所有 GPU 工作以伪造计时。
3. 保留 protocol v1、Begin/End、source GUID、实例批量、静态合并、失败需 resync 语义；新增诊断字段为可选，旧插件不能因诊断失效。
4. 保留资产 GUID/URI/类型、依赖、子资产、版本、Residency、编辑状态、磁盘文档/sidecar、通知和错误契约。不得通过直接写索引、直接修改 Registry 或将 durable 资源全部变成 transient 来优化。
5. Full Sync 可流式显示；禁止跨帧持有 EntityMutation 或数据库保存事务。失败不能将部分完成误报成功；不对未收到合法 End 的场景执行 prune-unseen。
6. 只改当前里程碑范围；无证据的优化保留 follow-up。沿用已有日志、Tracy、测试脚本，不创建并行的 profiler 或资源管理器。新增 C++ 命名遵循项目约定，160 列；Python 保留现有模块惯例，避免无关格式化。

## Baseline

来源：用户上传 `AiluEngine_Source(10).zip`（Engine/Editor，审阅于 2026-12-12）；插件/Add-on/测试脚本依据此前读取的 `BoomBac/AiluEngine` master，压缩包没有 Plugins、Tools、Test、Doc。执行前以本地 HEAD 与工作区为准，记录 commit、dirty diff、源码/安装 Add-on/二进制 hash，若实现已变化则更新本计划定位，不能按旧行号盲改。

已核实的机制（不是 The Shed 实测耗时）：

- `Engine/Src/Assets/AssetEditor.cpp:397–450` 已直接遍历 `_uri_to_guid` 用 RapidJSON 写索引，旧的全量复制/排序已消除；仍每次 `SaveCandidate`（1275 起，1351/1403）备份并写完整索引。`AssetSaveFiles::Remember`（972 起）备份已有文件。`AssetSystem::CommitCandidate`（2004 起）已经采用局部节点准备和发布，不重复重构。
- `Scene.h:106` MarkEdited → MarkDirty；`Scene.cpp:313` 同时标记 `_dirty` 与 `_tlas_dirty` 并标记文档；UpdateBounds（1835）检测有效 renderable 集合、mesh/submesh、bounds、transform version；UpdateGpuScene（2110）重建软件三角形/BLAS 数据及 entity/submesh ranges。LiveLinkSession::Apply 成功后无差别 MarkEdited。实际重建次数待测。
- `BeginEntityMutation`（Scene.cpp:413）等待合法渲染边界及 ECS；`EndEntityMutation`（658）合并修订，不是任意 ECS 回滚工具。不得直接套用跨帧事务。
- `material_bake.py` `_resolution` 默认 2048，CPU Cycles，多 Pass；已有 `_payloads`、四条目 atlas LRU、session evaluated info、常量通道裁剪和 PNG worker。`prepare_object_materials` 合并全量集合；`_export_materials` 对非目标槽创建同尺寸浮点目标；`material_sync.py` scalar 缓存含材质身份。现有 `sent_materials` 并不是所有资源跨 Full Sync 复用。
- `LiveLinkSession::Begin` 调 ResetSceneState 清 `_textures/_materials/_mesh_cache` 等；Mesh 有 exact geometry cache 和 existing component 相等路径；Material 更新扫描全部 `_entity_material_guids`。Texture 缓存键尚不完整；材质包同步加载纹理、复制源、CreateAndSave；FullSync Tick 默认 32ms，增量 4ms。
- 历史报告 `blender-sync-performance-regression.md` 曾出现小时级 bake、122 源材质→1620 bake identities；`wasp-material-fidelity.md` 为保真提高默认至 2048；`blender-bake-pipeline-performance.md` 的 CUDA 试验慢且严格材质比较失败。旧实验不能直接用作新版性能基线。

## Target Outcome

任意大场景运行可获得关联 run ID 的持久报告，即使失败/断开也能找出最后阶段和资源；能区分生产慢、队列背压、导入慢、渲染/Editor 维护慢。基准以相同输入、质量、构建配置、硬件、测量边界对照。每个优化以工作量计数和正确性作硬验收，实际 wall-time 收益另行报告，不承诺固定分钟数或倍数。无变化 warm sync 对验证可安全复用的资源不再重新 Bake/Decode/Save；局部修改仍准确更新。

## Relevant Files

- Blender: `Tools/Blender/ailu_live_link/{addon,object_sync,mesh_sync,material_sync,material_bake,connection,png_encoder,dirty_tracker,world_sync,identity,protocol}.py`。
- Plugin: `Plugins/BlenderLiveLink/{Inc,Src}/` 中 `BlenderLiveLinkPlugin`, `LiveLinkSession`, `LiveLinkServer`, `LiveLinkMeshCache`, protocol types。
- Asset: `Engine/{Inc,Src}/Assets/AssetEditor.*`, `AssetDatabase.*`, `AssetPersistence.*`, `AssetHandlers.*`, `TextureImporter.*`, `TextureArtifact.*`; `Engine/{Inc,Src}/Framework/Common/AssetSystem.*`；AssetRegistry、loader、Residency 对应实现。
- Scene: `Engine/{Inc,Src}/Scene/{Scene,TransformSystem}.*`, `Engine/Src/Render/Mesh.cpp`, `Engine/Src/Framework/Common/Application.cpp`、当前 GraphicsContext/RenderPipeline；`Editor/Src/Widgets/AssetBrowser.cpp`。
- Tests / docs（执行前核实当前路径）: `Test/BlenderLinkPerformance*.py`, `Test/AnalyzeBlenderLinkPerformance.py`, `Test/BlenderLinkValidation/runner.py`, `Test/BlenderMeshCacheSmoke.cpp`, `Test/BlenderPersistenceSmoke.*`, `Test/AssetPersistenceSmoke.cpp`, `Tools/Blender/tests/`, `.agents/skills/ailu-blender-link-validation/SKILL.md`, `.agents/skills/ailu-render-frame-validation/SKILL.md`, `Doc/architecture/{plugin-system,asset-system,rendering}.md` 及 active/completed 相关计划。

## Milestones / Milestone Overview

| ID | 文件 | 交付 | Gate |
|---|---|---|---|
| M0 | `m0-diagnostics-baseline.md` | 两端耗时、工作量、资源、背压与基准工具 | 有可解释的实际基准及失败报告，或明确 BLOCKED |
| M1 | `m1-redundant-work.md` | Blender 会话内冗余、Dummy、scalar、反向索引 | 保真回归通过，针对计数下降 |
| M2 | `m2-scene-invalidation.md` | 精确场景失效、可选 Tick 批处理 | 非几何编辑不重建软件结构，几何更新正确 |
| M3 | `m3-asset-persistence.md` | 无变索引省写、有界批量资产保存 | 次数下降、重启/失败恢复/依赖正确 |
| M4 | `m4-cross-sync-reuse.md` | 跨 Full Sync 有效资源复用、最终 benchmark | cold/warm/incremental 三类结果与局部修改正确 |

## Current Milestone

M4 — Cross-sync Reuse / RESUMED。已按用户要求继续；full04真实FAIL与receiver用户停止均保留。
consumer/cache及跨DLL工厂、诊断组件与前缀已有验证；本次actual摘要与小场景重开已闭环，完整native验收及内存诊断继续，参阅progress。

## 全局规则 / Validation

- 每个里程碑先读当前实际实现；核实已有测试、文档和架构变化。完成一项最小工作后用轻量测试；仅在里程碑 gate 进行一次整合构建（例如 `cmake --build --preset build-debug`，先核实 preset），失败后只做必要重编译；Python-only 修改不强制全 C++ 构建。GPU/native acceptance 不能由静态检查替代。
- 基准固定真实 Editor.exe、Blender 版本、安装/源码 Add-on、工程种子、渲染线程模式、画质/分辨率、资产存储与日志级别。记录 OS 文件缓存状态，不把新进程等同于冷磁盘。数据缺失记 unavailable，不填 0。
- 完整跑 The Shed 成本高：M0 建立全量 baseline；M1–M3 先用小 fixture 和同一录制流做定向验收，里程碑末优先复用上一阶段已通过的大场景数据并按变更边界做至少一次相关真实场景运行（M1 native、M2/M3 replay）；M4 做端到端最终验证。要量化收益时至少两次同条件试验并报告中位数/范围，不将单次探索视为稳定收益。
- source `.blend` 及外部依赖不得修改；使用隔离工程、实际路径、独占运行锁、唯一 run ID/port、owned PID、超时与恢复。保留日志、JSON、录制流、纹理依赖文件/hash、独立 binding oracle 和必要渲染帧；不得清理用户数据或无关进程。
- 不在当前里程碑 FAIL/INCONCLUSIVE/BLOCKED 时进入下一里程碑。若 The Shed/Windows/Blender/Editor 不可用，先完成可验证的部分，记录 blocker；不把未运行的验收标 PASS。
- 不能将嵌套累计时间相加或把不同进程的 monotonic 时间戳直接相减；同步日志只允许提供事实，不输出未经实测的提升百分比。

## Progress / Decision Log / Surprises & Discoveries

统一写入 `progress.md`。计划阶段决策：保持 2048 默认；诊断优先；将 Scene 安全边界从低风险 Python 优化中独立出来；先修索引再做 warm reuse。若实测发现某一优化没有收益或不可安全完成，记录证据并在当前 gate 明确处理，不默默跳过。

## Known Follow-ups

按数据决定：完整持久化 bake cache（跨 Blender 进程/重启）、异步解码和 owner publish、精细 Bake Identity 依赖分析、质量档位、GPU Bake、压缩/Artifact cache、GPU Scene 增量维护、UI 刷新合并、进一步 transport 批处理。它们不是本次必做。若 M0 证实其中某项为主瓶颈，先更新计划再单独实施。

## Outcomes

M0/M1/M2均由用户放行，原FAIL/完整验收OPEN不改为PASS。M3最新scoped验收记录为
`F:/AiluEngine/TestArtifacts/blp3-resume-20261213/m3-scoped-acceptance.json`；旧FAIL不覆盖。M4已按用户2026-12-14要求恢复，
actual强指纹及有界内存诊断已推进，最新状态见progress.md。最终完整场景尚未验收，计划未完成。

## Resume Protocol

每次启动/compact 后读 README + progress + 当前 milestone 文件，查看 HEAD/diff、最后一次 validation evidence 和 Next Step。仅修改当前里程碑；先恢复未完成测试而不是重复重构。每次结束更新进度、决策、发现、运行命令、证据路径、阻塞及下一条可执行动作。当前 gate 明确 PASS 后才切换 Current Milestone。保持历史记录追加，不覆盖失败证据。
