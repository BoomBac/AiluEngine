# M3 — ResourceMgr / AssetPath / SystemPath Migration (High Risk)

## Purpose / Scope / Non-goals

这是**风险最高的里程碑**：把逻辑资源 URI 从 `WString` 迁向 UTF-8，真实系统路径转向 native `Path`，逐步统一资源数据库、查找和解析，而不丢失任何 GUID / AssetRegistry handle / dependency / DDC 状态。不重做 ResourceMgr 组织架构，不批量重写已有资产 JSON，也不借机重做导入管线。

## Architecture Constraints / Baseline

现有 `ResourceMgr.h` 定义 `using AssetPath = WString; using SystemPath = WString;`，使用 `Map<WString, Ref<Object>>`、`std::map<WString, Guid> _asset_looktable` 等；`Asset.h` 的 `_asset_path`、`_addi_info`、`_external_asset_path` 为 `WString`。`ResourceMgr::NormalizeAssetPath` 与 `GetResSysPath` 等已有功能负责 scheme 和映射，保留其 domain 语义。旧 `WString` 在 SerializeSpecializations 转成 UTF-8 JSON 字节，改变内存类型**不等于**允许改变磁盘格式。

M0 必须先定位当前 checkout 中所有 key、cache/DB 路径、反射字段和旧 schema。如果 M0 没有真实可重放的旧工程样本，本阶段 `BLOCKED`，不能盲改。

## Target Outcome

- `AssetPath` 是经规范化的 UTF-8 logical URI（可先 alias `String`）；`SystemPath` 以 native `Path` 表达真实磁盘路径。
- **同一个逻辑资源，在迁移前后指向相同 GUID、相同域、同一实际文件**；Runtime Resource pool / AssetRegistry / DDC 命中率及发布行为不因 key 类型改变而退化。
- 旧 `.alasset`、scene/prefab、Project 配置、assetdb 能原样读取；反射类型变化有显式兼容方案和代码生成验证。

## Relevant Files

`Engine/Inc/Framework/Common/ResourceMgr.h`、`Engine/Src/Framework/Common/ResourceMgr.cpp`；`Engine/Inc/Assets/{Asset.h,AssetDocument.h,AssetCommon.h,AssetArtifact.h,DerivedDataCache.h}`；`Engine/Src/Assets/{Asset.cpp,AssetDocument.cpp,AssetArtifact.cpp,DerivedDataCache.cpp}`；`Engine/Src/Objects/SerializeSpecializations.cpp`；`Engine/Src/Project/ProjectManager.cpp`；`Editor/Src/Widgets/{AssetBrowser.cpp,AssetBrowserContent.cpp,AssetBrowserOperations.cpp}`；`Player/Src/PlayerApp.cpp`；`Test/AssetImportQueueSmoke.cpp`；`Doc/architecture/{asset-system.md,reflection-codegen.md}`。

## Implementation Blueprint

### T3.1 — 冻结 resource key 行为，建立断言式基线

1. 阅读/追踪 `ResourceMgr::NormalizeAssetPath`、`GetAssetPathDomain`、`GetResSysPath`、`GetAsset`、`CreateAsset`、`RenameAsset`、`MoveAsset`、`GuidToAssetPath`、`Config*ResRoot`、mount/assetdb 读写；检查 `ResourcePoolContainer` 的生成、插入和查找路径。
2. 画出 canonical key：输入（旧 `WString` /相对路径 / 带 scheme）→ normalize → domain → mount → native file → GUID → runtime object；对 `engine://`、`editor://`、`project://` 分别做 golden table。
3. 记录是否存在 `L"Res/"`、不同 slash、大小写、中文大小写、`..`、末尾斜杠多种 URI 指向同一 key 的现有行为。不能在此阶段顺手改变 key 归一化规则导致同名资源不同 key。
4. 冻结 **assets before/after** 检查器的观测字段：normalized URI、GUID、domain、name、source path（native）、dependency GUID、assetdb record、DDC artifact hash（若存在）、ResourceRegistry slot 状态、watcher reload 次数。
5. M0 旧 golden fixture 中的每一项必须可重复运行；发现旧行为不确定，先记录并更新本阶段 Decision Log。

### T3.2 — 定义真正的 `AssetPath` 语义 API（不立即替换所有字段）

1. 在恰当 Core/Asset 公共头中保留命名 alias `using AssetPath = String;` 作为**目标**，但如果已有 `ResourceMgr.h` 共享该 alias，在变更前先检查 alias 与 `String` 造成的 overload 重合；禁止同时声明 `foo(String)` / `foo(AssetPath)` 两个仅 alias 不同的 overload。
2. 建议**先引入具名逻辑 URI 适配器**（例如 `AssetPathUtils::TryParse`、`Normalize`、`TryResolveSystemPath`）且与旧 `ResourceMgr::NormalizeAssetPath(WString)` 并存，再将调用者逐点接到新逻辑。实现可以复用旧实际 scheme 解析，不要复制一套相互分叉的规则。
3. 定义 `AssetPath` 的约定：UTF-8 文本、scheme 使用现存值、正斜杠、无任意磁盘 drive/root、相对段不能越出 mount root；UTF-8 解码必须验证合法性，拒绝内嵌 NUL。
4. 准备 `WString logical path → strict WideToUtf8 → AssetPath` 和逆向兼容桥，返回/记录错误；旧接口暂时保留，不把转换失败变成 `""`。
5. 如为了减少误用需要强类型 `AssetPath` struct，**本轮默认不引入**；如果别名造成无法安全审计的误调用，在 Decision Log 写备选与影响面后再确定。

### T3.3 — ResourceMgr 内部 key 和 SystemPath 分层迁移

1. **先迁内部分配 key 的最小闭环**：路径标准化 → `_asset_looktable` → GUID 查找/插入/删除 → AssetRegistry 关联。更改 `WString` key 后，同步所有调用点的 normalize，避免把 UTF-16 转换后的另一个 key 放进 map。
2. 对 `ResourcePoolContainer`、其它 asset path 字典及 watcher dispatcher 关联键采取相同 canonical URI 约定；任何 key 切换必须带双向旧接口 adapter 和 golden 测试。
3. 逻辑 URI 与 native Path 必须在 mount resolution 边界转换；`engine://Materials/...` 绝不能直接交给 `std::filesystem::path` 当真实 OS 路径访问。
4. `SystemPath` 目标 `Path` 用在方法返回、文件/目录 IO 与 file watcher 事件；阶段内如果公共签名改动范围过大，允许旧 `WString` wrapper 与新 `Path` 核心并存，**但要注明仍未彻底迁移的 public API**；不得为了全局类型一致大面积触碰无关 subsystem。
5. 删除/重命名/移动/创建资产和 Mount domain 更新时，必须保持 `_asset_db`、`_asset_looktable`、pool、注册表、AssetBrowser 观察到的一致性；增加对重复 URI / 重复 GUID 的断言或可诊断错误。
6. 文件路径比较需要与 M2 原生 Path 策略保持一致；大小写/Unicode folding 没有确认前不要实现 `std::tolower` 字节级比较。

### T3.4 — Asset 成员与持久化字段逐一迁移

1. **逐字段审核** `Asset::_asset_path`（预期 logical URI）、`_external_asset_path`（可能原生，也可能 URI，须实查）、`_addi_info`（可能外部子资源名称 / EntryPoint 而非路径）；**只有语义确认才迁类型**。
2. 同样核查 ResourceMgr 的 AssetMountDesc：`_scheme` 应是 UTF-8 文本、`_asset_root/_database_path` 应为 native Path；若该配置被持久化，保持 JSON 内容与迁移加载路径。
3. 对 `APROPERTY()` WString 修改必须通过源 header + AiluHeadTool/CMake 代码生成，检查 generated diff；不得手工改 `*/generated/*.gen.*`。
4. 如果旧数据内某字段原有 `WString` 的反射类型标记，不仅比较 JSON 字符串字段值，还要比较 reflection type identity、Editor Inspector/Component Serialization 的读取方式。
5. 只允许内部 UTF-16 → UTF-8 形式改变内存 representation，不得更改旧 document 的字段名、GUID、URI 字符串内容或 JSON escaping 语义；CJK/emoji 序列化需 round-trip。
6. `ProjectDescriptor` 等仍保留 `WString` 的过渡字段，可以在真实序列化验证不足时**暂时保留适配层**；不可强行零 WString 使旧工程无法打开。

### T3.5 — DDC、Artifact、Importer fingerprint 一致性

1. 检查 `AssetArtifactKey` 的 source hash、import setting hash、dependency hash、importer/artifact version；以 M0 旧样本测试 new vs old **相同资产依赖和内容**的 key 是否一致。
2. 若 fingerprint 混入 UTF-16 code unit bytes 而新实现改成 UTF-8 bytes，不能假装 key 稳定；有两种可选决策：**优先复现旧哈希输入**（兼容），或单独版本化重建缓存（有迁移说明/测试），由执行机记录证据。
3. 检查源文件指纹、subasset identity、Hot Reload dependency index 与回写数据库路径，防止“首次加载正常但二次扫描失效”。
4. 旧 `.almesh` sidecar 等持久数据不可当普通缓存删除（参考 `Doc/architecture/asset-system.md`），清理仅限测试 fixture 内的可丢弃 DDC。

### T3.6 — Editor/Player/脚本与资源调用方兼容迁移

1. 只改 M3 必需的调用点：Editor AssetBrowser logical URI 展示/点击、Player launch config、ScriptSystem asset reference、Scene start scene、Prefab 引用，必要时保留 `ToWChar` 兼容，但不新增无意义的反复转换。
2. 运行资源生命周期 smoke：Create → Import → Save → Open → Rename/Move → Reload → Delete；观察 GUID/依赖和 on-disk 变化是否与基线一致。
3. 让 `AssetBrowser` 展示中文 URI 名称；不得让 ACP 路径转 `std::filesystem::path` 使中文文件丢失。
4. 若某插件/Editor 模块暂时未迁至 UTF-8，转换应只在该 API 入口完成；在 `progress.md` 标识延后到 M4/M5 的具体模块。

### T3.7 — 阶段验收与回退点

1. 为代表性资源建立独立 `Test/AssetPathSmoke.cpp` 或复用已存在的资产 smoke，明确 baseline before/after 不变量。
2. 执行全部 AST cases、本阶段相关原有 smoke、`cmake --build --preset build-debug`；记录失败 target、退出码和 commit SHA。
3. 修改后与 M0 snapshot 做可机器比较的导出报告：GUID、URI、AssetRegistry handle、依赖、source、DDC key；允许 file timestamps 不同，**绝不允许丢资源或无解释键漂移**。
4. 只有所有场景重新打开、重复导入、热重载、孤立/缺失路径错误分支都通过，才能把 M3 标为 `PASSED`。若运行环境无 Editor/Player，保持 `BLOCKED` 不进入 M4。

## Validation — explicit case IDs

| ID | Fixture / 操作 | 必须成立的不变量 |
|---|---|---|
| AST-01 | `engine://`, `editor://`, `project://` | 各 domain 与当前 mount 解析一致 |
| AST-02 | UTF-8 中文/日文/emoji URI | 查找与实际文件一致、无转码损失 |
| AST-03 | 相同 URI 的相对/绝对表示 | 仅既有语义允许的别名合并，不创建重 key |
| AST-04 | 原 AssetPath → key → GUID | 迁移前后 GUID 全量相等 |
| AST-05 | AssetRegistry handle/revision | 重载发布与稳定引用语义不变 |
| AST-06 | 旧 assetdb/.alasset | 无迁移即可加载，key/字段/GUID 不缺失 |
| AST-07 | Scene/Prefab/ProjectDescriptor 旧文件 | 资源引用仍可解析，反射生成一致 |
| AST-08 | Asset Create/Save/Rename/Move/Delete | 每操作查找、磁盘文件、依赖关系一致 |
| AST-09 | Sub-asset identity | owner GUID / subasset GUID 保存且可重载 |
| AST-10 | SourceFingerprint/DDC artifact | key 相同或经过明确版本化迁移；不能 silent stale |
| AST-11 | File watcher reload | 改动/删除/恢复可命中资源，重载次数合理 |
| AST-12 | 旧文档 UTF-8 round trip | CJK/emoji 内容和字段名不变 |
| AST-13 | Editor Browser / Player startup | 中文项目/资产能定位打开；失败可诊断 |
| AST-14 | Debug full build + 原有 asset smoke | 无源码/链接/API 破坏，无用户目录额外改写 |

## Acceptance Criteria

- [ ] AST-01..14 均有真实 fixture 与运行命令、结果及证据路径。
- [x] `AssetPath` 与 `SystemPath` 有明确 canonical 表示；旧公共调用通过受控 adapter 可过渡。
- [ ] 同 URI/同内容在迁移前后的 GUID/依赖/Identity 不变；DDC key 变化必须解释并版本化验证。
- [x] 旧 `.alasset`、Scene/Prefab/Project 配置能打开，generated reflection diff 已审查。
- [ ] 资源热重载、重命名移动、sub-assets、Editor Browser/Player 测试都通过，否则标记 `BLOCKED`。
- [ ] M3 diff 不包含无关重构；`progress.md` 记录回退点和 M4 未迁移边界。

## Decision Log / Surprises & Discoveries / Known Follow-ups / Outcomes / Resume Protocol

为每个 key/序列化兼容决策写 `D3xx`：`旧语义 → 新语义 → 迁移策略 → golden 结果 → 可回退提交`。异常必须记录 `file:line, current behavior, sample URI/GUID, observed output`；不把“推测稳定”记作事实。恢复只读 README、progress、本文件及本阶段受影响的少量文件。**任一 AST 用例无证据，M3 不可 PASSED，也不得启动 M4**。

## D301 — Legacy key baseline and prerequisite gap (2026-10-23)

`AssetPathSmoke` calls the existing ResourceMgr implementation; its successful run is a key baseline,
not migration acceptance. Logical normalization preserves interior duplicate separators, dot segments
and trailing separators; scheme matching is case-sensitive. M2 logical normalization must not replace
this behavior without a separately verified compatibility decision.

Current flow: input → NormalizeAssetPath → _asset_looktable → GUID → _asset_db → AssetRegistry handle;
GetResSysPath resolves schemes to configured roots. RegisterAsset normalizes before lookup insertion;
SaveAssetDB writes the normalized wide URI as UTF-8. RenameAsset/MoveAsset update registration and pool
keys; their shown implementations do not themselves rename disk files, so lifecycle testing must trace
the Editor operation too. The FBX source cache key already converts the system path to UTF-8, but no
actual DDC equality test has been performed.

M0's synthetic JSON is not a replayable legacy project. Its cache key is a placeholder and runtime
snapshot rows remain NOT RUN. This violates this milestone's explicit prerequisite. T3.1 is BLOCKED
pending an isolated real baseline; T3.2–T3.7 are TODO. All migrated-asset acceptance remains NOT RUN.
No production key semantics or persistent data were changed.
## D302 — Real CPU baseline and staged key migration (2026-10-23)

D301's missing replayable baseline is resolved for the Script/CPU project path by
`Fixtures/replay-project` and `AssetMigrationSmoke`. The old GUID/URI, document bytes and actual DDC
key/payload are compared in replay; source timestamps are restored in a temporary copy because the
existing dependency hash includes last_write_time. Scene/Prefab/import/watch/live coverage is still open.

The ResourceMgr URI index and runtime pool now encode UTF-8 keys, preserving old key spelling and
raw runtime IDs. AssetPath aliases String and SystemPath aliases Path. Named strict URI APIs reject
invalid sequences/NUL/native syntax/root escape; legacy wide interfaces remain compatibility paths.
Rename/Move now retain the AssetRegistry slot rather than unregister/recreate it; duplicate URI
registration cannot steal another GUID. No persistent schema or artifact version change was made.
See `m3-validation-report.md` for the partial AST coverage and exact observation values.
## D303 — Asset fields and mixed external-source compatibility (2026-10-23)

_asset_path is UTF-8 AssetPath and _addi_info is UTF-8 mesh/shader text. AssetPathWide is an owning
strict compatibility conversion; GetAssetPath/GuidToAssetPath return stable UTF-8 references. Asset
has no APROPERTY metadata, so this changes no reflected schema. Project/document reflected fields
and generated files are unchanged. _external_asset_path remains wide because existing handlers mix
source URI and native paths; separating that meaning is required before a later type migration.

The original Script project/assetdb/document/DDC oracle still matches. A legacy runtime://script key
revealed that strict URI parsing must not reject an exact registered canonical key; GetAsset(StringView)
now tries the exact index first. The regression failed before this repair and passes afterward.
T3.5 inspected fingerprint/hash/subasset inputs and retained versions; CPU .almesh/cache checks pass.
T3.6 adds actual Unicode audio import/save/disk rename+move/reload/delete checks; live acceptance is open.


### D304 - Persistent embedded material identity (2026-10-24)

Persist new local GUIDs; retain old local IDs verbatim. Source UID and binding metadata only reconcile identity.
Legacy document version 0 uses name/binding matching; version 1 trusts actual source UIDs. Importer version 4
invalidates old DDC while optional artifact section 20 preserves old version-3 payload readability.
See m3-fbx-material-identity-investigation.md for implementation, limits and validation evidence.

## M3 user acceptance — 2026-10-24

Status: **PASSED**, following the user's explicit instruction “M3标记通过”. This decision supersedes earlier
BLOCKED/IN_PROGRESS milestone states and accepts the current implementation with the following follow-ups.
It does not turn unexecuted checks into successful test results; historical results and unchecked original criteria
remain as an evidence record. No additional source changes or tests were performed for this status update.

Accepted evidence includes legacy replay and asset inventory, UTF-8/native-path and asset lifecycle smoke tests,
persistent FBX material identity and cold/warm/forced cooking tests, PIX-on cold/warm/repeated normal-close and
PIX-off runtime exit checks, and the full Debug build. Exact commands and evidence remain in the validation reports.

Deferred follow-ups (not blockers to this user-accepted M3):
- Editor FBX reimport -> save scene -> close/reopen material-reference acceptance.
- Full AssetBrowser interactive import/save/rename/move/reload/delete matrix beyond existing smoke coverage.
- Consolidated AST-01..14 evidence/diff/compatibility review and remaining-boundary documentation cleanup.
- Chinese glyph rendering remains outside the current scope, as previously requested.
- Direct RequestExit completion-notification synchronization remains an independent runtime follow-up.

Next milestone: M4 / T4.1, still TODO; no M4 implementation was started by this acceptance update.