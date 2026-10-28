# AiluEngine 轻量 Build Pipeline — ExecPlan

> **Status**: In progress — M3 PASS; M1 no-DX12 device oracle explicitly deferred  
> **Baseline**: `BoomBac/AiluEngine`，GitHub `master`，审阅时间 2026-10-21；执行前以当前本地提交重新核验。  
> **Target**: Windows x64 / DX12；以 Standalone Loose-File Package 为最小发布单元。  
> **Audience**: Codex / Claude / 轻量执行模型；按里程碑独立实施和验收。  
> **Files**: `README.md`（全局契约）、`progress.md`（唯一状态源）、`m0-*.md` ~ `m5-*.md`（当前阶段细节）。

## Purpose

把历史测试用 CMake `package_player` 升级为可供真实项目发布的**轻量、现代、可自动化** Build Pipeline。项目配置决定场景与资产，静态依赖扫描决定打包范围，DDC/Artifact 提供可复用缓存，Player 只消费可移动、可验证的产物；Editor 和 CLI 使用同一构建实现。

## Scope

- Windows x64 Development/Release；项目级 Build Profile、启动场景、显式附加资源。
- 明确 Build / Validate / Collect / Cook / Stage / Verify 等职责；先 Loose Files，后期才考虑 Archive。
- 独立 Player bootstrap、文件/资源 mount、GUID/逻辑路径解析、运行时读写边界。
- CPU-only 静态依赖闭包；资源缺失、引用链、动态引用白名单/附加列表。
- 兼容性打包 -> 按资源类型渐进式 Cooking；复用现有 DDC、AssetArtifactKey 与 AssetRegistry。
- CLI、Editor 构建入口、可选独立 C# 桌面前端、取消、结构化报告、自动 smoke/regression、失败回滚与可重复构建。

## Non-goals

- 此轮不做多平台抽象/移动端主机端；不做通用分布式构建、远程 DDC、Pak/VFS、增量热补丁、CDN、签名商店安装包。
- 不整体重构 RHI、RenderGraph、ECS/Scene Serializer、AssetRegistry、插件系统、JobSystem。
- 不一次性把所有 JSON 转二进制；不在没有可验证 Shader 编译产物前删 HLSL/DXC。
- 不自动发现所有 Lua 字符串拼装的动态资源路径；由配置与明确诊断承担该边界。
- 不以压缩比或极限构建性能为首版目标；**正确、可独立运行、能明确报错**优先。

## Architecture Constraints

1. **依赖方向**：`Editor -> BuildCore/BuildTool -> Engine Asset/Core`；`Player -> Engine Runtime/RuntimeManifest`。Player 不链接 Editor/BuildTool；Engine Runtime 不 include Editor 具体类。
2. **一个 GUID 身份体系**：复用 AssetDocument、AssetRegistry、GUID/sub-asset 语义。**不要新造平行 AssetDatabase**；发行 Manifest 是只读发布索引，不是源资产数据库。
3. **运行时绝对路径隔离**：包内配置只能表达 EXE 根目录相对路径或逻辑路径。禁止部署路径包含构建机源树、`.ailuproject` 的绝对目录、OneDrive/GDrive 用户目录。
4. **构建副作用隔离**：BuildTool 不触发 Editor 正常保存/运行时自动重写源资源；只读扫描，临时/缓存/产物进明确目录。发布 Player 默认不执行 Importer/保存 DDC/修改 AssetDB。
5. **DDC 不是 Package**：`AssetArtifactKey(source/import/dependency/importer/artifact)` 继续表示派生数据；另以 cook key 表示平台化的最终 payload。缓存命中必须校验版本、文件完整性、完整输入集合。
6. **依赖语义分离**：`EAssetDependencyType::{kRuntime,kBuild,kBuildAndRuntime}` 的“更新/缓存失效语义”不直接代表发布闭包；发布期明确区分 package-required、build-input-only、optional/dynamic。
7. **兼容路径**：已经支持 JSON、文件 sidecar、HLSL/DXC 的 Player 运行时加载不强制一次性改完。按资源类型逐步迁移，发布模式对不支持/不可控源文件应 fail-fast，不得静默缺资源。
8. **原子产物与回滚**：构建到唯一 staging 目录；验证成功后再替换输出指针/目录。删除只限于**经过 canonicalize 验证且处于项目 Build root**的构建产物路径；`--clean` 绝不能删任意用户目录。
9. **可取消/可恢复**：取消仅在安全点生效，不能无约束杀线程；构建阶段均可重新运行；任何失败不覆盖最后成功的产物。
10. **稳定接口最少**：首版优先函数/小结构体与少量服务，不建立大型插件式 Task Graph、通用 Service Locator、全局事件总线；明确以后才需要的扩展点。
11. **编码风格**：变量 `_lower_snake_case`（成员），局部 `lower_snake_case`，静态变量以 `s` 起始，常量以 `k` 起始后用驼峰，类/函数 CamelCase；建议 160 列格式化；不以风格为由全文件重排旧代码。
12. **反射与兼容**：如新加 `ASTRUCT/APROPERTY`，按仓库现有反射生成链补齐 generated 文件；配置版本化，读旧项目时提供默认值，不随意破坏已有 `.ailuproject`。
13. **执行边界**：`BuildCore` 的采集/规划和部分 Cook 必须可在 `cpu_only` 下运行。不得为了扫描依赖调用 `SceneAssetHandler::Load`、加载 GPU 纹理或初始化 DX12。

## Baseline

### Repository Audit（已静态检查，未编译验证）

| 位置 | 观察 | 风险 |
|---|---|---|
| `Player/CMakeLists.txt` | `package_player` 复制 Player/Engine/DXC/FBX/PIX DLL + 整个 `Engine/Res`；先 `rm -rf` 打包目录 | 与项目资产无关、非增量、失败可能破坏旧包 |
| `Player/player.package.json` 与 `PlayerApp.cpp` | `resourceRoot: Engine/Res`，启动 `WaterTest/empty_scene.almap`，仅静态配置路径 | 硬编码测试项目，不支持项目构建配置 |
| `PlayerApp::Initialize` | 通过默认 `Application::Initialize(desc)` 进入 Engine；默认 `ApplicationInitContext::_project_file_path` 为空 | 当前 `Application::Initialize` 强制 `OpenProject`，潜在失败 |
| `Application.cpp` | 初始化过程中 `ProjectManager::OpenProject`、`ResourceMgr::ConfigEngineResRoot(GetAiluRoot()+Engine/Res)` | 覆盖 Player 自己设置的资源目录、可能依赖编译时 `AILU_SOURCE_ROOT` |
| `ResourceMgr.cpp` | engine/editor/project 3 个 mount；`LoadAssetDB` 从固定 `assetdb.alasset`/`Library/AssetDatabase.json` 加载 | 打包资源索引和只读 mount 需要明确接入；`kRuntime` 枚举目前无 scheme mapping |
| `AssetDocumentHeader` / `AssetRegistry` | 已有 `_dependencies` 与 registry dependencies | 可复用但并不覆盖场景所有实际引用 |
| `SceneAssetHandler::Save` | Header 内明确追加的引用主要为 Environment 的 texture | 与 Scene `Load()` 使用的 mesh/material/script/animator/sprite 引用不对称 |
| `PrefabAssetHandler::Save` | 已采集 script/mesh/material/animator/sprite | 可借鉴但仍需检查嵌套 prefab、probe/音频/其它序列化组件 |
| `AssetArtifactKey` / `DerivedDataCache` | source/import/dependency hash + 版本；缓存读写有校验 | 可用于增量 cook，但不应直接视为 Runtime Payload |
| `EditorLayer.cpp` / `EditorTaskService` / `EditorProgressService` | 现有按钮执行 `cmake --workflow --preset package-player-*`，任务/进度设施可复用 | 编辑器只需接新 CLI/Build 服务，不再复制一套日志/进度系统 |
| `ProjectDescriptor` / `ProjectSettingsEditor` | 描述符已有 `_startup_scene`, `_build_directory`，编辑器 Settings 当前偏 Layers/Tags | 要引入 Project Build Profiles UI，而不是改坏已有通用设置 |

审阅来源：[`github.com/BoomBac/AiluEngine`](https://github.com/BoomBac/AiluEngine)。工作树和后续提交可能与上述观察不同；M0 首先执行重新审计，任何差异写入 `progress.md`。

## Target Outcome

给定一个 `.ailuproject` 和 Build Profile，可从 `AiluBuild` 或 Editor 发起构建，获得一份**无需引擎源码目录、Editor、开发期 Library、系统环境变量**的 Windows x64 游戏目录。仅包含指定场景及资源依赖（加显式附加资源），不会误带 `Editor/Res`；修改单个资源触发可解释的增量行为；无变化重复构建不会重做 Cook；失败不会破坏上一份成功包。Release 在隔离目录可启动、加载场景、渲染、退出，并生成机器可读报告。

## Architecture — minimal contracts

```text
AiluBuild.exe, Editor, or optional C# UI
  -> BuildRequest / BuildProfile
  -> ValidateProject / SnapshotInputs
  -> CollectAssets (CPU-only, GUID closure)
  -> CookAssets (first compat copy, then reusable DDC -> payload)
  -> StagePackage (manifest + dll/exe + only required runtime files)
  -> VerifyPackage (manifest + dependency + optional boot smoke)
  -> CommitPublishedPackage (atomic-ish + rollback)

Player.exe
  -> player.json (relative, versioned launch config)
  -> Runtime bootstrap (no Editor project assumption)
  -> Manifest / runtime read-only mount
  -> Scene by GUID or logical asset path
  -> existing Runtime Loader / typed handler
```

### Schemas and ownership

- **ProjectDescriptor**：保留 `_startup_scene` 为默认入口（项目级单一真相）；`_build_directory` 只用于输出根。初期 Build Profiles 文件放 `Config/BuildProfiles.json`，不必反射修改 ProjectSettings；仅在确有跨项目共享需求时再抽象。
- **BuildProfiles.json**：`version` + `profiles[] / profiles-map`；平台/配置/场景列表/额外资产/包含策略（兼容或 strict）/输出模式 loose。Profile 的场景列表必须包含 ProjectDescriptor 的 startup scene，除非显式 override。
- **BuildGraphSnapshot**：GUID -> type/source logical path/dependency list/owner guid/requiredness；确定性排序；记录引用链；不持有 runtime Object。
- **Manifest v1**：GUID、类型、逻辑 URI、相对 payload path、内容大小/hash、sub-asset owner/selector（如涉及）、build id、schema version、startup scene；只读版本化。
- **Runtime Mount**：逻辑 `engine://` 与 `project://` 映射到 `Data/Engine`、`Data/Project`；`editor://` 在 Player 不可用。Package 中可有只读 Runtime Manifest 替代需写回的 AssetDB。
- **Output**：`<Project>/Build/Windows-x64/<profile>/...` 是成功包位置，scratch staging 在 `<Project>/Intermediate/Build/<build_id>/...`。仅成功校验后切换；构建过程不在成功包内写文件。
- **Reports**：`build-report.json` / `build.log` / `validation.json`；JSON 结构稳定并包含失败阶段、诊断资产链、计数、耗时、cache hit、文件/hash。报告路径与包同步管理；失败报告写入 `Saved/BuildReports/`。

### Minimal API (illustrative; align with existing Ailu types)

```cpp
struct BuildRequest
{
    WString _project_file_path;
    String _profile_name;
    WString _output_directory;
    bool _build_player = true;
    bool _clean = false;
};

struct BuildResult
{
    bool _success = false;
    WString _package_path;
    String _error;
    u64 _asset_count = 0;
    u64 _cooked_count = 0;
    u64 _cache_hit_count = 0;
};

class BuildPipeline final
{
public:
    BuildResult Execute(const BuildRequest &request, IBuildReporter &reporter);
};
```

`IBuildReporter` 只暴露 `OnStage/OnProgress/OnDiagnostic/IsCancellationRequested` 等轻量方法；不 include ImGui/UI/Editor。`AiluBuild` 进程与 Editor 子进程互通基于 stdout JSON line 或 report 文件，避免跨进程指针/回调设计。

## Relevant Files

- Player bootstrap: `Player/Src/PlayerApp.cpp`, `Player/Inc/PlayerApp.h`, `Player/Src/PlayerMain.cpp`, `Player/CMakeLists.txt`, `Player/player*.json`。
- Lifecycle / mounts: `Engine/Src/Framework/Common/Application.cpp`, `Engine/Inc/Framework/Common/Application.h`, `Engine/Src/Framework/Common/ResourceMgr.cpp`, `Engine/Inc/Framework/Common/ResourceMgr.h`, `Engine/Src/Framework/EngineRuntime.cpp`（如实际路径不同先定位）。
- Project: `Engine/Inc/Project/ProjectDescriptor.h`, `Engine/Src/Project/Project.cpp`, `Engine/Src/Project/ProjectManager.cpp`, `Editor/Src/Editors/ProjectSettingsEditor.cpp`。
- Asset: `Engine/Inc/Assets/{AssetCommon,AssetArtifact,AssetDocument,AssetRegistry,DerivedDataCache}.h`, `Engine/Src/Assets/{AssetHandlers,AssetDocument,DerivedDataCache}.cpp`, `Engine/Src/Scene/Scene.cpp`。
- Editor: `Editor/Src/Widgets/EditorLayer.cpp`, `Editor/Src/Common/{EditorTaskService,EditorProgressService}.cpp`, `Editor/Src/Widgets/{OutputWindow,TerminalWindow}.cpp`。
- Build/Test: root `CMakeLists.txt`, `CMakePresets.json`, `Test/CMakeLists.txt`, `Test/EditorTaskServiceSmoke.cpp`, `Test/AssetImportQueueSmoke.cpp`, `Test/EditorProgressSmoke.cpp`。
- Docs: `Doc/architecture/asset-system.md`, `Doc/architecture/editor-runtime-boundary.md`, `Doc/architecture/runtime-lifecycle.md`。

## Milestones

| Order | File | Output / independent acceptance |
|---|---|---|
| M0 | `m0-player-bootstrap.md` | 修复 Player 初始化及根路径；离开源码路径仍能用最小测试数据启动，不强制打开 Editor 项目 |
| M1 | `m1-asset-closure.md` | CPU-only 依赖图/诊断工具；对场景、Prefab、材质/贴图等闭包进行可重复验证，无需 GPU |
| M2 | `m2-loose-package.md` | GUID/逻辑路径 Manifest + staging + 可移动 Loose Package；隔离目录可启动真实样例场景 |
| M3 | `m3-cook-incremental.md` | 复用 DDC、逐类 Cooking、增量 key/失效策略；多种输入变化有可解释的命中率与重建范围 |
| M4 | `m4-cli-editor.md` | 可复用 BuildPipeline/CLI 与 Editor Build Profiles 窗口；结构化进度/取消/报告；CLI 与 UI 逻辑一致 |
| M5 | `m5-release-validation.md` | Release 发行收敛（着色器/依赖/配置）+ 可回滚发布 + 自动验证和完整性能报告 |

**里程碑闸门**：M0 PASS → M1 → M2 → M3 → M4 → M5。即使并行探索后续方案，也不能合并未验收代码到主线并声称完成。每个文件末尾给出了可执行检查表、失败条件和退出条件。

## Global Rules / execution protocol

1. 每轮只打开：本 README、`progress.md`、**当前** `mX-*.md`；遇到跨期知识缺口再定向打开相关历史文件。避免把 6 个 milestone 全塞进轻量模型上下文。
2. 当前阶段先 `git status --short`、记录 commit、目标 build preset/平台、基线编译/测试结果；不覆盖用户未提交改动。使用非破坏方式保存原有 CMake `package_player` 作为临时兼容入口。
3. 每次修改前列出确切目标文件/函数。若发现 repo baseline 与计划冲突，先以现状核实、更新 `progress.md` 的 Decision Log，不暗中改目标。
4. 控制变更范围：每个 milestone 内先走最短路径实现，再补自动/手工验证；测试应验证真正的产物而非仅检查代码路径。
5. 每个 milestone 验收执行：编译指定目标 → 单元/集成测试 → 真实 Player 冒烟 → 文件/输出检查 → 回归 → 记录 Evidence。任何失败必须写为 blocker，不能前进。
6. 若修改公共文件涉及现有自动化与 UI，至少运行受影响的已存在 smoke。除非主动启用，不把外部运行时服务/图形驱动完全可用当成静态单测前提。
7. 禁止无依据硬编码第三方 DLL 列表为完整发行解；M2 可以开发版白名单，M5 应基于实际模块加载路径审计并验证完整性。
8. 不把 `--clean` 指向任意 CLI 传入绝对目录；先解析后核对受控构建根，并为危险路径保留拒绝规则。失败路径保留上一次完整成功包。
9. 工作完成但无法运行图形环境时，只能标记“代码完成/验证阻塞”；不得捏造运行结果。

## Current Milestone

**M3 — Incremental Cook**。状态 `PASS`。M3.1-M3.4 的 CookCache、Texture/Mesh/Animation typed payload、增量失效、Manifest staging 与 source exclusion 已由 focused CPU/package smoke 验证；独立 no-DX12 device oracle 仍按用户授权 deferred，未宣称 M1 全部 PASS。下一阶段为 M4，所有进度和决策写入 `progress.md`。

## Progress

- [x] 静态审阅历史 `package_player` 与关键初始化/资产 API。
- [x] 确立分层目标、接口边界、Milestone 独立闸门。
- [x] M0 Player bootstrap。
- [x] M1 CPU-only Asset Closure 与 embedded material owner 语义。
- [ ] M1 独立 no-DX12 device oracle（deferred）。
- [x] M2 Loose Package。
- [x] M3 Incremental Cook。

## Decision Log

- D-001：Windows x64 先行；首版 Loose Files，Pak/VFS 非本期目标。
- D-002：保留 ProjectDescriptor `_startup_scene`；Build Profile 提供场景列表，严禁双启动场景无解释冲突。
- D-003：资产依赖扫描只读 document；不启动 GPU，不依赖 `SceneAssetHandler::Load()`。
- D-004：DDC 是 Cook 输入缓存，Manifest 才是 Player 发布索引。
- D-005：优先修复 Player bootstrap，再做依赖闭包；Editor 最后接入同一 CLI。
- D-006：按用户明确授权进入 M2；M1 no-DX12 oracle 作为 deferred follow-up 保留，不把 M1 记录为 fully PASS。

## Surprises & Discoveries

- `ApplicationInitContext::_require_project` 已定义，但审阅到的 `Application::Initialize` 仍无条件 OpenProject；不能仅将其设 `false` 就宣称解决。
- `PlayerApp` 预先设置 engine resource root 后，`Application::Initialize` 再次设置；`AILU_SOURCE_ROOT` 使复制后定位格外脆弱。
- Scene 加载实际使用 Mesh/Material/Script/Animator/Sprite 等 GUID；目前 Scene 保存的 header 引用集合不完整。
- `ResourceMgr::GetResSysPath(EAssetDomain::kRuntime, ...)` 显式报无 scheme mapping；发布可复用 engine/project scheme，但不能默默假定 runtime scheme 可用。
- AssetArtifact 目前仅覆盖部分资产类型；不能把“缓存存在”当成“可发布运行时文件已齐”。

## Validation

未运行任何编译、单元测试、可移动 Player smoke；本计划依据 GitHub 静态源码检查。各阶段规定如何获取可复核证据。每个阶段完成后记录命令、exit code、关键输出/文件与截图路径（若确需视觉验收）。

## Known Follow-ups

多平台、Pak/压缩、Shader Variant 细粒度剔除、分布式 Cook、DLC/补丁、Editor 预览构建资源大小、远程 CI 缓存。仅在 M5 全通过后按实际需求开启新 ExecPlan。

## Outcomes

M0 bootstrap、M1 CPU-only closure、M2 Loose Package 与 M3 Incremental Cook 已有实现和验证；当前下一阶段为 M4，状态以 `progress.md` 为准。

## Resume Protocol

**新会话/模型接力**：

1. 打开 `README.md`，读取 `progress.md` 的 `Current Milestone / Blockers / Next Step`。
2. 只加载该 `mX-*.md` 和其中列出的源码文件。执行 `git status --short`、记录 HEAD、核对上一次 Validation 的最后成功测试。
3. 按当前 milestone 的 `Implementation Steps` 从最早未完成项继续。更改关键策略先记 `Decision Log`；新发现记 `Surprises & Discoveries`。
4. 每次结束更新 `progress.md`：已改文件、验证命令+结果、剩余问题、下一条**可直接执行**的动作。
5. 全部 Acceptance Criteria 通过且 Evidence 可复核，才将 `Current Milestone` 推进下一阶段；否则留在原阶段。
