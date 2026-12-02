# Progress — Object Identity

## Current Milestone

COMPLETE — M0–M3 已连续完成（2026-12-02），全部必需 gate PASS。未提交 Git；保留原有 dirty changes。

Baseline commit: `b4f09f65af4571fefa3fd5502ea5b9673e08d3e9`。
Evidence root: `F:/AiluEngine/TestArtifacts/ObjectIdentity/20261202/`。
Project fixture: `evidence/project/Sample.ailuproject`；Engine resources: checkout `Engine/Res`。

## Progress

| Milestone | Status | Evidence |
|---|---|---|
| M0 | PASS (source audit) | [audit.md](audit.md); baseline-status.txt, baseline.patch, baseline-audit.txt |
| M1 | PASS | legacy encoding/counter/fields removed; source gate followed by ShaderPsoIdentitySmoke CPU/GPU |
| M2 | PASS | generated properties, Debug build, Object/Registry shutdown/Camera/Mesh/RTHandle checks |
| M3 | PASS | real Shader/PSO GPU, reload, assets, Inspector, Editor CPU + picking, runtime restart, final audit |

- [x] 实际 checkout / dirty baseline / evidence root。
- [x] M0 身份域与调用点审计。
- [x] M1 删除 Shader 特殊 ID 与位域编码。
- [x] M2 ObjectId / Registry / reflection / 所有真实消费者迁移。
- [x] M3 必要集成验收、架构文档和归档。

## Decision Log

| ID | Decision | Reason |
|---|---|---|
| D001 | ObjectId = u64，不可变、非零、进程内唯一且不复用；无新 memory owner ID | 唯一实例身份 |
| D002 | 全面迁移，无旧 API、Object hash、Shader 位域兼容层 | 用户授权 |
| D003 | copy/move construction 新 ID；assignment 保留目标 ID | 实例与数据语义分离 |
| D004 | GUID / ECS / GPU handles / Camera RuntimeId / snapshots / PSO content / capture identities 保持独立 | 不同生命周期 |
| D005 | Registry 非 owning，全部索引读写同一 mutex，Find/Alive 不保活 | 正确生命周期边界 |
| D006 | Shader 先静态闭环，核心与消费者同阶段迁移 | 无中间兼容 adapter |
| D007 | 聚合 Debug 构建；仅实际失败后增量构建；复用产物运行验收 | 最小充分验证 |
| D008 | generated Type/Enum owning unique_ptr initializer 先调用 ObjectRegister::Get | Registry 必须早于 owner 完成初始化，保证晚析构安全 |
| D009 | Registry 使用普通标准容器；删除无使用的引用图及 Initialize/Shutdown | 独立于 Allocator shutdown，无永久泄漏 singleton |
| D010 | RTHandle 实际承载 ObjectId，整条池索引链扩为 ObjectId，0 无效 | 修复隐藏的 32-bit 截断，不新增 ID 域 |
| D011 | Mesh 明确禁止 move；保留 Ref/Scope 和 geometry payload transfer API | atomic GPU base 原已使默认 move 不可用，无生产 move 调用 |
| D012 | Inspector smoke 使用正式 offscreen Application/UIManager host | 提供真实字体与资源生命周期，保留全部原断言，无生产 UI API 改造 |

## Surprises & Discoveries

- Shader 原来在 Object 注册后覆盖 `_id`；已删除覆盖和专用计数器，96 个同时存活 Shader 的注册/注销验证通过。
- generated function-static Type owner 先于 Type/Object 构造建立，故仅在 Object ctor 创建 Registry 不足以证明析构顺序；已修复 generator 的 Type/Enum owner 初始化依赖并正常重新生成全部输出。
- 最初 Engine 编译发现 D3DCommandBuffer/LinearBox 直接读取继承的 `_id`；改用 ID()。UIElement 同类访问也已迁移。
- RTHandle 名称看似独立池句柄，实际由 RenderTexture::ID 直接填充；包括增长测试记录在内的整条链已全宽化。
- 一个基线中不存在的 Engine/Src/Render/RenderSystem.cpp 出现并误入 Engine 构建，内容与 Editor/Src/Render/PickPass.cpp 完全相同。
  SHA256: BF68CD6D33A8015A0C79AFB2DF7F7FBEA1F618C578822A231A9F18CD6FE1CD6B。
  来源未确认；已移至 evidence/accidental-PickPass-copy.cpp.txt 保留备份。真实 Scene/RenderSystem.cpp 与 Editor PickPass.cpp 均保留。
- Inspector 初次 standalone run 在 LayoutText(Font.cpp:434) 因 fixture 未初始化默认字体退出 0xC0000005。
  仅将测试升级为正式 Application/UIManager host，并去掉与该 host 冲突的局部 ResourceMgr owner；生产 Font/UI 未改。
  全部 8 组原断言重跑通过（25 个组件、198 项字段 Undo/Redo）。初次日志和 CDB 栈保留。

## Validation

以下均为本次最新 Debug Engine/Editor/test 产物；三处 Engine_d.dll SHA256 相同，见 binary-hashes.txt。

| Command / check | Result | Evidence |
|---|---|---|
| AiluHeadTool Debug build + `AiluHeadTool.exe -force` | exit 0；Object properties 仅保留业务 `_name`，Type/Enum owner 依赖已生成 | codegen-build.log, codegen.log |
| `cmake --build --preset build-debug --target ALL_BUILD ObjectIdentitySmoke ObjectRegistryShutdownSmoke CameraTemporalHistorySmoke ShaderPsoIdentitySmoke MaterialShaderLifetimeSmoke AssetPathSmoke InspectorMultiEditSmoke AssetHeapContainersSmoke EngineRuntimeBaseSmoke` | exit 0 | build-debug-final.log |
| `cmake --build --preset build-debug --target Player AiluHeadTool ailu_reflection_codegen` | exit 0；Player 显式构建（其 EXCLUDE_FROM_ALL）；无生成输出重建 | build-player-codegen.log |
| `cmake --build --preset build-debug --target InspectorMultiEditSmoke` | fixture 修复后 exit 0 | build-inspector.log |
| `cmake --build --preset build-debug` | exit 0；最终无变更构建，无编译/反射重生成 | build-debug-noop.log |
| ObjectIdentitySmoke (no arguments) | exit 0；非零/唯一、special members、shared_from_this、异常构造、4×256 并发、高位 Registry/ResourceMgr lookup、反射/JSON | ObjectIdentitySmoke.log |
| ObjectRegistryShutdownSmoke / CameraTemporalHistorySmoke | both exit 0；关闭 Allocator 后 Registry 可用，Camera temporal/snapshot 语义保持 | matching .log files |
| AssetHeapContainersSmoke | exit 0；41 checks，payload、Mesh nonmovable、RTHandle bit 32 与 0 sentinel | AssetHeapContainersSmoke.log |
| MaterialShaderLifetimeSmoke / AssetPathSmoke | both exit 0；32 reload/refresh/copy/move cycles，GUID 与新旧 ObjectId/注销断言，UTF-8 URI 0 failures | matching .log files |
| ShaderPsoIdentitySmoke (no arguments) | exit 0；96 Shader 身份、pass 9/31、variant 高位、content key 与 snapshot checks | ShaderPsoIdentitySmoke.log |
| ShaderPsoIdentitySmoke `<project> <evidence/shader-gpu> <Engine/Res>` | exit 0；real native async graphics/compute、dynamic draw pixels、PSO/content key、hot reload、snapshot checks | ShaderPsoIdentitySmoke-gpu.log |
| EngineRuntimeBaseSmoke `--job-lifecycle <evidence/runtime>` | exit 0；真实 Application/Runtime restart，0 failures | EngineRuntimeBaseSmoke.log |
| Editor `<project> --batch --graphics none --run-tests Cpu.* --engine-res-root <Engine/Res> --report <evidence/editor-cpu.json>` | exit 0；4/4，asset DB、scene documents/GUID、capabilities、GPU access rejection | editor-cpu.json |
| Editor `<project> --batch --graphics hidden-compat --run-tests Rendering.PickingSceneSwitch --engine-res-root <Engine/Res> --report <evidence/editor-picking/report.json>` | exit 0；1/1，真实两个场景相同 ECS ID、source/destination positive controls、stale readback rejection；66 GPU frames、正常退出 | editor-picking/report.json |
| InspectorMultiEditSmoke `<project> <Engine/Res> <evidence/inspector-cache>` | exit 0；8/8 groups；保留 mixed values、UI、Undo/Redo、serialization、lifetime assertions | InspectorMultiEditSmoke-final.log |
| Final legacy symbol scan / git diff --check | 无有效旧 API/fields/counter/encoding；diff check exit 0；无已知 ObjectId narrowing | final-legacy-audit.log, final-diff-check.log |

Coverage boundaries: DXR native subcase reports tier 0 / UNAVAILABLE; no supported ASBuild/DispatchRays execution claim.
No Release, performance, other-platform, external old-plugin binary or subjective image/visual acceptance is claimed.
GPU rendering evidence is the existing native numerical/pixel assertions and real Editor picking, not a new image-capture campaign.

## Blockers

无。Inspector fixture 初始化缺口已修复并通过；最初编译错误均已解决。

## Next Step

本任务无待实现阶段。后续内存归因工作从 architecture/object-identity.md 的 Future allocation attribution 契约接入。

## Known Follow-ups

- 后续 MemoryAllocationContext::_owner_id 直接使用 ObjectId，0 表示无对象；分配记录保留数值，释放不依赖 live Object lookup。
- GPU allocation 可归因 Mesh.ID()，不改变 VertexBuffer/IndexBuffer 自身身份或 GPU Registry；共享 backing 仍按 allocation identity 去重。
- owner-aware 容器移动的归因策略、allocate_shared 构造前归因独立处理，不新增 ID reservation/setter。
- 既有 built-in raw Type metadata 留存未在本次清理；不声称消除全部 allocator leaks，不扩大 reflection owner 重构。

## Outcomes

新接口：Core ObjectId / kInvalidObjectId；Object::ID() 返回 ObjectId value 且 noexcept；显式 copy/move ctor/assignment。
Registry::Find(ObjectId) / Alive(const Object*) 受统一锁保护、非 owning；ResourceMgr ObjectId lookup 和真实 shader/scene/material/texture/mesh 消费链全宽。
Shader 录制使用 ConfigureShader(shader, pass_index, variant_hash)，PSO canonical key、snapshot revision 和 Camera RuntimeId 保持独立。

删除设施：Object ID setter、_hash/HashCode、_id/_hash reflection metadata、旧起始 65 的非原子 counter；ObjectPtrCompare/reference maps/edge APIs、Registry Initialize/Shutdown 与 allocator-owned lazy pointer；Shader 专用 counter/保留区、ShaderHash alias/bit layout、ConstructHash/ExtractInfoFromHash、旧 variant/material/context hash 字段与 hash overload。Mesh 无效默认 move 定义明确删除。无兼容 adapter。

```text
allocate ID -> base state -> Register -> derived construction -> owner publication
owner use -> derived destruction -> Object destruction -> Unregister
allocation attribution -> retain captured ID independently of Object lifetime
```

架构事实见 Doc/architecture/object-identity.md，索引、reflection-codegen 与 rendering 文档已同步。
旧 schema 的 runtime ID 不恢复，旧 ABI/插件须重编译；资产 GUID、Entity GUID、picking uint、GPU handles、Camera RuntimeId、snapshot identity、PSO content identity 未合并。

## Resume Protocol

本目录为完成归档。需要扩展时先读本 progress、README、相关 architecture 与当前 git diff；不要恢复 legacy API 或重放 baseline.patch 覆盖用户已有改动。
