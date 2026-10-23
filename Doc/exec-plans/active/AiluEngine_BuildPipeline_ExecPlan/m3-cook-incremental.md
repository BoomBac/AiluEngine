# M3 — Asset Cooking、DDC 复用与正确的增量构建

**Prerequisite**: M2 PASS. **Deliverable**: 按资源类型产生版本化 Runtime Payload；DDC 与 Cook 缓存分层；重复构建有可解释的命中和精确重建。**Do not start M4 until M3 PASS.**

## Purpose

在已可独立运行的 Loose Package 上，逐步消除发布时对原始图片、FBX 等开发期源资源的依赖，改为导出 Runtime Payload；基于源文件、import settings、依赖、版本、平台参数计算确定性 Cook Key，做到正确增量，而不引入通用复杂构建图框架。

## Scope

- 复用 `AssetArtifactKey`、`DerivedDataCache`、`TextureArtifact/MeshArtifact/AnimationClipArtifact`，增加 Build 层的 `CookKey` 与 per-asset Cook Record。
- 对 Texture/Mesh/AnimationClip 采用已有 Artifact 的二进制基础实现最小 Runtime Payload；保留 Scene/Prefab/Material/其它 JSON 的 `compat` 方式并明确记录。
- 修改 Player 运行时对应 Loader：优先加载 `format=cooked-*` 的 payload，经过版本校验再创建 GPU/runtime object；Release 不得静默 fallback 开发期源路径。
- 支持 shader includes、sidecar、本地 source 文件等非 Asset GUID build inputs 的 hash；管理每类资源的 cache invalidation。
- 通过不同输入变更与重复构建测试证明命中规则，输出 cache hit/miss reason、耗时与重建范围。

## Non-goals

不全盘重做引擎 import pipeline；不强制 AssetHandler 全部实现 Cook；不引入 Remote DDC、复杂异步作业调度/分布式 key store；全量 Shader Variant Cook 单独留 M5；不把 GPU 渲染数据结构原样内存 dump 成持久格式。

## Architecture Constraints

1. 区分三个独立对象：**Source Document/Files（持久编辑源）**、**Artifact/DDC（复用派生缓存）**、**Cooked Payload（针对平台的运行时稳定格式）**；不得原地改写源数据。
2. `DerivedDataCache::TryLoad` 已有校验；Cook Key 必须另含 platform/config/cook format/importer version 与任何影响 payload bytes 的参数。非语义变化不能不必要地触发整条依赖图重建。
3. 真实依赖传播遵守 `EAssetDependencyType` 的 build vs runtime 意义：纹理像素变化不应总让只保留 texture GUID 的材质 JSON 重 Cook；但 embed/digest 引用子资源的 payload 必须失效。M1 图描述“是否打包”，M3 图描述“是否重做输出”，是两个不同关系。
4. **禁止在 CPU-only BuildTool 中实例化整个 Scene 或上传 DX12 Texture/Mesh**。若现有 importer 将 CPU decode 和 GPU apply 耦合，先抽取最小 CPU 产物函数（优先复用已有 Artifact decode/serialize）；不能从 GPU 读回创建 cooked data。
5. Runtime Loader 不得以不匹配的 artifact version 强行解释二进制；缺/坏文件明确失败，不暗中重新导入原始 FBX/PNG。
6. 符合内容可寻址/多版本缓存的规律，但不要求引入数据库服务；首版 `<Intermediate>/BuildCache/<hashed-key>.payload` + JSON 索引即可，写后校验+原子替换。
7. sidecar `.almesh` 是持久源文件，必须纳入输入指纹；不可随 DDC 孤儿清理删除它。

## Baseline

- `Engine/Inc/Assets/AssetArtifact.h`: `AssetArtifactKey{source_hash,import_setting_hash,dependency_hash,importer_version,artifact_version}` 与版本化 sectioned binary format。
- `Engine/Inc/Assets/DerivedDataCache.h` / `DerivedDataCache.cpp`: `TryLoad`, `Store`, `RemoveArtifacts`, `GetArtifactPath`，存储在项目 Library/Artifacts 中。
- `Engine/Src/Assets/AssetHandlers.cpp`: Texture/Mesh/AnimationClip 的 Artifact 路径与 fallback；其它格式仍多使用 JSON 文档。
- M2 Manifest 已可引用 `format` 与 staged payload files，Player 已能在独立目录运行兼容格式。

## Target Outcome

1. 已支持的 Texture/Mesh/AnimationClip 在发布包中使用明确标记的 cooked payload；删除原始 source PNG/FBX 后仍可运行。
2. 无修改重复构建：全部适用资源命中缓存、没有重新运行昂贵 CPU import/cook；阶段日志显示 `cache_hit` 与原因。
3. 只改变一个 texture bytes：对应 texture cook miss，未修改的 mesh/clip 不重新 cook，其他文件只在内容变化时重写/commit。
4. 更改 importer/cook schema、import settings、included source file 或 platform options，会准确 invalidation。
5. Release 对未知类型必须有 manifest 中显式 compat 规则/白名单；不允许把“可访问开发源目录”当作成功。

## Relevant Files

- `Engine/Inc/Assets/{AssetArtifact,DerivedDataCache,TextureArtifact,MeshArtifact,AnimationClipArtifact}.h` 和对应 `Engine/Src/Assets/*.cpp`。
- `Engine/Src/Assets/AssetHandlers.cpp`, `Engine/Src/Framework/Common/ResourceMgr.cpp`、渲染 Texture/Mesh 创建/Apply 路径。
- `Engine/Inc/Assets/AssetDocument.h`, `Engine/Src/Assets/TextureImporter.cpp`, `Engine/Src/Framework/Parser/GltfParser.cpp`（按实际格式）。
- M1 BuildGraph、M2 Manifest/PackageBuilder 与相应 Test；`Test/CMakeLists.txt`。

## Milestones

当前执行 **M3**，任务顺序：M3.1 CookKey/Cache → M3.2 Texture → M3.3 Mesh/Animation → M3.4 合并 Stage 与增量测试；全部通过后进入 M4。

## Cook API / Key Contract

推荐首版**类型分发 + 少量函数**，不要急于建立几十个 `ICooker` 类：

```cpp
enum class ECookFormat : u16
{
    kDocumentCompat,
    kTexturePayload,
    kMeshPayload,
    kAnimationPayload,
};

struct CookInput
{
    Guid _guid;
    WString _source_document_path;
    String _target_platform;
    String _profile_configuration;
    Vector<WString> _source_dependencies;
};

struct CookRecord
{
    Guid _guid;
    String _cook_key;
    ECookFormat _format = ECookFormat::kDocumentCompat;
    WString _cached_payload_path;
    u64 _payload_size = 0u;
    String _payload_hash;
};
```

推荐 key 语义：

```text
cook_key = SHA256(
    canonical_asset_guid | asset_type | platform | cooked_format_version |
    importer_version | artifact_version | effective_import_options |
    content_hash(source_document) | content_hash(source_sidecars) |
    ordered_effective_build_inputs_hash | toolchain_version_for_format
)
```

使用 canonical serialization，hash **字符串连接必须有长度前缀/确定分隔**，避免 `(ab,c)` 与 `(a,bc)` 碰撞。不要用文件 mtime 作为正确性的唯一依据（跨机器、云同步、Git checkout 不可靠）；mtime+size 可做读取优化，但必须保证内容摘要或可信快照验证。SHA-256 建议用于最终发行完整性；已有 u64 hash 可复用内部低成本 DDC key，但跨进程持久键版本语义必须稳定。

## Implementation Steps

### M3.1 — 统一 Cook 输入与缓存键

1. M1 graph 节点追加有意义的 BuildInput edges，并读取 source document/sidecar/import settings；对包含/外部文件形成稳定 ordered input list。
2. 判断某依赖是否**真的**改变 parent payload：材质只存 texture GUID 时，纹理内容更新不需要重新序列化 material；对真正嵌入内容的路径才 include dependency content hash。用 unit tests 锁定这一差异。
3. 计算 CookKey（包含平台、格式版本与工具版本），输出 `CookReason`：`cache_hit`, `source_changed`, `settings_changed`, `dependency_changed`, `version_changed`, `payload_missing`, `integrity_failed`, `forced`。
4. 先实现 cache metadata index 和 `TryReadCookPayload`/`WriteCookPayloadAtomic`；写临时文件、校验 hash/size、完成后原子替换，失败不留下被命中的半文件。
5. 如果已有 DDC artifact 能直接作为 Runtime Payload（需要确认 header/sections 不引用 CPU 指针/GPU 内存），复用原二进制；否则新增最薄转换器从 Artifact 生成 payload，避免重复重导入源 FBX/PNG。

### M3.2 — Texture Runtime Payload

1. 检查 `TextureArtifact`：像素格式、mip layout、row pitch、array/cube/3D、HDR、sRGB/compression flag 是否完整。定义 cook schema/version，不以 `sizeof(TextureObject)` 序列化 C++ 对象。
2. BuildTool 在 CPU-only 下读取存在的 Artifact；若 DDC miss，则执行 CPU decode/resize/mip/compression 途径，必要时把 CPU import 与 GPU `Apply()` 拆开。
3. Cook 输出包含 `width/height/depth/format/mipCount/arrayLayers/texture type/section offsets`；按现有 GPU upload API 读取并创建 Texture2D；不得依赖原图。
4. 兼容不同格式：LDR（sRGB/normal）、BC 压缩、HDR EXR (linear + value>1)、1xN 纹理、非 2 幂 mip、cube/array 如实际支持；未支持 feature 在 profile validation 中明确拒绝或 compat 策略。
5. Runtime Manifest `format=cooked-texture-vN`；加载失败应报 artifact metadata / expected version / guid，不退回源 PNG。
6. 对比 cooked 与从原源数据 import 后的纹理尺寸、格式、mip、显著像素/采样差异（允许已有压缩误差），记录测试。

### M3.3 — Mesh / Animation Payload

1. 检查 MeshArtifact sections，包括顶点/索引/子网格、mesh name、bounds、骨架/权重、材质 slot、必要 LOD/extra GPU buffers；无数据不要自行归零。
2. MeshCook 不得从 GPU readback 获得 bytes；从 DDC artifact 或 CPU source 派生。`MeshAssetDocument` 的 embedded materials/subasset identity 必须保持稳定。
3. `.almesh` durable source 路径直接视为 source data；Cook 后如果 Loader 只需要 cooked mesh，不再 Stage `.almesh`，但**不能删除项目源目录**的 sidecar。
4. AnimationClipCook 从已有 Animation Artifact/CPU data 生成 runtime clip，检查曲线、帧率、骨架引用、root motion、事件和 sprite track；保证关键帧数据数值一致。
5. SkeletonMesh + SkeletonAsset 若已有 Artifact/Document 拆分，先做能实测的路径，不要声称所有动画类型已可纯 cooked；每种 format 的兼容等级写入报表。
6. 加载真实场景的 mesh/material/clip 并检查 GPU buffer 有效、材质槽匹配、至少一次动画评估；与 compat 模式结果对照。

### M3.4 — 合并增量执行与 Stage

1. M2 stage-plan 中对每个 asset 指定 `format`, payload/source file list；有 cooked payload 后，**自动移除仅被旧 Loader 使用的 source files**，保留 runtime 确实要使用的 extras。
2. Build 依次：Collect → resolve cook dependencies → Try DDC → Try CookCache → Cook missing → Stage files → Manifest verify；输出 `cache-hit`, `cooked`, `compat`, `repack-only` 计数。
3. 发生 Asset type/cook schema mismatch 时，一律 miss+rebuild 或 fatal（明确策略），不加载旧 schema。对坏缓存有可重复故障注入测试。
4. 支持 `--rebuild-assets`（强制 Cook，用于验证）和普通 incremental；`--clean` 仍只删安全的中间缓存/受控目标，绝不删 Source Documents。
5. 内容不变的 payload 采用 hash-driven copy/hardlink（同卷时可用且保证源不可被修改），避免无意义重复拷贝；若 hardlink 可能导致源被误改，首版直接 copy_if_different 更安全。
6. 统计每类型耗时和 bytes，比较第一次 vs 第二次构建的 CPU 时间、文件更改集合，明确性能目标以观测为准，不预设“必须快 10 倍”。

## Validation Matrix (must include exact output)

| Change | Expected |
|---|---|
| Cold cache first run | required texture/mesh/clip cooked, contents valid |
| No-change second run | zero applicable recooks; same manifest asset payload hashes |
| Change one texture source bytes | texture recook, unrelated mesh/clip hit; material GUID-only payload unchanged |
| Change texture import settings | affected texture recook |
| Change included shader file (when shader cook exists) | impacted shader only; this milestone may mark pending M5 |
| Change importer/cook version | corresponding typed payload recook |
| Change `.almesh` durable source | mesh recook; source sidecar not deleted |
| Rename source path, same GUID + content | identity stable; policy for path-sensitive metadata deterministic |
| Corrupt a cooked cache file | corruption detected, regenerate or explicit failure; never publish invalid bytes |
| Move completed package / remove original PNG/FBX | cooked sample runs and renders correctly |
| Unsupported asset cook type | declared compat or fails; no silent deletion |

## Acceptance Criteria

- [ ] Cook Key 输入完整且版本化，缓存读取校验 bytes、格式、大小、类型；故障注入不发布坏数据。
- [ ] Texture、Mesh、AnimationClip 各有至少一个**真实运行时读取 cooked payload** 的端到端测试；特殊格式未覆盖须报表列出并给 compat/拒绝策略。
- [ ] 无修改重复构建的 required cooked resources 全部 hit；只改一张纹理时无关 mesh/animation 不重 Cook。
- [ ] 现有 Document JSON 类型仍能兼容运行且 Manifest 格式明确；不会重复打包已无用的源 PNG/FBX（对 Cooked 资源）。
- [ ] CPU-only BuildTool 不初始化 GraphicsContext/GPU 上传；运行时正常上传纹理/mesh。
- [ ] 所有 Cache Miss 均能解释原因；输出有效 per-asset report。
- [ ] M0~M2/Editor smoke 不回归；`progress.md` 附 exact commands/exit codes/hashes/性能结果，M3 PASS。

## Failure Modes / Notes

- **纹理内容变化导致全材质重 Cook**：混淆了运行时引用依赖和构建时 embed 依赖。正确区分变更传播。
- **用文件时间戳推断未变化**：云同步/Git 都会制造误判；至少需要 hash 可信性策略。
- **无脑用 DDC Artifact 当成可加载格式**：必须确认 artifact sections 涵盖运行时数据且版本一致。
- **BuildTool 为了 import 启动 GraphicsContext**：破坏 unattended CPU-only；优先拆 CPU decode 与 GPU Apply。
- **把 Runtime 缺文件回退到原 Repo**：会掩盖 Cook 缺陷，测试必须隐藏源码。

## Current Milestone

M3 — Incremental Cook；需要 M2 PASS。

## Progress

以 `progress.md` 记录每类资源的 cooked/compat/unsupported 和实测 cache hit/cook miss；不维护第二份状态。

## Decision Log

记录 payload schema/version、CookKey 输入边界和未能 CPU-only 的 importer 兼容策略。

## Surprises & Discoveries

记录 DDC/Artifact 缺字段、错误的依赖传播与图形 upload 耦合点。

## Validation

保存 cold/warm 构建精确计数、无关资产不重做的 hash 表、缓存故障注入结果和真实 Player 读取 cooked 产物证据。

## Known Follow-ups

Shader variants 在 M5；其它资源类型先按明示 compat 策略迭代。

## Outcomes

M3 所有 Acceptance 通过后，写 M3 PASS 并解锁 M4。

## Resume Protocol

只读 README、progress、M3；从当前 asset type 和最后失败的 CookKey/读取用例继续。
