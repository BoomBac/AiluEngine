# AiluEngine Terrain — Progress

> 唯一任务状态。执行 Agent 维护；此处初始内容不是运行验证结果。

## Current Milestone

- **M1 — Terrain Foundation**：PASS / STOPPED AT M1；2026-12-05。全部 M1-A1 至 A8 已验收，不进入 M2。
- 当前基准：`codex/asset-system-streaming@4f91456a` 加其最新 M5 未提交源码的冻结快照，Terrain 分支本地基线提交
  `f96e2ce1a45022702351af0ee1adaf3ce07c0f13`。M5 原本尚未验收，不能把此快照当成 streaming M5 PASS。
- 独立工作树：`C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine`；分支 `codex/terrain-m1`。
- 证据/构建根：`F:/AiluEngine/TestArtifacts/Terrain/M1/20261205-01/`，streaming-baseline-manifest.json 记录42个源码/文档文件的准确字节哈希。
- 原 streaming 工作树不修改；后续源分支变化不自动同步。原本地隔离 presets 不复制，Terrain 使用独立 build/binaries/install 与 AHT/plugin bin junction。
- 当前文件：[m1-foundation.md](m1-foundation.md)

## Progress

| Milestone | Status | Evidence |
|---|---|---|
| M1 | PASS / STOP | [m1-validation.md](m1-validation.md)；Query237 / Foundation105 / 包验证82；最终9项native结果通过 |
| M2 | NOT_STARTED | — |
| M3 | NOT_STARTED | — |
| M4 | NOT_STARTED | — |
| M5 | NOT_STARTED | — |
| M6 | NOT_STARTED | — |

状态：NOT_STARTED / IN_PROGRESS / BLOCKED / PASS。当前阶段的实现与必要验证全部通过才可进入下一阶段。M6 的 CPU-retain 决策只有在完成测量及正确性验收后才算 PASS。

### Current work checklist

- [x] 确认 HEAD / dirty changes / 当前 build 与 test 入口。
- [x] 阅读当前阶段架构文档与源码入口，补全实际文件落点。
- [x] 完成当前阶段最小 oracle 与 fixture（源码已写，native结果尚待运行）。
- [x] 实现当前 milestone，集中 build/debug 和相关 smoke。
- [x] 记录证据、失败与修复；审查 diff、更新真实 architecture。
- [x] 当前阶段 AC 全通过。按用户本轮一个阶段的边界停止，不切换 M2。

## Decision Log

| Date | Decision | Reason |
|---|---|---|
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

- M1无剩余验收阻塞。历史失败与修复见m1-validation.md，不删除、不重标为通过。
- Terrain渲染/碰撞/Editor/MCP及实际Player启动属于后续阶段，M1不作这些层级的验收声明。

## Next Step

STOP AT M1。保持独立工作树、初始本地隔离presets/junctions和F盘证据；不推送，不自动同步streaming后续修改，不重新编译已通过代码。
用户明确要求下一阶段后，再只加载AGENTS、README、progress、m1-validation和当前M2文件，核对ownership与实际基线。

## Known Follow-ups

见 README。实现过程中发现的后续项注明 `owner / trigger / reason`，不能用 follow-up 掩盖本阶段未通过的硬性 AC。

## Outcomes

M1已完成并通过独立验收：不可变CPU资产、查询/导入/dirty tile、持久native payload、typed资产/包闭包、Scene/Prefab/Play实例生命周期。
9项必要native检查全部通过，源码seal无漂移；验收身份、失败历史、精确命令和限制见m1-validation.md及F盘machine receipt。
旧GpuTerrain未启用，M2至M6未实现；未进行Terrain渲染、碰撞、Editor输入、MCP、性能或实际Player视觉验收。
