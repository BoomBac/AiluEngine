# M2 — Runtime Manifest、Loose-File Stage 与可搬迁包

**Prerequisite**: M1 CPU-only closure and embedded-material owner validation are complete. The independent no-DX12 device oracle is explicitly deferred by user authorization and remains open in `progress.md`; this exception does not record M1 as fully PASS. **Deliverable**: 给定已构建 Player 二进制 + M1 closure，可生成并运行独立 Loose Package；不再由 CMake `copy_directory(Engine/Res)` 决定全部资源。**Do not start M3 until M2 PASS.**

## Purpose

实现真正的发布输出层：唯一 Manifest 描述资源身份和 payload 相对路径，Player 的 Runtime resolver 消费 Manifest；Stage 仅复制已收集的项目资源、必要引擎运行文件与依赖 DLL，始终在临时目录操作并在成功后替换上次成功包。解决测试用 `package_player` 全量复制和无 Project 资源的核心不足。

## Scope

- `Manifest v1`（read-only）；GUID/type/domain/logical URI -> relative file (+ content hash, size, subasset mapping)。
- 兼容式 Loose Payload：首阶段尽量使用**现有 Asset Document/sidecar/原始外部资源的最小闭包**，暂不重写所有 Loader。
- PackageBuilder：目标安全性校验、binary/runtime dependency staging、manifest/file verification、final commit 与回滚。
- Runtime mount + ResourceMgr 从 Manifest 建立资源元数据/URI 解析；Player 按 GUID/逻辑 URI 加载 startup scene；不回写 source AssetDB。
- Engine 支撑资源显式 allowlist/特殊规则；Developer 包允许携带所需 HLSL/DXC，Release 收敛放到 M5。
- Package 路径迁移与临时目录构建、故障/取消恢复。

## Non-goals

此阶段不要求所有 Texture/Mesh JSON 变为最终二进制，也不宣称完整 Shader Variant 剔除、不做 archive/压缩；不实现 Editor Build 窗口（M4）。

## Architecture Constraints

- **单一发布索引**：Manifest 是发布文件唯一真相；不要同时写一份独立维护、会与 Manifest 失步的发行 AssetDB。允许在内存中将 Manifest 记录投影为现有 `ResourceMgr` metadata/Asset entry。
- **GUID identity**：主资产 GUID 不变。Subasset GUID 提供 `{owner_guid, selector}` 或等价映射；如果 Runtime 初始化需要 IndexSubAssets(document)，必须确认可用文档确实进入包。
- **安全读取**：manifest relative path canonicalize 后必须仍在 `Data/` 内，拒绝绝对盘符、`..` traversal、路径大小写碰撞、逃逸 symlink/reparse points；路径规范应兼容 Windows 不区分大小写。
- **只读包**：ResourceMgr 在 packaged mode 禁止保存/修改 AssetDB/运行时 cook；运行时日志/缓存/存档转用户可写目录（M0 已定边界）。
- **兼容 payload 保全**：Texture/Mesh doc 依赖的 FBX/PNG 等源文件若 Loader 仍需要，应一并 Stage；不能只复制 `.alasset`。持久化 `.almesh` sidecar 不是可丢弃 DDC，必须保留。
- **输出失败不破坏旧包**：构建在 output 同磁盘的 staging sibling 目录完成；完成后验证，Windows 文件锁造成无法替换则 fail/保留旧包并诊断。
- **Engine 支持资源不是 Project Closure 的一部分**：内置 Shader、Font、Noise、fallback Texture 等可能直接用路径加载，建立独立 `RuntimeSupportFiles` 策略并可验证；不得误认为所有 Engine/Res 都有 GUID。

## Baseline

- `Player/CMakeLists.txt` 通过 `package_player` `rm -rf` package directory + `copy_directory` 整个 `Engine/Res`；Player 配置与启动场景硬编码。
- `ResourceMgr::Initialize` 创建三个 domain mount，`LoadAssetDB` 支持 GUID/path/type 元数据读取并 lazy load；`GetResSysPath` 对 engine/editor/project 做字符串 URI 映射。
- `ResourceMgr::IndexSubAssets` 会解析 SpriteAtlas；嵌入材质在加载 Mesh 时注册，可能不是独立路径。
- 多处系统内置资源通过 `GetResSysPath(L"Shaders/...")` / `Shader::Create()` 加载，不属于项目引用闭包。
- M0 应已实现 `engineRoot/projectRoot` read-only runtime bootstrap；M1 已生成稳定 BuildGraph。

## Target Outcome

示例输出（名字/布局可以略调，但必须稳定、相对、可用）：

```text
<Project>/Build/Windows-x64/windows_development/
  Player.exe
  Engine.dll
  player.json
  <required runtime dlls>
  Data/
    manifest.json
    Engine/
      <runtime support files, HLSL in development if needed>
    Project/
      Scenes/main.almap
      Materials/character.alasset
      Models/character.alasset
      Models/character.almesh  # if durable sidecar
      Textures/character.alasset
      Textures/character.png   # if compat loader needs source
  BuildInfo.json
```

`Player.exe` 复制到另一个目录后仍能解析 scene/material/mesh/texture GUID 并完成真实渲染；包内没有 `.ailuproject` 源路径、Editor/Res、无关 TestScene、非必需 source asset；输出包可使用只读属性；非零失败不能污染上次成功包。

## Relevant Files

- `Player/CMakeLists.txt`, `Player/Src/PlayerApp.cpp`, `Player/player.package.json`, `CMakePresets.json`。
- `Engine/Src/Framework/Common/ResourceMgr.cpp`, `Engine/Inc/Framework/Common/ResourceMgr.h`, `Engine/Src/Assets/AssetDocument.cpp`, `Engine/Src/Assets/AssetHandlers.cpp`。
- `Engine/Src/Project/{Project,ProjectManager}.cpp`, `Engine/Inc/Assets/AssetRegistry.h`, `Engine/Inc/Assets/AssetArtifact.h`。
- `Engine/Src/Render/{Shader.cpp,...}`、`Engine/Src/Framework/Script/ScriptSystem.cpp` 及 Runtime support file 的实际读取点。
- M1 新增的 `BuildGraph`、`BuildProfile`、`Test` fixtures；新增 `PackageManifest`, `PackageBuilder`, `RuntimeManifest` 文件。

## Milestones

当前执行 **M2**，任务顺序：M2.1 stage file plan → M2.2 manifest/runtime resolver → M2.3 staging/rollback → M2.4 真实可搬迁包。验收通过后进入 M3。

## Manifest v1 Contract

例子（GUID 用示意值，不得实际使用这个演示 ID）：

```json
{
  "version": 1,
  "buildId": "local-001",
  "platform": "windows_x64",
  "startupSceneGuid": "11111111-1111-1111-1111-111111111111",
  "assets": [
    {
      "guid": "11111111-1111-1111-1111-111111111111",
      "type": "Ailu::SceneManagement::Scene",
      "logicalPath": "project://Scenes/main.almap",
      "payload": "Project/Scenes/main.almap",
      "size": 1632,
      "hash": "sha256:...",
      "format": "document-v1"
    }
  ],
  "subAssets": [],
  "runtimeSupportFiles": []
}
```

- Manifest JSON schema version 与各 payload format version 分开。大小/hash 是针对**最终 staged bytes** 而非源时间戳。
- `startupSceneGuid` 从 ProjectDescriptor/选定 Profile 的启动场景经 AssetDB 得出；不能把示意 GUID 硬编码。
- `type` 必须使用 Engine 现有反射类型系统认可的 type token；上面的字符串仅示意，实施时运行现有序列化查询确定实际名字。
- `payload` 相对于 `Data/`，不允许绝对或 parent traversal；`logicalPath` 保持 GUID 对应的 engine/project URI。
- 兼容 asset 可能需要若干 sidecar/source 文件；Manifest 应明确记录 `files[]` 或 sidecars，而不是只记录主 doc。Payload `format` 可为 `document-v1`, `artifact-vN` 等。
- runtimeSupportFiles 记录独立的 engine 固定路径依赖（可在 `Data/Engine`）；不能通过把一个支持文件伪造成 project GUID 来回避分类。

## Implementation Steps

### M2.1 — 按 BuildGraph 规划文件清单

1. 将每个 package-required asset 映射为 `AssetPackageFiles{primary_document, source_sidecars, runtime_artifact?, metadata}`；首版可以按 type 分支显式枚举，禁止不加检查直接复制其父目录。
2. 对含外部路径的 Texture/Mesh/Audio/Script，解析文档中 `file`/source URI 并标记是否运行时必要。若当前 Handler 在加载时仍读该 source，**必须**复制它；Importer 迁移 M3 后再收敛。
3. 检查 Mesh 的持久化 `.almesh` sidecar；预览/Thumb cache 是 Editor-only，不进入包。
4. 引入 `RuntimeSupportFiles` 小表：首版 Development 可按明确目录策略包含 Engine shaders 和有关 include、字体/内置纹理/noise；每一条应指出实际运行时加载者。不能复制整个 `Engine/Res` 当作最终实现。
5. 对 Runtime DLL：从现有 CMake post-build / import table / 动态加载调用收集候选，初期保守保留真正依赖，M5 再实施精准审计；禁止丢失 `Engine.dll`、必要 DXC/FSR/插件 DLL 导致启动失败。
6. 生成 `stage-plan.json`，记录 copied/skipped/reason/destination，提前查重复目标相对路径和大小写碰撞。

### M2.2 — Manifest 写入与 Runtime Resolver

1. Manifest writer 从 M1 graph + stage-plan 生成 deterministic entries；排序和版本校验，使用独立小型 parser 测试。
2. Player 读取 `player.json` 中 `manifest: Data/manifest.json` 与 `assetMode: manifest_v1`（M0 legacy mode 保留用于兼容测试）。在 Engine Runtime mount 初始化之前加载并验证必要头字段。
3. 在 `ResourceMgr` 现有注册/读取层增加 `LoadRuntimeManifest` 或一层 adapter：以 manifest 的 GUID/path/type 注册 Asset metadata；不要为 Player 在磁盘上重新生成一个可变的 `Library/AssetDatabase.json`。
4. 根据 Manifest `logicalPath` 与 `payload` 做一次受约束解析；已存在的 `GetResSysPath` 通常可映射为松散目录，此路径不匹配时使用 manifest locator 作为特例；避免彻底替换所有 handler 实现。
5. 对 sub-asset，确保 `AssetRef` 按 sub GUID 能解析到 owner+selector；支持 SpriteAtlas、Mesh embedded material，且不会在发布模式被另一次注册改变 GUID。
6. Scene 启动优先通过 startup GUID 找到 manifest path，再用现有 SceneMgr 进入；`SceneMgr::OpenScene` 失败必须 fail init，不可悄然回退到默认场景。
7. 尽量把 manifest reader 和 path verifier 的单元测试放 CPU-only，不依赖图形初始化；还须有真实 Player 集成用例。

### M2.3 — Staging / commit / rollback

1. 输出根来自 `Project::_build_directory`，目标相对 `<Build>/Windows-x64/<profile>`；检查 profile/config segment 不能含目录穿越，canonicalize 路径。
2. 使用与最终目标**相同卷**上的 sibling staging，比如 `<Build>/Windows-x64/.stage-<build_id>`。构建中除日志外不触碰现有 `<profile>` 目录；大文件拷贝错误立即 fail。
3. 复制二进制、依赖 DLL、runtime support、required assets、player.json、manifest、BuildInfo；复制后逐文件计算内容 hash 与长度。
4. Verify：manifest startup GUID 存在、所有 package-required entries/sidecars 存在、资源引用能解析、没有包外路径、每个 staged payload 的 size/hash 匹配；记录目录树与大小。
5. Commit：先将旧完整包备份为受控 `.previous-<id>`，再将 staged 包重命名为目标；任何失败尝试将旧包恢复，保留可检索的失败报告，避免“目标为空但报告成功”。若目标被正在运行的 Player 锁定，明确 fail 不覆盖。
6. `--clean`（若在此阶段内部测试）只能清理安全的 staging/已确认受控生成目录，不得从未知任意 `outputDirectory` 做递归删除。
7. 把 CMake `package_player` 保留为 legacy 兼容或标记 deprecated；新部署只通过 PackageBuilder，不再依赖其 `rm -rf/copy_directory` 全量逻辑。

### M2.4 — 用真实样例构建和隔离验证

1. 使用 M1 fixture 扩展真实 Render Scene，至少包括：Mesh+Material+Texture、Sprite/SpriteAtlas（可作为次要 scene）、Camera、Shader、Script（若最小工程支持）。
2. 运行 Stage 生成独立包；先验证 manifest/hash/文件闭包，再把整个目录移到与仓库无关的另一个路径/盘符（若有条件），从任意工作目录启动。
3. **隔离判据**：移除源码路径可见性（至少重命名/临时不可达），禁用/重命名开发期 `Library` 路径，不依赖 `PATH` 指向开发机器额外 DLL。测试时不要破坏实际用户源目录。
4. 使用 ProcMon/文件访问追踪（如环境可用）验证没有访问原 `Engine/Res` / `Project/Assets`；最少基于日志和 manifest resolver 断言实际加载文件均位于包。
5. 故意删除一个 `Data/Project/Textures/*.alasset`、一个 Engine shader、一个 runtime DLL；分别验证构建校验/启动诊断，不可虚报成功。
6. 运行第二次 Stage 且故意制造拷贝失败；输出的旧成功包仍能启动，失败 report 可查。

## Validation Matrix

| Scenario | Required result |
|---|---|
| M1 closure + binaries -> Stage | Manifest 中只有需要的 project assets 和显式 support files |
| 不同路径/cwd 启动 | Player scene 实际打开并完成可观察的帧渲染 |
| 只读 Data | Player 仍可运行，资产/manifest 未被写回 |
| 明确删除 source/sidecar | `MISSING_PAYLOAD` 或等价具体错误，无隐式回退到开发源目录 |
| Manifest 重复 GUID/type mismatch | 启动拒绝，给出 GUID/type |
| path=`../outside` / absolute path | 包装器和 Reader 都拒绝 |
| 中途 stage 错误或取消 | 最新成功包保持完整 |
| 同时存在 repo 的完整 Engine/Res | 仍必须通过 manifest/受控 runtime support 加载，不能回退到源码 |

## Acceptance Criteria

- [ ] 版本化 Manifest 能表示 asset GUID、逻辑路径、真实 payload/sidecar、subasset owner、内容完整性。
- [ ] Player 不读开发期 AssetDB/Library，所有 required project assets 从 package 解析。
- [ ] Scene/Material/Mesh/Texture 等真实可运行样例完成启动和至少一帧渲染；测试覆盖物理迁移/任意 cwd。
- [ ] M1 closure 以外 project assets 不进入包；`Editor/Res` 及不需要的 test scene 不进入包。
- [ ] 漏资源、Hash 错误、路径穿越、重复 GUID 都 fail-fast；诊断包含 asset identity。
- [ ] Stage/Verify/Commit 失败不破坏上一份成功 package；`--clean` 没有危险删除路径。
- [ ] M0/M1 测试不回归；`progress.md` 包含真实测试日志、包路径、tree/hash、PASS。

## Failure Modes / Important Notes

- **仅复制 Document、丢掉外部原始数据**：当前 Texture/Mesh Loader 仍可能重新解码原始文件；compat stage 必须收集 source/sidecar。
- **把 Bundle 当 AssetDB 的持久替代**：允许 Runtime Manifest -> 内存 Asset metadata，但不要双文件持久状态。
- **忘记 Engine 内置 `Shaders/` 等路径加载**：M1 的 project graph 不覆盖 engine runtime support；明确一份 audit 清单。
- **把包只放另一个子目录却让源码仍可读**：这不足以证明可搬迁；必须尝试隔离源路径。
- **依赖系统 DLL 和注入 DLL**：首版白名单只是过渡，真正 Release audit 留 M5。

## Current Milestone

M2 — Loose Package；M1 CPU closure 已通过，no-DX12 oracle 按授权 deferred；M2 仍需独立完成全部验收。

## Progress

只在 `progress.md` 记录 staged 文件类型、runtime resolver 实施进度及测试状态。

## Decision Log

Manifest adapter、subasset owner resolver、Windows stage swap/backup 策略必须记录。

## Surprises & Discoveries

记录额外必须 Stage 的 HLSL、sidecar、runtime DLL 和动态加载路径。

## Validation

保存实际打包目录/tree/hash，搬迁启动日志，渲染证据，以及故障注入后的旧包完好性校验。

## Known Follow-ups

M3 执行真正的 Cooked Payload 与源资源收敛；M5 最终 Runtime DLL/Shader 审计。

## Outcomes

M2 所有 Acceptance 通过后，写 M2 PASS 并解锁 M3。

## Resume Protocol

只读 README、progress、M2；先复测最新包能脱离源目录启动，再继续缺失文件或 manifest 问题。
