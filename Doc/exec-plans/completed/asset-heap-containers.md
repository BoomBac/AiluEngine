# Asset stable data Heap containers

## Purpose / Scope
把 Texture、Mesh/SkeletonMesh、AnimationClip/Track/Skeleton 的持久 CPU 数据迁移到 HeapVector，使用 kResource Tag。
包括嵌套索引/关键帧、关联 artifact 和导入传递边界。本轮为一个可独立验收的 milestone，采用单文件计划。

## Non-goals
不改全局容器默认分配器、资产注册表、静态注册表、帧临时数据或 GPU 分配策略；不承诺性能提升。

## Architecture Constraints
保留所有者、销毁与线程同步；资产对象须在 Allocator shutdown 前释放。保留字段序列化与 artifact 字节格式。
显式处理不同 allocator 的数据传递；同 allocator 的资源数据移动应继续转移 backing storage。公开容器类型改变后消费者须重建。

## Baseline / Target Outcome
上述资产数据使用普通 STL 分配器；目标为稳定 payload 的 Resource 内存归因，并保持加载、artifact 往返和动画采样行为。
保留工作区已有 dirty changes，包括 Render Scratch 与 Resource Lifetime 功能。

## Relevant Files
Engine/Inc/Render/{Mesh,Texture}.h；Engine/Src/Render/{Mesh,Texture}.cpp；Engine/Inc/Animation；
Engine/{Inc,Src}/Assets/{MeshArtifact,TextureArtifact}；FBX/glTF 导入器；Test 的资产/动画/纹理回归。

## Milestones / Current Milestone
M1：统一迁移所选持久数据，检查格式和所有权边界，运行针对性回归与 build-debug，一次验收。
M1 已完成（2026-11-30）；实现、构建与针对性 CPU 回归通过，归档。

## Progress
- 已迁移 Mesh 全部几何 stream、submesh indices、骨骼属性、bounds/BVH、Texture 导入 payload 和动画稳定数组；同步 FBX/glTF / artifact 路径。
- 新增 AssetHeapContainersSmoke：实际 Resource Tag、同 allocator 存储转移、三类 artifact 往返、动画采样与销毁基线。
- 首轮 Debug 发现旧 Vector 右值调用无法隐式转为 span；已增加显式复制兼容入口，并把克隆改为直接源 span，集中重编中。
- 已完成；Engine、Editor、Player 及回归目标构建通过。动画编辑器仅同步四个数据引用访问器，控件几何/交互未调整。

## Decision Log
- 用户明确 Mesh 顶点/法线等也一起迁移，包括颜色、切线、UV、submesh 索引和骨骼属性。
- 使用现有 kResource Tag；不引入新的分配器或替换容器算法。

## Surprises & Discoveries
- 普通 Vector 与 HeapVector 类型不兼容；导入、artifact helper 和公开访问器需同步检查。
- 首轮失败为 ResourceMgr/Mesh 的普通 Vector 右值及 helper 隐式 span 转换；修复后 Engine 通过。
  第二轮仅 AnimationClipEditor 的四个显式普通 Vector 引用不兼容；改为跟随资产数据的 auto 引用后 Editor 通过。
- 旧资产 replay 首次缺少 parent 目录的历史 schema fixture；保留失败日志，补齐输入后通过。
  Scene 从 git HEAD 提取，SHA256=C227CE4852853CAFB86BB3D42165419A5727F5030C98CD0922823DE13A33C8DB；
  Prefab 为新建 v1 schema oracle，不冒充旧 serializer 实录，来源见 migration-fixture-provenance.json。

## Validation
证据根目录：F:/AiluEngine/TestArtifacts/AssetHeapContainers_20261130/。
- build-debug-final.log：Engine/Editor/Player、LightTransportTextureSnapshotSmoke、AllocatorAdaptersDllSmoke、UIAnimationSmoke、AssetMigrationSmoke、BuildAssetGraphSmoke 构建通过。
  AssetHeapContainersSmoke 的成功构建位于 build-debug-retry.log；首轮、第二轮失败日志完整保留。
- asset-heap-smoke/smoke.log：38 checks PASS；实测 Resource Tag、同 allocator 顶点/索引/纹理 backing storage 转移、
  Mesh/Texture/Animation artifact canonical roundtrip、动画插值/事件、Skeleton 嵌套 child buffer，以及资产作用域销毁后 Resource bytes 回到基线。
- adapters/stdout.log：1710 checks / 0 failures；保留 DLL 原有 ObjectRegister 344B 基线，不声称全引擎无泄漏。
- texture-snapshot/stdout.log：108 checks PASS，涵盖 CPU texture backing/格式/mip 与现有场景提取。
- build-graph/stdout.log：CPU 依赖闭包、诊断和确定性报告 PASS。
- migration-record/stdout.log 与 migration-replay-with-fixtures/stdout.log：资产 record/replay PASS。
- UIAnimationSmoke 仅验证编译；本任务未执行 GUI/视觉验收或 Release 性能比较。
- generated/Clip.gen.h、Mesh.gen.h、Texture.gen.h 由正常 codegen 更新行号宏；持久字段与 artifact 版本未更改。

## Known Follow-ups
其他资产和注册表独立迁移；字符串内部及指针指向的独立 allocation 不因外层容器自动覆盖。
后续用户要求移除 Mesh 兼容入口，已由 mesh-heap-api-cleanup.md 完成；下面的 legacy 边界是本计划初次交付时的历史状态。
普通 Vector 的 legacy Mesh 右值入口会复制到 Resource 容器；Heap 入口继续移动。Texture 的 imported setter 和 getter 使用 tagged 类型，
外部显式普通 Vector 调用须转换后重建。Mesh 导入材质元数据、运行时 Pose/事件队列和全局静态注册表不在本轮范围。

## Outcomes
已完成首批资产稳定数据迁移，统一使用现有 kResource Tag。无资产版本升级，无全局 allocator 替换，无性能提升承诺；未提交或推送。

## Resume Protocol
读取本文件、memory-allocation.md / asset-system.md 和当前 diff；保留其他任务改动，不扩大到全引擎容器。
