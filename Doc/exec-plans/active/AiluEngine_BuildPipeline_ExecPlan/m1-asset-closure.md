# M1 — CPU-only 资源依赖闭包与构建计划

**Prerequisite**: M0 PASS recorded in `progress.md`. **Deliverable**: 只读、确定性、可独立测试的 Build Asset Graph / Dependency Report。**Do not start M2 until M1 PASS.**

## Purpose

以 Project Build Scenes 和 explicit additional assets 为根，正确获得**必须发布的资源集合**；复用 GUID/AssetDB，而不是简单复制 `Assets` 文件夹或依赖不完整的 AssetDocument Header。任何缺失/坏引用给出可追踪的“从 Scene 到叶子”的引用链；扫描无需加载 GPU/运行场景。

## Scope

- `Config/BuildProfiles.json` v1 最小 schema 与只读解析/默认值；与 `ProjectDescriptor::_startup_scene` 做一致性检查。
- 基于项目 AssetDB 的 GUID -> logical path/type 索引、静态依赖采集器、确定性 DFS/BFS 闭包。
- 覆盖 Scene、Prefab、Material、Mesh、Texture、Sprite/Atlas、Skeleton/Animation、Script、Audio、Widget/Input 等实际引用；明确不支持的类型。
- 明确 `package-required`（会随包发布）与 `build-input-only`（可影响产物但不发布）的区别。
- 处理 sub-asset（如 SpriteAtlas 内 sprite）和 embedded material 的 owner 关系；动态路径处理由 `additionalAssets` 与“严格/警告”策略承担。
- 生成 `build-graph.json` 与 `dependency-report.json`，不触碰源文件、不生成 Player 包。

## Non-goals

不修改场景编辑逻辑、不让所有 Handler 立即新增虚接口、不完成 Cook、不加载材质到 GPU、不推断 Lua 中任意路径；不把 AssetRegistry 中所有当前已加载的资源直接视为发布集合。

## Architecture Constraints

1. `Collect` 只消费已保存的 Asset Documents；对于 Editor 内未保存资产必须报告并拒绝 strict build，或由 Editor 在启动子进程前明确保存（用户可控制）；不可偷偷调用 `SaveAllDirtyAssets`。
2. 不调用 `SceneAssetHandler::Load`；它会实例化 ECS、加载 Mesh/Material，依赖 RenderPipeline/GPU。
3. `AssetDocumentHeader::_dependencies` 可作为线索和兼容优化，但实际覆盖不足；应以“每类 doc 的真实序列化字段”定义统一收集方法。
4. `EAssetDependencyType` 用于更新/构建失效，与 Package Required 不等价。构建图另引入 `EBuildReferenceKind`（如 `kRuntimeRequired/kBuildInput/kOptionalRuntime`），避免篡改旧 Enum 语义。
5. GUID 必须唯一。引用 sub-asset 时在闭包中计入 owner asset 的 payload，而不是凭子 GUID 找不存在的独立 sidecar。
6. 支持循环引用：每个节点访问一次、检测环并记录路径；并非所有引用环都应失败，只有导致序列化/cook 无法处理的非法环才 fatal。
7. 输出集合稳定排序（GUID/type/path），不同线程数和枚举顺序不改变结果。

## Baseline

- `Engine/Inc/Assets/AssetDocument.h`：AssetDocumentHeader 包含 `_dependencies`。
- `Engine/Src/Assets/AssetHandlers.cpp`：`SceneAssetHandler::Load()` 从各类 entity doc 载入 meshes/materials/scripts/animations/sprites；`Save()` 在末尾显式追加 Environment textures，不能保证 Header 全覆盖。
- `PrefabAssetHandler::Save()` 有 script/mesh/material/animator/sprite 遍历，可复用思想，但须补 probe、嵌套 prefab/脚本引用等。
- `ResourceMgr::LoadAssetDB()` 读 `assets[]` 的 guid/path/type，注册 asset metadata（此阶段无需完整对象加载）；`IndexSubAssets()` 已支持 SpriteAtlas，Mesh embedded materials 另有运行时注册逻辑。
- `AssetRegistry::SetDependencies` 在 reload 时消费 Header，不代表全部 Scene 静态/动态依赖都已归档。

## Target Outcome

对一个测试项目，从任意 Build Profile 的 `scenes[]` 出发，生成**闭包完整、重复运行 byte-stable**的 `build-graph.json`；人工删除任何一个必需贴图/材质/脚本等资源都能报到具体源头；未被引用的 TestScene/TestTexture 不会混入闭包；CPU-only 模式不创建 D3D 设备。

## Relevant Files

- `Engine/Inc/Project/ProjectDescriptor.h`, `Engine/Src/Project/Project.cpp`, `Engine/Src/Framework/Common/ResourceMgr.cpp`。
- `Engine/Inc/Assets/{AssetCommon,AssetDocument,AssetRef,AssetRegistry}.h`、`Engine/Src/Assets/{AssetHandlers,AssetDocument}.cpp`。
- `Engine/Inc/Scene/Component.h`, `Engine/Inc/Assets/PrefabAsset.h`, `Engine/Inc/Assets/ScriptAsset.h` 与 Audio/Animation/Sprite 相关 document 定义。
- `Test/CMakeLists.txt` 和现有 CPU-only `EditorAutomation` / `AssetImportQueueSmoke`，尽量参照现有 harness。
- 建议新增 `Tools/AiluBuild/` 或 `Engine/Inc/Build/` 中小型 `BuildProfile`, `BuildAssetGraph`, `BuildDependencyCollector` 文件；最终目录按依赖方向择一，不让 Engine Runtime 引用 BuildTool 实现。

## Milestones

当前执行 **M1**，任务顺序：M1.1 Profile/AssetDB → M1.2 类型化引用采集 → M1.3 GUID 闭包与 owner/subasset → M1.4 诊断/CPU-only 测试。全部验收通过后进入 M2。

## Data Contract

```json
{
  "version": 1,
  "profiles": {
    "windows_development": {
      "platform": "windows_x64",
      "configuration": "development",
      "scenes": ["project://Scenes/main.almap"],
      "additionalAssets": [],
      "dynamicReferencePolicy": "warn",
      "packageFormat": "loose"
    }
  }
}
```

- Profile name 不区分 GUI 名称；严格 JSON 类型检查，未知字段决定“warning or error”的稳定规则，记录 build profile schema version。
- 默认 startup 使用 `ProjectDescriptor::_startup_scene`，其值为空则要求 Profile 明确提供 `startupSceneOverride`；非空时必须在 scenes 列表中。避免 Player 使用与构建 root 不同的场景。
- `additionalAssets` 首版接受 GUID 或稳定逻辑路径，路径最终都转换为 GUID；目录通配可后续引入，避免跨平台 glob 差异。
- 动态引用：默认 Development 为警告，Release 为严格错误或必须有显式声明；**不能假装静态扫描已覆盖动态脚本**。

建议结构（只存快照，不引用运行时对象）：

```cpp
enum class EBuildReferenceKind : u8
{
    kRuntimeRequired,
    kBuildInput,
    kOptionalRuntime,
};

struct BuildAssetReference
{
    Guid _guid;
    EBuildReferenceKind _kind = EBuildReferenceKind::kRuntimeRequired;
    String _origin_field;
};

struct BuildAssetNode
{
    Guid _guid;
    String _type;
    WString _logical_path;
    Guid _owner_guid;
    Vector<BuildAssetReference> _references;
};
```

> `origin_field` 例如 `Entities[8].StaticMesh.Materials[0]`，服务于错误定位；由 Build 层解释，不能改变 Editor 原序列化字段。

## Implementation Steps

### M1.1 — Profile 解析和只读 AssetDB 索引

1. 使用已存在 `Project::Load`/ProjectManager 读项目描述（只读模式；勿调用创建目录或保存），加载 `Config/BuildProfiles.json` 并校验平台/配置/场景数量/重复项/URI 安全。
2. 复用已有 AssetDB 的 JSON 结构建 `Guid -> {path,type}` 只读索引；优先复用 Engine 现有解析，如果 `ResourceMgr` 需要完整 engine 初始化，新增仅元数据读取的薄适配器，不复制复杂运行时对象表。
3. 同时索引 engine assetdb、project AssetDB；`editor://` 明确不允许出现在发布闭包中；同 GUID 不同路径/类型必须 fatal。
4. 校验 AssetDB 记录真实文件存在、Document header GUID 与 AssetDB GUID 一致（在打开/扫描节点时验证，避免全量无用 IO）；记录 source logical path 的来源域。
5. 测试：空配置、未知 Profile、非法根场景、重复 GUID、坏 `path`、硬编码绝对 URI、完全无 Project AssetDB。

### M1.2 — 按类型扫描序列化引用

为每个 Document 建小型 `Collect...References(document, out_refs)`，首版可按 switch/type dispatch；不将大量 collector 虚类提前注册到 ResourceMgr。优先顺序如下：

| 类型 | 必须检查的引用 |
|---|---|
| Scene | StaticMesh mesh/material，SkeletonMesh mesh/material，Sprite sprite/material，Script asset + 明确类型化的 script asset properties，Animator controller/clip，Environment texture/background，Probe baked data，AudioSource clip/event（以实际 doc 定义为准），PrefabInstances 引用和任何嵌套资产 |
| Prefab | SceneEntityDocument 相同组件字段、嵌套/variant 关系；确保 prefab override 会引入额外引用时被涵盖 |
| Material | Shader GUID + 全部纹理绑定/关键参数可能间接关联的类型化资源 |
| Sprite/SpriteAtlas | Texture GUID、SpriteAtlas sprite sub-assets owner；owner 包含图片 payload |
| Mesh/SkeletonMesh | 主 source mesh 在 BuildInput 边，skeleton/material 用 RuntimeRequired；含 `.almesh` durable sidecar 的 owner 路径必须保留 |
| AnimationController/BlendSpace/Clip | motions、samples、skeleton、预览 mesh 需确认是否 RuntimeRequired（预览 mesh 仅编辑用途可免）和 sprite frames |
| Widget/Input/Graph/Script/Audio | 阅读各自文档结构并逐字段分类；不能仅见 header 为空就当作无引用 |
| Shader | `#include` 文件/宏是 BuildInput；shader 参数 runtime 变体按阶段 M3/M5 完善 |

1. 为每种类型建立“扫描字段清单”测试 fixture，并与 load/save 的字段保持一致。
2. 如果某字段只在编辑器预览用，应标记 BuildInput/EditorOnly，而非无脑附入游戏包；理由记进 collector 注释或 tests。
3. 遇到无法解析的 Document 类型：Development 给出 `UNSUPPORTED_ASSET_COLLECTOR` 的显式诊断，Release fail；不依赖 `AssetRegistry` 内存依赖兜底。
4. `LoadAssetDocumentHeader` 可以快速定位版本/类型，但扫描组件字段须解析相应 typed document 或可靠访问器；不要用通用 JSON 字符串搜索 GUID（容易误收集 GUID-shaped id）。

### M1.3 — GUID 闭包与 owner/sub-asset

1. 从 scenes + additionalAssets 构建根节点队列；每个根加入 `required`，记录 root origin。解析 `URI -> GUID`，不允许 path 直接挂上包而绕开 GUID（唯一例外是 M2 特殊 engine runtime support file）。
2. 访问节点时验证 source 文件、header GUID、类型；收集边并排序，`visited` 去重；记录 `parent` 和 `origin_field` 用于还原完整引用链。
3. 区分 runtime required 与 build-only：build-only 文件进输入指纹/构建计划，但不进发布集合；optional runtime 仅被明确定义的规则/开关启用。
4. sub-asset guid（SpriteAtlas sprites / embedded mesh material）应归并到 owner payload，原 sub GUID 在 graph 中作为 resolver entry 保留；不存在 owner 或与已有 GUID 冲突则 fatal。
5. 环检测：一个 GUID 多重引用不报错；循环强连接仅当 loader/cook 对此不支持才 fatal，默认记录告警与节点序列供诊断。
6. 统计 `root_count, asset_count, build_input_count, subasset_count, missing_count`；稳定按照 domain/type/GUID 排序。

### M1.4 — 诊断、输出与测试

1. 引入 `BuildDiagnostic{_code,_severity,_asset_guid,_source,_reference_chain,_message}`，尽可能给错误固定 code：`MISSING_GUID`, `MISSING_DOCUMENT`, `DUPLICATE_GUID`, `HEADER_MISMATCH`, `UNSUPPORTED_TYPE`, `DYNAMIC_REF_NOT_DECLARED`。
2. 输出 `build-graph.json` 与 `dependency-report.json` 到 `Intermediate/Build/GraphTest/` 或测试 temp root；文件包含 schema/version、profile、输入文件指纹（M3 深化）、节点/边、问题列表。
3. 编写至少：empty scene、mesh+material+texture 多层、两场景共享纹理、scene/prefab 嵌套、SpriteAtlas 子资源、AnimationController -> BlendSpace -> Clip、缺材质、重复 GUID、editor asset 拒绝、动态追加资源、引用循环等 fixture。
4. 重复扫描 3 次，输出 hash 相同。验证运行时 GPU 没被初始化，源文件 mtime/content 未变化。
5. 测试 Collector 和正在使用的 `AssetHandler::Save` 的引用字段一致性，至少为核心 8 类资源提供“存储后重新扫描”的回归用例。

## Validation / Test Matrix

| Input | Expected closure/diagnostic |
|---|---|
| 1 scene + 1 mesh + 1 material + 2 texture | 五个或按实际资产数精确匹配，包含引用链 |
| 2 scenes same material | material 只计算一次，多 root 关系保留 |
| Extra unused scene/texture | 不进入 closure |
| Missing texture GUID | `MISSING_GUID` + Scene/mesh/material/texture chain；非零 |
| Header 与 AssetDB GUID 不同 | `HEADER_MISMATCH`；非零 |
| SpriteAtlas sprite sub GUID | owner payload 必选，subasset resolver entry 不丢 |
| `additionalAssets` dynamic asset | 即使无 Scene 静态引用仍进入 closure |
| Known edit-only dependency | 作为 BuildInput 或跳过并记说明，不进入 runtime payload |
| Repeated scan | deterministic graph hash |
| CPU-only invocation | 不创建 GPU/不修改任何资产文件 |

## Acceptance Criteria

- [ ] Profile 的 startup scene、scenes、additionalAssets、platform/config 验证准确且 JSON schema 版本化。
- [ ] 基于 GUID/AssetDB 的只读图完成；Scene/Prefab 核心 asset fields 全部覆盖；未知资产不能静默跳过。
- [ ] PackageRequired 与 BuildInput 区分，未被引用资产不会混入闭包。
- [ ] sub-asset owner 逻辑正确；引用链诊断能定位具体 component/property。
- [ ] 资源缺失、非法 URI、GUID 冲突等有稳定错误 code；Release 规则明确。
- [ ] CPU-only 下 3 次扫描输出相同 graph hash，测试过程中没有修改 Project AssetDB/Documents。
- [ ] `progress.md` 含命令、fixture、目标文件、输出 diff 与 PASS 记录；M0 不回归。

## Failure Modes / Restrictions

- **把 `AssetDocumentHeader::_dependencies` 当成完整闭包**：当前 Scene Header 事实不完整，强制使用 typed scanning。
- **用文件夹递归代替图**：会把无关资产、Editor-only 数据和多份纹理带进包。
- **用运行时加载来拿依赖**：会触发 Mesh/Texture/GPU 和不可控副作用，违反 CPU-only。
- **把 subasset GUID 当独立路径**：SpriteAtlas 内 sprites、嵌入材质可能没有独立 document，应映射 owner。
- **对 Script 动态引用推断过度**：没有类型声明就无法保证完备性，宁可 fail/warn + explicit list。

## Current Milestone

M1 — CPU-only dependency closure；需要 `progress.md` 中 M0 PASS。

## Progress

只在 `progress.md` 保存执行状态。Collector 按资源类型记录 done/pending/unsupported，不把计划内容当成果。

## Decision Log

每类资产的 runtime/build-only inclusion 语义、未知类型策略、sub-asset owner 处理记录于 `progress.md`。

## Surprises & Discoveries

记录 SceneEntityDocument、Prefab 与 Header 的依赖差异以及动态引用不可静态解析的类型。

## Validation

保存固定测试输入集、实际 closure hash、缺失 GUID 引用链、CPU-only 不创建 GPU/不写资源的证据。

## Known Follow-ups

M2 消费 graph/manifest；M3 才实现内容 hash 引起的 cook invalidation。

## Outcomes

M1 所有 Acceptance 通过后，写 M1 PASS 并解锁 M2。

## Resume Protocol

只读 README、progress、M1；定向打开缺陷 Collector 与测试 fixture，沿最早失败项继续。
