# AiluEngine Terrain — Progress

> 唯一任务状态。执行 Agent 维护；此处初始内容不是运行验证结果。

## Current Milestone

- **M2 — Terrain Rendering & Physics**：**PASS / STOP**。2026-12-05完成本阶段验收；不进入M3。
- M2源码检查点：`dbd8130930e87b7ce971f1eee41a56a5da22db0b`；交接与续接指令见[HANDOFF.md](HANDOFF.md)、[RESUME_PROMPT.md](RESUME_PROMPT.md)。
- M1接受代码检查点：`b75e6844255aa9ec9e32dc47fcca3fbb9276faa6`；初始仅两个本地隔离preset dirty/untracked，无生产源码漂移。
- M2证据/构建/二进制：`F:/AiluEngine/TestArtifacts/Terrain/M2/20261205-01/`，原M1证据与封存二进制不覆盖。
- 当前基准：`codex/asset-system-streaming@4f91456a` 加其最新 M5 未提交源码的冻结快照，Terrain 分支本地基线提交
  `f96e2ce1a45022702351af0ee1adaf3ce07c0f13`。M5 原本尚未验收，不能把此快照当成 streaming M5 PASS。
- 独立工作树：`C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine`；分支 `codex/terrain-m1`。
- M1证据/构建根：`F:/AiluEngine/TestArtifacts/Terrain/M1/20261205-01/`，streaming-baseline-manifest.json 记录42个源码/文档文件的准确字节哈希。
- 原 streaming 工作树不修改；后续源分支变化不自动同步。原本地隔离 presets 不复制，Terrain 使用独立 build/binaries/install 与 AHT/plugin bin junction。
- 当前文件：[m2-rendering-physics.md](m2-rendering-physics.md)

## Progress

| Milestone | Status | Evidence |
|---|---|---|
| M1 | PASS / STOP | [m1-validation.md](m1-validation.md)；Query237 / Foundation105 / 包验证82；最终9项native结果通过 |
| M2 | PASS / STOP | [m2-validation.md](m2-validation.md)；最终GPU4482/Jolt1534/LOD4727/Query237/Foundation105/包82，真实Editor/Player通过 |
| M3 | NOT_STARTED | — |
| M4 | NOT_STARTED | — |
| M5 | NOT_STARTED | — |
| M6 | NOT_STARTED | — |

状态：NOT_STARTED / IN_PROGRESS / BLOCKED / PASS。当前阶段的实现与必要验证全部通过才可进入下一阶段。M6 的 CPU-retain 决策只有在完成测量及正确性验收后才算 PASS。

### Current work checklist

- [x] 核对M1 checkpoint、ownership、实际源码入口和独立M2构建输出。
- [x] CPU LOD、raster、Physics分工接口冻结；源码、fixture与实测验收结果见m2-validation。
- [x] 完成统一编译前收敛与静态review，批量Debug编译。
- [x] 实际CPU/Jolt、GPU数值/GBV、Editor拾取/多视图/连续capture、严格包与Player验收。
- [x] 逐条签收M2-A1至A8，更新architecture/diff/来源封存与检查点，然后STOP M2。

## Decision Log

| Date | Decision | Reason |
|---|---|---|
| 2026-12-05 | 用户明确授权M2，仅完成本阶段后停止 | 本轮不读取/实现M3及以后 |
| 2026-12-05 | 保持同工作树与M1源码基准，M2新F盘build/binaries；3个bin junction仅改本地指向 | 保全M1全部已封存证据，避免共享输出覆盖 |
| 2026-12-05 | CPU LOD和物理/raster分片，首次编译前独立只读review；root统一构建和native | 减少中间编译并先冻结共享坐标/接口 |
| 2026-12-05 | Terrain native Shader为typed OnDemand隐式包依赖，CPU资产加载不hydrate图形 | 保持CPU-only能力且让terrain闭包自动带入实际shaderartifact |
| 2026-12-05 | 以用户指定 streaming 最新源码（包括未提交M5）冻结为本地独立基线；只推进Terrain M1 | 避免读取持续变化的源工作树或覆盖并行工作 |
| 2026-12-05 | 当前阶段层纹理保存 typed GUID，CPU-only load不创建RHI对象；包闭包仍保留纹理 | Terrain CPU权威数据与渲染派生状态分离 |
| 2026-12-03 | CPU float32 height 为权威；TerrainAsset 与实例分离 | 可查询、可编辑、同源渲染/碰撞，不强制 GPU readback |
| 2026-12-03 | 连续源数据 + logical 128-cell Tile；Patch 与 Tile 分离 | 先轻量，局部更新与后续 streaming 可演进 |
| 2026-12-03 | 统一 h00—h11 cell 对角线；首版四层 UNorm8 | 与 Jolt 5.6.0 heightfield 三角形一致；材质简单可控 |
| 2026-12-03 | CPU patch selector 先实现；M6 测量后才启用 GPU | 可验证基线，降低同时调试复杂度 |
| 2026-12-03 | 碰撞首选每 Terrain 实例一个 static body，Tile shape 可复用，验证 compound 可行性 | 保持现有 full Entity → body/query/contact 契约；不是未经验证的 SDK 保证 |
| 2026-12-03 | 不另建 AI SDK，扩展已有 Automation Registry/transaction | 人工与 Agent 共享操作；降低维护成本 |
| 2026-12-03 | Authoring baked data 是唯一 runtime 权威，操作历史为可重放编辑来源 | 不在 Player replay，不产生双权威 |

若有变更，追加日期、选择、替代方案、理由、影响及需重新验证的阶段。不要覆盖历史决策。

## Surprises & Discoveries

### Current M2 implementation and validation

- SceneRenderPreparation提取full Entity+Scene ObjectId、精确CPU快照、revision、translation/previous translation、instance epoch、全源bounds；
  disabled/invalid/missing均保留可观察状态，不增加Scene-owned巨型map。
- Renderer feature记录普通GBuffer后/CopyDepth前的terrain geometry、独立shadow packets、Motion、GPU ID/selection和LitWireframe。
  每asset版本height/weights/LOD/layer缓存；每view独立patch/material/packet，通过现有FrameResource/native fence持有。
- PhysicsWorld构建129²tile、16bit HeightField+StaticCompound，先构造candidate再safe-point替换；按实际height bytes复用未改tile。
  状态区分requested/applied revision和domain-local epochs，quantization不符合门限保留旧shape。
- 实际Jolt、原生Shader/GBV、独立像素数值与图像检查均已运行；最终证据与限制见m2-validation，不把源码或transport当作视觉验收。
- 编译前review发现directional shadow的near-plane CPU cull与VS pancaking冲突，已按实际Camera planes契约只对directional保留XY/far并补CPUoracle。
- PickFeature新增rendered index→fullEntity snapshot；readback不会把旧generation映射到新实体；Terrain Picking batch新增同Scene index重用与普通Mesh遮挡测试。
- render.terrain_status只读汇总Renderer/Physics真实状态；Player probe快照加入terrain渲染与碰撞状态，便于真实包验收。
- M1 Foundation的CPU包fixture新增最小真实graphics Shader前置以覆盖新closure契约；它不替代M2实际native shader/Editor/Player验收。
- Configure01 PASS。M2复用本机精确依赖版本，不联网；新产物均在M2 F根，TEMP/TMP按任务目录设置。
- 首次集中build01在TerrainRenderer公共头暴露缺少Vector容器include，Engine编译未通过；已修复，等待下一次集中构建。
  同批静态复核修正fixture capsule cylinder segment长度与mesh一致，并修复GPU测试显式frame join的pending标志，未将这些源码检查当作运行通过。
- build06完成主要收敛，build07/08仅修复旧retirement测试时序；build09统一修复最后发现的history帧连续性问题，最终Engine c14125a6…a723bb。
- 真正Player发现旧Demo纹理无消费者eagerload造成严格包4条ERROR；只在RenderDefaults移除这两load/pins，不删除资产或反射类型。
  新Terrain shader改为有效实例owner Prepare按需加载，非Terrain包无隐式依赖；实际source-project-hidden无Terrain shader包回归通过。
- Fixture caster层与真实配置统一65536，保持生产layer过滤和原shadow阈值；nativeGPU最终133帧GBV0，Editor394帧GBV0、Picking86帧GBV0。
- 旧retirement烟测首次失败是EndFrame同步drain初始化Shader通知使测试阻塞callback先超时，World数量始终1→1；冻结M1同样复现。
  只修测试提交前稳定点，保留真正retire/read/production join，最终10+10退役、40帧GBV0、SDK allocations/errors0。
- Editor depth PNG/DDS编码器不支持实际深度格式；失败证据保留，transport明确未支持，数值由native GPU raw oracle签收。
- Editor最终一轮严格输入guard命中并行GPU写入唯一PSO运行缓存；未弱化guard，等GPU退出后的最终重跑源fixture/二进制均无漂移。
- 最后签收复核发现signature-only history错误跨越停用/组件移除帧；改为signature+lastFrame连续才复用，不把会随translation变化的epoch写入签名。
  同一新增GPU exe搭配旧fdb二进制实际失败，最终c141完整通过reenable/remove-readd reset与原非零motion。Source模型与Shader未改变。

### M1 historical discoveries

- M5 基准已使用共同 EntitySerializer 和显式 SceneMgr prepare/instantiate，Terrain接入这条路径，不复制旧Scene handler ECS恢复逻辑。
- 新反射头第一次configure因预期gen文件尚不存在失败；使用同版本未改AHT执行正常生成后configure成功。配置/生成日志均保留；这不是编译结果。
- 本地preset最初存在旧build-debug-smoke对重命名configure preset的不可达引用，已仅在隔离环境配置中修正。
- 静态review补上outside coplanar ray与最大距离oracle、载荷读取前layout-derived exact length，避免全地形扫描和恶意长度先分配。
- 实际落点：TerrainAsset/TerrainQuery/TerrainInstanceQuery；TerrainAssetDocument/TerrainAssetHandler；既有AssetEditor native sidecar事务扩展；
  AssetReferences双路径/AssetDatabase/type/ResourceMgr注册；common Scene/Prefab serializer与Component；BuildGraph/PackageVerification。
- 不实现任何Terrain Editor UI、RHI geometry、Jolt shape或Automation命令；原旧GpuTerrain仍不启用。
- 最终独立源码复核发现三项需修复后签收：默认move ctor可搬空published payload（已delete并加trait守卫）；跨目录move后native sidecar
  的合法相对路径需先lexically_normal再执行原containment判断；绝对determinant阈值可将极小cell下近乎平行的真实ray误作coplanar。
  已合并修复，增加实际move/reload/package及解析近乎平行/偏移parallel oracle；最终matching结果全部通过，独立复核无残余阻塞。
- build06仅修正Foundation fixture目标目录前置条件，但开发Engine DLL发生重链接字节变化。验收使用native-final/bin中的build05冻结官方suite Engine；
  生产源码与build05相同，最终测试副本及二进制身份完整记录，不能把可变build/test bin当成已封存身份。详见m1-validation.md。
- staged diff补查包含新文件后，正常AHT输出的两个新gen.h各有一处`#endif`尾随空格；手写源码检查通过。
  保留generator原字节，不手工修改gen文件；这是已记录的格式限制，不是编译/native验收失败。

- 设计阶段已确认旧 `GpuTerrain` 明确不调度；不是一个可直接打开的完整 Terrain 系统。
- Jolt v5.6.0 HeightFieldShape 内部会将 sample count 补齐到 block size，额外采样标记无碰撞；其压缩及 Tile 接缝需要数值与 gameplay 验证。参考 M2 链接。
- 当前 `asset.create` 非 Undo；多文件持久化不能默认宣称绝对原子。Terrain 修改事务需要显式处理候选快照、保存失败与 Undo 生命周期。
- 其余运行时问题待实现时记录；未执行不能算通过。

## Validation

### M2 final evidence

| Case | Result | Artifact under M2 root |
|---|---|---|
| Final Debug | PASS ALL_BUILD + acceptance targets + paired suite；Engine c14125a6…a723bb | logs/build-debug-09-history-continuity.log；RuntimeSuite.json |
| CPU/SDK | LOD4727 / Query237 / Physics1534；height1.526e-5m / seam1.335e-5m | logs/*-final-01.log；physics-final-01/result.json |
| Real GPU | PASS4482；133GBVframes/errors0；68972interior holes0；shadow700/713 incl292offscreen；停用历史反例/修复 | gpu-final-02/；gpu-history-before-fix-01/ |
| Editor | Picking86frames/errors0；Scene/Game/TAA/PlayStop/Variants394frames/errors0；normal exit0 | editor-picking-final-01/；editor-ipc-final-03/ |
| Real Player | strict101assets/484files；2terrain exactready/applied/recorded、64tiles、落体、capture/exit0、ERROR0 | terrain-delivery-final-acceptance.json |
| Non-terrain Player | strict包无Terrain/nativeShader，专属源project移走后实际startup/capture/exit0、ERROR0 | nonterrain-final-01/result-04.json |
| Retirement | 10runtime+10temporary；真实callback读→production join；40GBVframes/errors0、SDK0 | retirement-final-02/ |
| Old regression | AssetReferences、Scene90、PhysicsWorld8/Scene8/Serialization7、RenderPath6 PASS | logs/*-final-01.log |
| Final identity and seal | 最终Engine c14125a6…a723bb；source/binary SHA256与所有gates的原始身份 | m2-final-acceptance.json；sealed-final-01/ |

### M1 prior evidence

| Milestone / case | Config / command | Result | Artifact / metric | Notes |
|---|---|---|---|---|
| Baseline repository read | GitHub master@34fc589 | READ_ONLY | source links in README/M2 | 未编译，未运行 |
| Terrain来源冻结 | f96e2ce1 + 42-file SHA256 manifest | PASS preservation | streaming-baseline-manifest.json | 非streaming M5验收 |
| 配置/反射 | cmake --preset debug；正常AHT bootstrap | PASS | logs/configure-debug-03.log, codegen-bootstrap-01.log | 第1/2次配置失败保留 |
| 源码格式检查 | git diff --check --ignore-submodules=all | PASS | 集中构建前检查 | 非运行正确性 |
| 初次集中Debug | cmake --build --preset build-debug --target ALL_BUILD terrain_m1_acceptance_targets package_player | 部分PASS/测试编译FAIL | logs/build-debug-01.log | ALL_BUILD通过；Foundation漏PrefabAsset完整include |
| 初版查询/旧回归 | TerrainQuery234、References、Registration52、Persistence111、Scene90、Physics7组 | PASS | preliminary-regressions-01.json | 非最终review修复后版本 |
| 测试增量Debug02–04 | build-debug；只补M1目标/package_player或Foundation | PASS | logs/build-debug-02/03/04.log | 不反复全量编译生产源码 |
| Foundation01/02 | 前83/85项通过后fixture失败 | FAIL preserved | foundation-01/02/result.json | profile误用error应strict；strict package必须有真实Shader |
| Foundation03 | strict Shader+Texture cook、package/source隐藏CPU重载 | PASS100 | foundation-03/result.json | Player runtime=not_run，最终review修复前证据 |
| 最终集中Debug05 | build-debug --target ALL_BUILD terrain_m1_acceptance_targets PackageVerificationSmoke BuildAssetGraphSmoke package_player | PASS | logs/build-debug-05.log | 合并3项review修复后统一验证 |
| Fixture增量Debug06 | build-debug --target TerrainFoundationSmoke | PASS | logs/build-debug-06.log | 创建Move API要求存在的目标目录；仅测试改动 |
| 最终M1 CPU与业务 | Query237；Foundation105；Refs；Registration52；Persistence111；Scene90；Physics7组；BuildGraph | PASS | final-native-acceptance.json | 2098源码文件无漂移；六项未变化旧回归不无故重复 |
| 最终严格包/负例 | 5资产、1Shader；native payload+真实纹理；移开源项目/Library后CPU重载；包负例82 | PASS | foundation-05/result.json；final-package-verification/report.json | Player runtime=not_run；原包字节不变 |

记录模板：`日期 / HEAD / Case / 命令 / PASS|FAIL|BLOCKED / measured result / evidence path / 未验证项`。每个阶段的 AC 在本表有对应证据；不必粘贴整段日志。

## Blockers

- M1/M2无剩余验收阻塞。匹配CPU105/82 receipt、源码/二进制seal与阶段记录均已完成。
- 所有历史失败保持原结果；M2实际支持范围与未覆盖项见m2-validation，不把后续M3编辑/M4写操作当作本阶段成果。

## Next Step

STOP M2。不开始M3，不推送，不自动同步streaming后续修改。
后续阶段需新的用户指令；恢复时先检查本地presets与bin junction，Editor插件运行布局的临时调整及已恢复记录见M2 baseline artifacts。

## Known Follow-ups

见 README。实现过程中发现的后续项注明 `owner / trigger / reason`，不能用 follow-up 掩盖本阶段未通过的硬性 AC。

- ImageCapture owner / 后续需要Editor深度导出时 / 当前PNG与DDS编码器不支持附件原生深度格式；本阶段已用实际raw readback完成数值验收。
- Render diagnostic owner / 需要更清晰的近景wire overlay时 / depth-tested细线可能局部碎片，未把线条覆盖当几何洞；几何正确性由独立depth/edge oracle证明。
- Render temporal owner / 高速连续移动质量验收时 / 当前有数值motion、TAA启用与多位姿稳定图，未覆盖所有高速ghosting情形。

## Outcomes

M1已完成并通过独立验收：不可变CPU资产、查询/导入/dirty tile、持久native payload、typed资产/包闭包、Scene/Prefab/Play实例生命周期。
9项必要native检查全部通过，源码seal无漂移；验收身份、失败历史、精确命令和限制见m1-validation.md及F盘machine receipt。
M2已实现并通过raster/Jolt同源几何、版本/lifetime、真实Editor拾取/多视图/PlayStop与严格包实际Player验证；详细矩阵见m2-validation。
旧GpuTerrain仍不启用；M3至M6未开始，没有雕刻/Undo/MCP写操作、GI/RT几何或性能收益声明。
