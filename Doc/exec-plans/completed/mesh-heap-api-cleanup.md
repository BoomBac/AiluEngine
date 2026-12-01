# Mesh Heap API cleanup

## Purpose / Scope
按用户要求移除 Mesh/SkeletonMesh 普通 Vector 右值兼容入口，CreateFromData 改为 Resource HeapVector；同步 Engine、Blender 插件和测试调用。

## Non-goals
不改变网格算法、渲染行为、资产格式、其他资产 API 或全局容器默认分配器。

## Architecture Constraints
持有数据通过 HeapVector 移动，借用数据通过 span 复制。保持 ownership、线程、GPU retirement 和现有序列化语义，生成文件走正常 codegen。

## Baseline / Target Outcome
资产 payload 已迁移 Heap；仍有 8 个 Vector 右值兼容模板和普通 Vector 工厂参数。目标为统一 owned 输入、消除隐式复制桥接并调整所有仓库调用。

## Relevant Files
Mesh.h / Mesh.cpp；ResourceMgr.cpp；Plugins/BlenderLiveLink/Src/LiveLinkSession.cpp；Test 的网格夹具；memory-allocation.md。

## Milestones / Current Milestone
M1：移除旧接口、调整调用并集中 build-debug；针对性 CPU 回归后独立验收。
M1 已完成（2026-11-30）；集中构建首轮通过，8 组 CPU 回归通过。

## Progress
- 已移除 8 个兼容模板，工厂全部改为 Resource HeapVector，更新 Blender owned 解码缓冲和 Engine/Test 调用。
- 原兼容回归改为 std::array + 显式 span 的借用数据检查；正常 codegen 和 Debug 编译通过。
- 8 组 CPU 回归通过；memory-allocation.md 已同步新的 owned/borrowed 输入契约。

## Decision Log
- span 仍用于明确的借用/复制；移除普通 Vector 的 owned 兼容模板，不增加替代兼容层。
- CreateFromData 外层 submesh 数组和内层 indices 均使用 kResource HeapVector。

## Surprises & Discoveries
工厂实际调用来自 Blender Live Link，需要同步解码缓冲区并编译插件。

## Validation
证据：F:/AiluEngine/TestArtifacts/MeshHeapApiCleanup_20261130/。
- build-debug.log：单次集中构建通过。Engine/Editor/Player、AiluBlenderLiveLink，以及 RhiValidation、MotionVectorGpuAcceptance、
  LightTransportProductionGpuAcceptance、Physics3DDeliverySmoke、PackageBuilderSmoke 和相关 CPU 回归目标均编译/链接通过。
- verification.json：8 组正常退出 PASS：AssetHeapContainersSmoke（38 checks）、LightTransportTextureSnapshotSmoke（108 checks）、
  SurfelSceneGeometrySmoke、LightTransportSceneAdapterSmoke、LightTransportStandardSurfaceSceneSmoke（13 checks）、
  LightTransportSurfelReferenceSceneSmoke、BlenderPersistenceSmoke、CookPipelineSmoke。
- Asset Heap 检查保留同 allocator 顶点/索引/纹理 backing storage 转移、Resource Tag 和作用域销毁后基线；借用输入改为显式 span。
- Mesh.gen.h 由正常 codegen 更新行号宏；没有手工编辑生成文件，没有改变资产字段/版本。
- 源码检索未留下普通 Vector owned 兼容模板或普通 Vector 的 CreateFromData 签名；全量受影响调用编译通过。
- GPU/native Blender 交互、PackageBuilder 端到端运行与性能 A/B 未执行；本轮对应目标只验证编译，不将它们计为运行通过。

## Known Follow-ups
外部 SDK 消费者需重新编译并改用 tagged owned 输入或显式 span；其他资产兼容接口不在本轮范围。

## Outcomes
已完成；保留已有 dirty changes，未提交或推送。

## Resume Protocol
读取本计划、memory-allocation.md、Mesh.h 当前 diff 和构建日志；不撤销前轮资产 Heap 迁移。
