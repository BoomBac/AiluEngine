# Blender 单位 UV 路由识别

## Purpose / Scope / Non-goals
落实 Analyzer 审核后的第一版：Full AUTO 对匹配实际导出 UV 的显式 UV、单位 Mapping 保留直传。
仅复用现有材质/物体路由、snapshot 和机会判断；不实现二维图、Normal Strength、非单位 UV、Partial Bake，不改变 Preview 或显式 BAKE/DIRECT 策略。

## Architecture Constraints
Blender 主线程读取 evaluated UV 元数据；无 GUID、节点或源 UV 写入。物体相关结论不能进入仅材质索引缓存。
共享保守判断必须覆盖 active/render UV、实例/对象坐标、Mapping 链接/默认值、图片类型/可用性、projection/sampler。
其他通道阻塞、atlas 联动及原 identity 分区保持生效。保留用户 dirty changes，测试产物仅写 F 盘。

## Baseline / Target Outcome
已有 Analyzer M0–M3 PASS，The Shed Full 1257 required identities；单位 Mapping 反事实保守下界174。
目标是使实际生产路由落实同一条件，分析反映真实路由；以实际新报告确认身份减少，绝不换算耗时。
当前 checkout 大量预存 staged/unstaged 修改；未作 reset 或全仓格式化。

## Relevant Files
`Tools/Blender/ailu_live_link/{material_sync,material_bake,analysis,analysis_opportunities}.py`；
`Test/BlenderLinkValidation/identity_uv_routing.py`、既有 Analyzer 与 Sync mode fixtures；
`Doc/architecture/plugin-system.md`、`Doc/performance/2026/2026-12-13-blender-identity-uv-routing.md`。

## Milestones / Current Milestone
单一 M1：共享识别、生产与分析接入、原生正反例及缓存/只读回归、The Shed 分析对照、一次 Debug 构建和文档。
Acceptance：只在已确认兼容条件下放行；共享材质在不同 UV 对象上独立判定；显式策略/其他阻塞/atlas 不误放行；新报告与生产一致、源依赖未变。
当前：M1 PASS，第一版完成。

## Progress
- [x] 复核当前生产源码、完成计划、报告、架构和 validation skill。
- [x] 共享坐标判断与 context-safe 路由。
- [x] 原生回归与 The Shed 新报告。
- [x] build-debug、diff 检查、架构/性能笔记；完成后归档本计划。

## Decision Log
- 2026-12-13：用户“先处理一版”按上一轮第一阶段执行；先消除已证明的坐标判断过粗，后续算法不扩展。
- 任务范围集中，使用单文件 ExecPlan。仓库 `Doc/exec-plans/TEMPLATE.md` 当前不存在，按 AGENTS 必需字段建立。
- 物体相关缓存键为 active/render UV 名称及 independent-atlas 状态；源级调用单独 None 域，不按首个物体覆盖材质缓存。
- source-only 诊断保留；binding 保存实际首因/图原因/UV 上下文。所有引用同一上下文时详情使用对应诊断，多上下文保留源级 potential 证据。
- 识别进一步要求 active==render 且无 independent atlas；与 prepared_mesh 共享 UsesIndependentAtlas，避免另一槽的空间材质或显式 BAKE 改变传输 UV。

## Surprises & Discoveries
- 常规 git status 会读取无权限的 DirectXTex 子模块；使用 `--ignore-submodules=all` 检查本任务文件，未修改子模块。
- UV geometry 编辑可从 Bake 切为 Direct；dirty_tracker 需保留 source-only 保守依赖以重新发布新引用的 Direct 材质，避免只重发 mesh。
- 材质UV→Object或显式BAKE等修改也可能改变UV布局；复用observed material signature的mode/spatial事实，仅布局/override变化补发geometry。
- 原生首轮和Shed首轮FAIL为误删os导入，恢复后重测；第二轮原生FAIL揭示VECTOR Mapping没有Location socket，按无平移语义读取，未知其他输入保守处理。
- 新的最终传输UV条件保留jacaranda_tree_leaves_a/b两个空间身份，实际减少172而非旧反事实174；原证据不覆盖或改写。

## Validation
- `analyzer-regression` PASS：M0 37 原生用例、M1 snapshot/identity/bounds/read-only/异常恢复全矩阵通过（297材质/307bindings/27identities）。
- `sync-modes-python` PASS：现有模式契约26项；错误调用需要host的native actor未进入测试即缺参数退出，保留 `sync-modes/blender.log`，随后改用正确纯Python入口，没有将该失败记为通过。
- `native-r3` PASS：25 cases/202 checks；实际材质payload、mesh UV、缓存双顺序、独立atlas反例、geometry/material-only双向dirty调度及只读恢复。
- `m3-native-r2` PASS：24场景/222 checks；预期按生产已支持UV更新，另保留非UV双blocker组合。r1旧group/reroute预期未更新导致失败，修正测试契约后PASS，失败保留。
- `the-shed-r2` PASS：1257→1085 required identities，减少172；bake bindings1275→1085；源和418依赖哈希一致，无bake/Sync。
- `build-debug.log` PASS（一次）；UI仅将source-only详情改为potential reason，未改变控件/主题几何，未运行本版GPU视觉验收。
- 安装包 `Tools/Blender/dist/ailu_live_link.zip` 重建且21个文件逐项与当前源码匹配；原包备份于F目录`addon-before.zip`。
- 最终 `comparison.md/json` 和 `final-receipt.json` 核对最终addon源码与native-r3、Shed报告和安装包哈希一致。
产物目录 `F:/AiluEngine/TestArtifacts/BlenderIdentityUvRouting_20261213/`。
先原生小 fixture，再一份 The Shed 只读报告，最后一次 `cmake --build --preset build-debug`；不运行 The Shed Full Sync。

## Known Follow-ups
具体 ColorRamp/Multiply 模式、Normal Strength 接线、非单位 UV 和 Partial Bake 仍需后续任务。

## Outcomes
第一版M1 PASS：修正坐标判断过粗，生产与分析共享事实；缓存与增量同步覆盖UV上下文/atlas切换。The Shed实际规划减少172 identities（13.68%），
78个源材质完全解除、另1个部分解除；不声明实际bake/pass或耗时收益。Preview/显式策略与后续算法范围保持。代码未提交。
性能笔记：`Doc/performance/2026/2026-12-13-blender-identity-uv-routing.md`。

## Resume Protocol
已完成，归档后恢复先读本文件与final-receipt；复用已通过证据，不重跑无关矩阵。不自动实施下一阶段图转换；用户继续时另定范围。
