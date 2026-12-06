# Terrain M3 handoff — PASS / STOP

## Purpose / Scope / Non-goals

2026-12-06，M3 A1–A8全部通过并建立本地检查点，**STOP M3**。M1/M2仍PASS。
M4–M6 NOT_STARTED；未新增Terrain MCP写方法、未同步streaming新提交/dirty，未reset，未push。整体Terrain计划仍active。

## Baseline / Current Milestone

- 独立工作树 `C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine`，分支 `codex/terrain-m1`。
- 从实际 `b5015f83f45f7d05c1cff4a882cafb5b17597fb1`推进，保留M2后文档提交；M2源码 `dbd8130930e87b7ce971f1eee41a56a5da22db0b`仍为祖先。
- **M3接受源码检查点：`bd068a1c715a356d251d71c8493dbb49b70a3a21`**，与 `F:/AiluEngine/TestArtifacts/Terrain/M3/20261205-01/m3-final-acceptance.json` 的 accepted_commit 一致。
- 实际HEAD允许包含该检查点之后的documentation-only提交；继续以实际HEAD为准，不能reset到源码检查点丢交接文档。`git log -1`只表示最新提交，不自动等于验收源码身份。
- 交接整理前已核对仅CMakePresets.json modified与CMakeUserPresets.json untracked；本轮只改交接/状态文档，不修改实现、不重新编译或启动程序。
- 本轮唯一产物根 `F:/AiluEngine/TestArtifacts/Terrain/M3/20261205-01/`，M2全部封存文件保持原位。旧M2 HANDOFF精确备份在该根baseline/HANDOFF-M2-original.md，历史提交也保留。

## Architecture Constraints / Target Outcome

CPU immutable TerrainAsset仍唯一runtime权威。纯TerrainAuthoring无IO/Scene/RHI/Jolt/Editor依赖；Recipe为bounded authoring metadata，嵌入immutable base/Stamp，每次从base重放，runtime只用baked。
TerrainEditSession private candidate，mouse-up一笔经既有EditorCommandManager/IEditorCommand及AssetEditor发布；Undo exact snapshots+Recipe/newrevision，不inverse Add。普通reload拒绝dirty/edit pin；显式Discard经AssetEditor授权及完整Loader pipeline恢复磁盘版本，成功才clean/notify，失败保snapshot/dirty/pin。CPU发布、GPU ready/recorded和physics applied分别观察。
新Editor UI复用原生控件/semantic style，真实MT/jobs/asyncPSO启用。private输入、旧prompt和Play有明确mode/context/revision边界。

## Relevant Files

- Engine TerrainAuthoring/TerrainAsset、TerrainAssetDocument/Handler及正常AHT生成输出。
- Engine AssetEditor/AssetLoader显式discard；UI/UILayer的popup/foreground-zone/modal键盘顺序，UIFramework的同modal主题surface刷新。
- Editor TerrainEditSession、TerrainAssetEditor、TerrainComponentEditor、AssetBrowser/TypeRegistry/AssetEditorRegistry、RenderView；base AssetEditor及EditorPopup最小修复。
- Tests TerrainAuthoringSmoke/TerrainEditSmoke/TerrainPopupRoutingSmoke，TerrainRenderSmoke --m3-authoring，RunTerrainM3EditorValidation.py。
- 长期事实：architecture/terrain.md、asset-system.md、ui-layout.md；本阶段逐项证据：m3-validation.md。

## Milestones / Progress / Validation / Outcomes

M3 PASS；源码检查、Debug、CPU、capture transport、数值、原生输入和实际图像验收分层记录。
CPU8297/0fail；真实事务91；Loader1232/Residency182/Foundation105；GPU4175/54GBVframes/errors0；focused87；A7-native-aggregate-final.json逐casePASS。
最终native12 exit0/679GBVframes/errors0，同一modal Dark→Light→Dark稳定帧可读、geometry不变；Discard newrev3实际render ready/uploaded/recorded与collision applied3，unique B无变化。
root独立看图及1611production/4theme source漂移0，插件原20hash已恢复；本地checkpoint已完成。历史FAIL、unknown退出和NOT_ESTABLISHED均保留，不泛化视觉/性能/Player结论。

## Decision Log / Surprises & Discoveries

- 默认64MiB exact history；1025²第一命令33589489B、两命令83974489B，超预算明确拒绝，owner显式128MiB重试/Undo通过，不默默evict。
- 修复真实Recipe decode漏metadata、popup/floating关闭被Dock zone截获、modal Delete漏出、texture确认focus、quick-release pending、Discard普通reload冲突、旧close prompt/Play及同modal主题旧opaque override。失败原件/处理在validation。
- 普通reimport probe被dirty/edit-pin保护挡在type准备前，不证明Terrain类型不支持；native probe NOT_ESTABLISHED，A4外部冲突由真实managed CPU publication证据签收。
- Native03只有normal-close/completedGBV，无exact exit-code receipt；Native04终止UNKNOWN，不冒充exit0。Native11稳定Light旧背景FAIL由真实源码修复后Native12重验PASS，非重建modal绕过。

## Known Follow-ups

后续阶段功能只见README overview，不自动开始。当前没有未解决M3硬门。
正常AHT gen.h #endif尾空格为生成器格式边界，不手改；本文不声称generated whitespace全PASS。
AssetReferences默认CWD日志事故的输出已归档F根，tracked零字节FileAppender_log.txt已精确恢复。

## Isolation / Restoration

CMakePresets.json modified与CMakeUserPresets.json untracked是本地隔离配置，**不提交、不覆盖**；现在build/binaries/player/install和TEMP/TMP约定指向M3根。
AHT bin及plugin bin junction保留M3输出指向。临时完整plugin根junction已撤销，`.terrain-m3-runtime-originals`已空目录移除；两个真实源目录恢复，20个tracked源hash匹配，receipt baseline/plugin-runtime-layout-restored-final.json。
直接从已恢复源码plugin根加载跨root bin会违反canonical containment；未来native运行必须再次准备manifest/library同一canonical完整运行root。F根source-outputs中合规运行内容仍保留，不能放宽containment。
所有owned Editor/driver/watcher已结束。最终pair native-bin-build20：Editor070a3c77…e2c85、Engine80485d55…6c972；匹配suite c2805458…fcf74。sealed-final-04保存完整身份；旧CPU/GPU receipts按其原binary保留。二进制仍标starting HEAD+dirty，并不表示本地checkpoint后重建。

## Resume Protocol

先按意图选择 [RESUME_PROMPT.md](RESUME_PROMPT.md)：第一段仅核对状态；第二段只有用户明确发送/确认用于执行时才授权M4。写下模板本身不启动M4。

1. 当前只核对交接则读本文件/README/progress/m3-validation及actual HEAD/status，保留本地presets和F根证据；不要再启动编译或程序。
2. **STOP M3**，M4需新用户授权。不要reset丢文档或自动同步streaming。
3. 获M4授权后，当前文件为 `m4-ai-authoring.md`；先读该文件和architecture index相关条目，以源码/既有Automation Registry为准，不从旧聊天猜API。
4. 首次配置/构建/运行前先新建 `F:/AiluEngine/TestArtifacts/Terrain/M4/<fresh-run>/`，迁移build/binaries/player/install、TEMP/TMP与AHT/plugin输出，保全M3所有封存；核对真实ownership/dirty和canonical runtime布局。presets保留本地，仅迁移隔离路径，不提交或覆盖原有其他配置。
5. 只加载README/progress/获授权当前milestone；未经授权不实现M4–M6。获M4授权也只做M4，完成完整验收、文档、diff及本地检查点后STOP，不进入M5、不push。
6. 在首次build前确认无owned Editor占用共享source-side plugin输出；冻结exe不意味着可以并行重链接插件。所有测试产物只写新阶段F根。
