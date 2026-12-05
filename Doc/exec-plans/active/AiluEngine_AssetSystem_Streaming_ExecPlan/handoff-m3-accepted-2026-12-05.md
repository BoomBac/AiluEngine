# M3 已验收交接 — 2026-12-05

## Purpose

从已验收的 M3 代码 checkpoint 恢复 Asset System Streaming，提供实现事实、证据身份、保留限制及新会话入口。
本次只整理交接和提示词，不解除当前停止边界，不读取或开始 M4 内容。

## Scope / Non-goals

- M0–M3 已验收；当前 **M3 PASS / STOP**。M4 及以后仍 USER HOLD。
- M3 实现和验收已完成，无待续接的 M3 源码 WIP。新会话只有收到用户明确 M4 授权后才能推进。
- 本文和 resume-prompts.md 中的未来提示词是交接资料，不是当前会话的执行指令。
- 不为整理交接重新构建、重跑 native、修改生产源码、推送或实现 residency/eviction。
- 同日旧 handoff-2026-12-05.md 是暂停 WIP 历史；handoff-m2-accepted-2026-12-05.md 是 M2 历史交接，均不能替代本次 M3 状态。

## Architecture Constraints

- Catalog / AssetDatabase 是 owner-only 元数据权威；Registry `_current` 是已注册资产唯一系统级当前版本强缓存。
- ResourceMgr 拥有一个具体 AssetLoader，统一首次/同步/异步/reload/reimport；canonical owner GUID 合并 URI、alias 和 child 请求。
- 保持 M2 metadata/commit/serialization/GUID/alias 契约；不重新引入 Asset 包装、平行 owning pool、URI 镜像缓存或新全局服务。
- Handle 是非 owning 身份；Ref 是具体版本快照。当前 AssetRef **尚无 RAII residency pin，尚无自动 eviction**。
- owner/main 负责 Catalog、Required 调度、运行时/GPU integrate、M2 group commit 和锁外通知。
- 现有 TaskGroup / Core::ThreadPool worker 持有不可变 record/path/document/prepared 快照，实际 IO/decode/hydrate 后返回完成队列；
  不递归阻塞 Load、不修改 Registry/Scene/Editor、不创建 GPU 资源。JobSystem worker 和 render submission 不是此 IO pool。
- request id、flight generation、mount epoch、slot generation、requested revision、published revision 不可混用。
- CPU render-reader join、资源创建、上传提交、GPU fence 完成分别处理；仅 GPU-usable 后发布，不增加每资产全设备 WaitForGpu。
- 精确 Ref 依赖快照和待发布 candidate 是请求状态，不是另一个 current cache，也不是 pin。

## Baseline

| 项目 | 已核对值 |
| --- | --- |
| 工作树 | C:/Users/BoomBac/.codex/worktrees/asset-system-streaming/AiluEngine |
| 分支 | codex/asset-system-streaming |
| M3 已验收代码 checkpoint | 31b5ffaaba47fe9dbbdd21c5cf2f3d994a05842e |
| M3 验收记录文档提交 | e67b4185fb9fd3aff812eb38e2836144402bac23 |
| M2 已验收代码 checkpoint | b57273c21b6fe361ce78349e53e7e428d798e345 |
| M3 恢复起点 | 3fef24856971d79d339dc25f08f64a39ee2b1788，M2 后纯文档提交 |
| 原主 checkout | C:/Users/BoomBac/OneDrive/AiluEngine，无关 dirty changes 未并入或覆盖 |
| M3 证据根 | F:/AiluEngine/TestArtifacts/AssetSystemStreaming_M3_20261205_01/ |
| 构建/二进制根 | F:/AiluEngine/TestArtifacts/AssetSystemStreaming_20261204_01/ 下 build、binaries |

31b5ffaa 是代码/测试/架构与验收 checkpoint；e67b4185 仅补记代码 SHA 和停止边界，允许本交接之后继续有纯文档提交。
不能只要求 HEAD 等于 checkpoint；应确认其祖先关系及后续源码差异，不 reset/checkout 覆盖已有改动。

### 本地隔离环境

本次整理前 git status 仅：tracked dirty CMakePresets.json、untracked CMakeUserPresets.json，均保留、不提交。
AiluHeadTool/bin junction 指向上述 F 根的 binaries/aht-source-layout；Plugins/BlenderLiveLink/bin 指向 binaries/plugins/blender-live-link-bin。
这些是环境适配，不是生产修改；不要改回共享输出，不要手改 generated 文件。
所有新测试、fixtures、TEMP/TMP、DDC/缓存、日志、截图均放 F:/AiluEngine/TestArtifacts/ 下新的任务目录。
普通沙箱下此 worktree 的 git 可能误报 must be run in a work tree；获准扩展权限下 status/diff 正常。

## Target Outcome

接手者能区分已实现 M3 与未来目标，核对源码/二进制/证据身份后，按用户是否实际发送 M4 授权决定下一步。
不为恢复上下文默认重跑 M3；新代码不能借用旧 M3 通过记录作为新阶段验收。

## Relevant Files

先读 AGENTS.md、README.md、progress.md、m3-validation.md、m3-interface-contract.md；需要核对 AC 时读 m3-load-pipeline.md。
再读 Doc/architecture/index.md 指向的 asset-system.md、threading.md、runtime-lifecycle.md、rhi-dx12.md 等实际相关文档与 owning source。

- Engine/Inc/Assets/AssetLoader.h、Engine/Src/Assets/AssetLoader.cpp：single-flight、worker dispatch、依赖、预算、cancel/完成/发布。
- Engine/Inc/Framework/Common/ResourceMgr.h、Engine/Src/Framework/Common/ResourceMgr.cpp：runtime 入口、稳定点、M2 commit、生命周期。
- AssetCommon、AssetHandlers、AssetDocumentHelpers、AssetReferences：prepared 输入、22 handler、typed dependency 与 origin。
- AssetRegistry / AssetDatabase / AssetStorage / AssetRef：当前身份、revision、current、mount/DDC 与引用语义。
- GpuResource::CreationFence、既有 GraphicsContext/DX12：提交 fence/readiness；没有新 GPU scheduler。
- AssetEditor：现有 authoring 入口；BuildAssetGraph 的 Widget/effective Skeleton closure；Basic UI 先获取已准备快照。
- Test/AssetLoadPipelineSmoke.cpp、AssetRegistrySmoke、AssetReferencesSmoke、EngineRuntimeBaseSmoke 及保留的注册/持久化回归。

## Milestones / Current Milestone

M0 PASS → M1 PASS → M2 PASS → **M3 PASS / STOP**。M4–M8 未获本次执行授权。
下一阶段文件名仅定位为 m4-residency-eviction.md，本次未读取其内容。
只有用户在新会话实际发送明确 M4 授权后，才读取当前 M4 文档并确认该阶段范围、顺序和独立 AC；M4 未通过不能进入 M5。

## Progress

- M3 已落地真正 Mesh/Texture worker IO/native decode/DDC 或 cooked artifact hydration；22 handler 消费 prepared document 和已解析依赖。
- RequestLoad/Load/LoadAsync、reload 共享 owner coordinator；取消/删除/重挂载/shutdown 对迟到 completion 的发布权限有校验和测试。
- Required 叶节点先 ready；共享依赖去重，循环/缺失给结构化 origin 错误；OnDemand/build-only 不因计划被误加载。
- Ready publication 等待既有 GPU usable readiness；reload 保留 last-known-good 和 published revision 契约。
- 冷启动 Prefab 实际类型、readonly URI metadata discovery、已有 Material/Sprite/embedded Texture fallback 兼容修复已通过。
- 最终 source/architecture/diff 审查通过；第三方源码未改；正常 AHT 只更新 AssetCommon generated 行号宏。

## Decision Log

- 默认 concurrency8、integrate count8、soft time1ms；不可抢占单件工作超限可见，不宣称所有工作都移出 owner。
- Shader/Scene/Widget 构造、选定 AnimationClip/skeleton remap/artifact store、未注册 embedded external Texture fallback 仍在 owner。
- loader 的 BuildEmbeddedMaterialCandidates 显式 dependencies_prepared=true，即使依赖 span 为空也不得递归 Load；authoring 默认 false 保留既有 owner Load。
- valid Required 默认必须成功；仅已有业务 fallback 可保留未解析 GUID 并诊断，不能任意改成 Optional 或弱化原始断言。
- runtime LoadAsync 有 worker prepare；authoring AssetEditor::ImportAsync 仍是 owner queue 同步 Import，不能混称。

## Surprises & Discoveries

- mount 替换 DDC 前需 drain worker；通知内 reload/cancel 的 Registry 变更必须推迟到稳定 owner 边界。
- Texture Apply 仅入队；只看 CPU decode/提交不能证明 Material 首次 draw 快照可用。
- Scene PrefabInstances 必须使用实际 PrefabAssetDocument 类型；新增真实反射断言需要测试 host 的 LogMgr/Allocator 前置。
- strict Player 晚加载搜狗模块触发了原始 module guard；精确路径/SHA 记录后复验，未关闭 guard。
- 曾有 Script package rename system5，串行同二进制复验通过；未确认原锁持有者，不能抹掉原失败或臆断根因。

## Validation

以下路径相对 M3 证据根；完整失败历史和分层说明见 m3-validation.md。

| 层级 / 检查 | 已验收结果 / 证据 |
| --- | --- |
| 汇总 / 最终身份复核 | final-native-acceptance.json：PASS、代码 checkpoint、2143 sealed source/binaries/inputs/schemas 最后复核无漂移 |
| Debug / 官方 suite | build-m3-09-receipt.json 全 Debug/focused/AiluBuild/PSO/package_player PASS；build-m3-11-receipt.json 仅测试前置修复 |
| 自动化 | validation-11/summary.json：24/24、source/binary drift=false；sealed-inputs.json 固定输入与实际 exe/DLL SHA |
| single-flight / 依赖 / 生命周期 | AssetLoadPipelineSmoke stdout：1000 URI/GUID/alias/child=1 prepare/1 integrate/1 commit；最终1235 checks；有界 worker、cold chain/shared、cycle/self/missing、软边、cancel/reload/delete/mount/shutdown |
| 原有回归 | Registry258；原 Registration52/Persistence110 未弱化；script/cook/Widget/migration/offscreen telemetry 通过 |
| CPU-only runtime | no-project-cpu-11-receipt.json exit0；真实 EngineRuntime/JobSystem handoff、shutdown/restart |
| 实际 worker / GPU usable | gpu-09/run-18043322104700/asset-load-gpu.json：decode2/hydrate2、8396256 bytes、worker!=owner、首个 Load native/draw usable、旧 Ref/revision 通过 |
| GPU debug layer | gpu-09-debug.json：completed/GBV=true、errors0、warnings35、frames0；不是渲染帧证据 |
| 原生 Editor | editor-11/native/results.json：cold/hot 均正常 exit0、Main180/Streaming2008、Play/Stop、Physics3D、script1/1、ERROR/FATAL0；每轮599 GBV frames/errors0、warnings270/271 |
| Capture transport | 两轮各 FinalBlit3 帧，实际 capture.json 与 PNG 在 editor-11/native/run-1-{cold,hot}/capture/session_1/ |
| 图像 / scoped 视觉 | capture-analysis-final.json：连续71–73、576×256、非均匀像素；visual-inspection-final.json 记录实际代表帧检查及 M2 同 fixture 图像参考，非全资产/主题验收 |
| PSO recipe | logs/recipe-final.log：237=225graphics+12compute，命中精确 project://Fixture/Shaders/S.alasset |
| strict 静态包 | strict-build-report-final.json：133 assets/513 files；suite/structure/dependencies PASS，正确标注 runtime=not_run |
| 旧身份 / 闭包 | closure-comparison-final.json：133 identities、6 children、startup、81 Shader sources/variant layouts 与 M2 相同，仅复用旧 metadata/image 参考 |
| 真正 strict Player | player-final-pinned-ime/run-1/result.json：loading/init/first-frame、script1/1、ERROR/FATAL0、normal exit0、实际 exe/DLL/module identity |
| 环境恢复 | editor-11/environment-report.json：manifest 精确恢复，无 backup；desktop-module-pins-final.json 记录8个桌面 DLL 路径/SHA |

Engine DLL SHA256：`2b54cac90981523ae4412b0ca81991bbb117dd9a06dd702f75e7971350867917`。
官方 suite ID：`be90167cba548261a110d516c9c18fe9893bc080a6068dffb15d6f78653b7042`。
验收时 main/Editor/tests/official suite/strict package/actual Player package 的 Engine DLL SHA 全部相同。
实际 strict 包：M3 证据根下 package-project/Build/Windows-x64/windows_development/。

### 复验入口与产物保护

F 盘保留 Run-M3Validation.ps1、RunEditorWithStagedPlugin.py、RunM3EditorBaseline.py、FinalizeM3Evidence.py 和相应 receipts/logs。
先检查参数、硬编码 M3 根/身份及 native 前置条件，再使用新 F 目录。FinalizeM3Evidence.py 校验的是已封存 M3，不是通用 M4 验收器。
默认完整构建只用 cmake --build --preset build-debug；focused target 用同 preset 的 asset_system_m3_acceptance_targets；官方 suite 用 package_player。
不要在任务 native 进程持有 DLL 时部署构建；Editor wrapper 临时隔离 manifest，finally 精确恢复，期间不要并发操作该 manifest。
现有 build/binaries 是可覆盖的工作输出，不是永久冻结存档。未来构建前，将需要复用的 M3 二进制/配置/官方 suite 复制到新任务 baseline 目录并校验上述身份。
只剩历史 SHA/receipt 而文件被覆盖时，应明确旧运行身份无法原地复验，不能用新文件伪装成原 M3 二进制。

## Known Follow-ups / Limits

- 无 RAII pin、自动 eviction、Scene Asset 分离或 Entity Streaming；M3 PASS 不代表这些未来能力已实现。
- 非抢占 owner 工作仍可能超 soft budget；无性能提升、峰值/进程内存、GPU 物理驻留或全进程 leak-free 结论。
- cold 指新 project Library/Artifacts，不是清空 OS、Engine 或 driver cache；1000 请求是 owner 排队的 CPU Atlas 组，不是1000线程性能测试。
- 可控真实 pool 交错未覆盖所有调度/IO中断时刻，不是所有 UAF/OOM 路径的穷尽证明。
- debug warning IDs1361/677/679/971/974 保留，0 errors 不等于0 warnings；GPU 负面 fallback 用例有预期 missing Texture source ERROR，需与 GBV error 分开。
- 已报告22个反射 base Type 分配（Type.cpp:382），相关 owning 代码未改；不能据此宣称资产泄漏已修复或进程无泄漏。
- M2 CRT 注入排除 sizeof(std::_Container_proxy) 大小的所有分配，包括同大小其他分配，覆盖限制继续保留。
- 每轮3帧/代表帧仅 scoped 渲染证据，不是全 B1 Light/Dark、原生鼠标输入、每个资产或长时间时序验收。
- Player author-source isolation 未确认；3 MacType+5 Sogou 精确桌面模块 pins 是环境证据，不是关闭 module guard 或普遍隔离证明。
- strict package 保留 optional PSO_RECIPE_VARIANT_SKIPPED（非 Catalog PreExposureDomainTransform）；strict Shader 闭包及真实 Player 仍通过。
- 早期编译/fixture/运行失败保留在 m3-validation.md 和原 F 目录；后续 PASS 不改写它们。

## Outcomes

M3 已在31b5ffaa完成实现、验收和本地 checkpoint，e67b4185补记验收身份，未推送。
本次仅新增/更新交接资料和索引；M4 未读取、未开始，当前仍 STOP AT M3。

## Resume Protocol

1. 先区分用户仅恢复上下文，还是在新会话明确授权继续 M4。默认保持 STOP。
2. 读本交接、AGENTS.md、README.md、progress.md、m3-validation.md、m3-interface-contract.md；核对 git status/log 与31b5ffaa之后的源码差异。
3. 保留所有 dirty changes/local presets/junctions；以当前源码确认接口，旧暂停 WIP 和 README 最终目标不能替代实现事实。
4. 只有实际收到 M4 授权，才读 m4-residency-eviction.md，先按其实际内容更新现有拆分式 ExecPlan，再做该阶段必要实现/验收；不要读 M5+。
5. 可复制提示词见 resume-prompts.md。新 M4 必须有自身源码/二进制/证据身份，独立验收后停止，不推送、不进入 M5。
