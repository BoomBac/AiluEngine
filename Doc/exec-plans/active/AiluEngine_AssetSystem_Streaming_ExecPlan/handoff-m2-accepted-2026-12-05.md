# M2 已验收交接 — 2026-12-05

## Purpose

从已验收的 M2 checkpoint 恢复资产系统任务，避免把同日早先的暂停 WIP 交接当作当前状态。
本交接只整理已完成工作；不授权开始 M3。

## Scope / Non-goals

- M0、M1、M2 已通过；当前停止在 M2。M3 及以后未读取、未启动，等待用户新指令。
- 本轮代码、测试、架构文档已保存为本地提交，未推送；没有待完成的 M2 源码 WIP。
- 不在恢复上下文时顺手实现 worker prepare、pin/eviction、Scene Asset 分离或 Entity Streaming。
- 原 handoff-2026-12-05.md 保留暂停时的真实状态，仅作历史证据，不能用于判断当前实现。

## Architecture Constraints

- Catalog / AssetDatabase 是 owner-only 元数据权威；Registry current 是已注册资产唯一系统级当前版本强缓存。
- 已删除 Asset.h/.cpp 适配及旧平行 owning pools。不得重新引入 Asset 包装、URI 镜像缓存或 runtime owning registry。
- Handle 是非 owning 身份；Ref 是具体版本快照。当前 AssetRef 尚未实现未来的 RAII residency pin。
- Registry 内部 Ref<Object> 保留现有可变领域契约；默认 Resolve 返回 const，显式 mutable snapshot 不授予跨线程修改权限。
- Handler Load 返回候选，Save 返回字节；发布、authoring 文件写入及通知由明确入口负责。
- 所有首次加载、reload、Create/Import 发布均经 CommitCandidate；metadata-only 登记使用原子的 Catalog/Registry metadata batch。
- 通知在锁外；Load/reload/unregister 在通知期间排队，authoring 同步变更拒绝重入，调用者可用 SubmitTaskSync 显式排队。
- GPU backing 继续走现有 RHI fence retirement。CPU join、资源创建、上传提交及 GPU 完成不能混为一谈。

## Baseline

| 项目 | 当前值 |
| --- | --- |
| 分支 | codex/asset-system-streaming |
| 工作树 | C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine |
| M2 代码 checkpoint | b57273c21b6fe361ce78349e53e7e428d798e345 |
| M1 checkpoint | 7a6e663c |
| 原主 checkout | C:/Users/BoomBac/OneDrive/AiluEngine |
| 产物根 | F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/ |
| M2 证据根 | 上述产物根下 M2/ |

M2 提交包含194个文件的代码、测试和文档变化。原主 checkout 的无关 dirty changes 未覆盖、未并入。
本次交接整理可产生后续纯文档提交；b57273c2 始终指 M2 实现和验收 checkpoint，不要求恢复时 HEAD 恰好等于它。

### 本地环境，不能当生产改动提交

- CMakePresets.json 的名字重定向仍是 tracked dirty；CMakeUserPresets.json 仍为 untracked。
- binaryDir：F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/build。
- AiluBuildPath：同一任务根下 binaries；Player 根为 binaries/player。
- AiluHeadTool/bin junction → binaries/aht-source-layout。
- Plugins/BlenderLiveLink/bin junction → binaries/plugins/blender-live-link-bin。
- 两个 junction 的实际目标都在上述 F 盘任务根。不要改为共享输出，也不要删除源树中的正常 generated 文件。
- TEMP/TMP、fixtures、日志、缓存、截图均放 F 盘任务专属目录；不要污染正式工程、正式 DDC 或 C 盘临时目录。
- 普通沙箱下 git 可能误报 must be run in a work tree；该环境使用获准的扩展权限后 git status/diff 正常。

## Target Outcome

接手者能够定位可运行的 M2 代码、核对已通过证据及其限制，并按用户最新明确授权决定是否进入下一 milestone。
不需要为了恢复上下文重新执行整套 M2 测试。

## Relevant Files

先读本目录 README.md、progress.md、m2-validation.md，再读 Doc/architecture/index.md 及任务相关架构文档。

- 实际资产架构：Doc/architecture/asset-system.md、threading.md、runtime-lifecycle.md、rhi-dx12.md。
- 统一入口：Engine/Inc/Framework/Common/ResourceMgr.h、Engine/Src/Framework/Common/ResourceMgr.cpp。
- authoring/session：Engine/Inc/Assets/AssetEditor.h、Engine/Src/Assets/AssetEditor.cpp。
- 元数据/运行态：AssetDatabase、AssetRegistry、AssetRef、AssetCommon、AssetHandlers。
- 非资产 owner：RenderDefaults、EngineRuntime；mipmap shader 为 GraphicsContext 持有的非 owning typed handle。
- Editor 已迁 Browser/drag/preview/session/Undo/Inspector/Automation/Graph/Vfx/Widget；Blender Live Link 已迁新 authoring 入口。
- m2-interface-contract.md 是本轮接口约定，细节仍以当前源码为准；其中并发分工是历史记录。

## Milestones / Current Milestone

M0 PASS → M1 PASS → **M2 PASS / STOP**。M3–M8 均 USER HOLD。
下一阶段文件名为 m3-load-pipeline.md；只有用户明确授权 M3 后才读取它并制定该阶段的实现/验证安排。
后续阶段必须独立验收，当前阶段失败不能进入下一阶段。

## Progress

- 唯一 current ownership、owner/child group commit、增量 ObjectId 索引与锁外退役已完成。
- Catalog/Registry metadata-only group、受影响节点预分配及异常回滚已完成。
- 22个 handler 已迁候选/纯序列化；Engine AssetEditor 完成 Create/Save/Import/Move/Delete 和稳定 working session。
- 非资产默认资源、字体、Audio voice 等回归实际 owner；Editor/插件/测试消费者迁移完成。
- 最终源码/格式审查通过，正常 AHT 只产生 generated 宏行号变更，第三方源码未改。
- 当前没有 M2 blocker；停止边界不会因为交接整理而自动解除。

## Decision Log

- M2 LoadAsync/ImportAsync 仍在 owner queue 同步执行。这是现状，不是真正 worker prepare/integrate。
- 旧材质 local identity 的准备在 authoring 层；纯 handler Save 不再读取旧文件并原地修复输入快照。
- Atlas 在克隆和 child 准备前拒绝重复 Sprite 身份，失败不更改文件、Catalog 或旧 current。
- registered-asset CPU payload collector 不统计 RenderDefaults Font/生成默认资源；统计下降不能直接宣称内存优化。
- 只对具体任务做必要验证；不因恢复上下文、纯文档修改或本地提交再次启动全套构建。

## Surprises & Discoveries

- 原暂停记录中的“缺 AssetEditor.cpp、头/实现断层、未编译”已被 M2 完成记录取代。
- GENERATED_BODY 的行号由正常 AHT 更新；generated include 必须最后包含，不能手改生成结果。
- Debug STL 的 noexcept move 会分配 iterator proxy，最初 CRT 注入在进入 Registry 前终止进程。
  修复后的测试按大小排除这类分配，明确保留覆盖限制，没有删除失败断言。
- 编译/fixture/运行的早期失败保留在 F 盘；最终通过不会使先前整批失败记录变为通过。
- 不要在 Editor、AiluBuild 或其他任务自有 native 进程持有 DLL 时重建部署目标；曾发生部署 copy 失败。

## Validation

完整命令、失败过程及边界见 m2-validation.md。下列路径均相对 M2 证据根。

| 验证 | 结果 / 证据 |
| --- | --- |
| Debug、focused targets、正式 suite | PASS；build-m2-09-receipt.json、build-m2-tools-14-receipt.json |
| CPU/Registry/handler/migration 汇总 | PASS23个 runner checks；validation-final/summary.json |
| Registry / Registration / Persistence | PASS243 / PASS52 / PASS110；validation-final/runs/ 对应 stdout.log |
| 1k/10k 及失败注入 | 固定度数发布/移除操作计数通过；四模式拒绝89/39/13/70个分配点 |
| 无项目 CPU/GPU | logs/no-project-cpu-final.log、logs/no-project-gpu-owner-final.log 均0失败；最终GPU测试编译为 logs/build-lifecycle-16.log |
| 独立 SDK | 六条 native case PASS；sdk/run-20261205-135750-475/result.json |
| Editor cold/hot | 两次 exit0、script1/1、ERROR/FATAL0；editor-01/native/results.json |
| 插件环境恢复 | manifest_restored=true，无 backup 遗留；editor-01/environment-report.json |
| FinalBlit | 2组×3帧连续576×256 PNG，非空及代表帧检查通过；capture-analysis.json |
| Recipe | 236记录=224graphics+12compute，精确项目Shader URI命中；logs/recipe-final.log |
| strict package / Player | 133资产/513文件，静态及真实Player正常退出通过；strict-build-report-final.json、player-final/run-1/result.json |
| 闭包 | 133身份、6 children、startup、81 Shader源与variant布局同M1；closure-comparison-final.json |
| 最终汇总/源码 | final-native-acceptance.json（PASS、checkpoint、Engine SHA一致）、accepted-source-hashes.json |

正式 strict 包：
F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/M2/package-project/Build/Windows-x64/windows_development/。
对应正式 suite ID：5b64735ee6d42378aa31565d4b9f0e503352cc26b3a27e9e732bb9d1f1de3aa3。
主 Engine、Editor、tests、正式 suite、项目包、SDK 的 Engine DLL SHA 已核对相同。
源码证据是验收时内容快照；交接后新增文档不应被误当成生产代码漂移。

### 必要时的复验入口

默认完整构建仅使用 cmake --build --preset build-debug。
定向组可用 cmake --build --preset build-debug --target asset_system_m2_acceptance_targets AiluBuild PsoRecipeCacheSmoke。
正式 suite 用同一 preset 的 package_player target；不能拿旧 M1 二进制替代 M2 证据。

F 盘 M2 下保留 Run-M2Validation.ps1、RunEditorWithStagedPlugin.py 及日志/receipt。
复验先读脚本参数和已知限制，使用全新 F 目录；不要直接复用有结果的输出目录。
Editor wrapper 会临时隔离源 plugin manifest 并在 finally 精确恢复；运行期间不要并发操作该 manifest。

## Known Follow-ups

- 未实现 pin、自动 eviction、真正 worker prepare/integrate、Scene Asset 分离或 Entity Streaming。
- CRT 故障注入排除 sizeof(std::_Container_proxy) 大小的所有分配，包括同大小的其他分配；不是所有 OOM 路径的穷尽证明。
- FinalBlit 仅为每次3帧的 scoped 视觉证据，不是完整双主题/鼠标输入或长时间时序验收。
- 无性能结论；payload、进程内存、GPU logical/backing 与物理驻留不能混称。
- Player author-source isolation 未确认；8个桌面注入模块按路径/SHA逐项核对。
- strict 包有一个 optional PSO_RECIPE_VARIANT_SKIPPED，涉及非 Catalog 的 PreExposureDomainTransform recipe；
  strict Shader 闭包及实际 Player 通过。比M1净多一个 Project/PSO/recipes.bin 文件。
- 旧 runtime raw borrows 的后续治理保持在对应未来 milestone，不能借 M2 PASS 宣称未来能力已具备。

## Outcomes

M2 已完成、验收并在 b57273c2 保存本地 checkpoint，未推送。无待继续的 M2 实现。
交接文档和两种可复制提示词见 resume-prompts.md；整理提示词本身不授权执行其中的下一阶段操作。

## Resume Protocol

1. 先确认用户要“仅恢复上下文”还是“明确开始M3”；本轮默认保持 STOP。
2. 在上述独立工作树读取 AGENTS.md、本交接、README.md、progress.md、m2-validation.md。
3. 核对 git status/log，区分本地 preset 适配和新源码变更；保留已有改动，不 reset/checkout 覆盖。
4. 按需读取相关 architecture 和 owning source，不默认加载整个 Doc，也不全量重跑已通过测试。
5. 只有明确授权M3后才读取 m3-load-pipeline.md 并执行它；遵守新指令规定的阶段停止边界。
