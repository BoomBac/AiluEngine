# M2 — Mesh Payload / CPU Allocation Join

## Purpose

以 Mesh / SkeletonMesh 验证 CPU Payload 与真实 Owner Allocation 的关联。保留资源自描述 Payload，不在 Mesh 内手动维护内存计数。

## Scope

1. `CpuAssetPayloadObject` 增加结构化 `ObjectId`。
2. `ResourceMgr::CaptureCpuAssetPayloadStats` 为 Object row 写入真实 ObjectId。
3. 将 Mesh 长期持有的大型 HeapVector 迁移到 Owner-aware 容器。
4. 保证导入临时容器的数据进入 Mesh 后归属于 Mesh ObjectId。
5. 验证 Payload Used / Capacity 与 CPU Owner Requested / Charge 并列展示。

## Non-goals

- 不迁移所有资产类型。
- 不全面替换 Mesh 内所有 `std::vector` / `std::string`。
- 不把 Payload 数字与 Allocator 数字相加。
- 不给 Object / shared_ptr 控制块做 Owner attribution。
- 不在此阶段改造 GPU Owner 传递（M3）。
- 不为 Payload 查询触发磁盘读取、重新导入、序列化或 GPU 上传。

## Architecture Constraints

### A. Payload identity

- `CpuAssetPayloadObject` 增加 `ObjectId _object_id`。
- `_identity` 可以继续保留用于展示 / 非 Object owner key，但禁止通过解析字符串恢复 ObjectId。
- ResourceMgr 对 Object provider row 使用 `obj->ID()`。
- Default Font 若作为 Object 处理，写入其 ObjectId；如果它与 global/sub asset 指向同一对象，必须避免重复对象行或明确记录其独立关系。
- `CpuPayloadContext::Claim` 共享块去重行为保持不变。
- Payload coverage note 必须继续说明它不包含 Object / Allocator / Node overhead、references、GPU backing。

### B. Mesh owner containers

优先迁移 Mesh 的长期持有容器：

- `_vertices`
- `_normals`
- `_tangents`
- `_colors`
- `_uvs`
- `_submeshes`
- `_bounds`
- `_triangle_bounds`
- `_triangle_data`
- `_bvh_nodes`
- `_submesh_bvh_node_ranges`
- `_index_buffers`
- SkeletonMesh `_bone_weights` / `_bone_indices` / `_previous_vertices`

`Mesh::Submesh::_indices` 是嵌套容器，必须使用同一个 Mesh OwnerId；不能只给外层 `_submeshes` 归因。

`ImportedMaterialInfo` 的 `std::string` / 标准 `Vector` 可以先保留 Payload-only 覆盖，但在 Coverage Note 中明确它们未被 Owner-aware Allocator 捕获。

### C. Construction / import / move

- Mesh 的基类 Object 在成员构造前已生成 ID；Mesh 构造时用 `ID()` 初始化 OwnedHeapVector allocator。
- `MeshArtifact` / FBX / GLTF 导入临时容器可以继续使用普通 HeapVector（OwnerId invalid）。
- `SetVertices` / `SetDerivedData` / `AddSubmesh` 等接收临时 HeapVector 的接口，需要把元素移动到 Mesh 自己的 Owner allocator 中；不能直接让源 allocator 的 OwnerId 传播进目标。
- 对临时源使用 move iterator / reserve / assign，避免不必要的逐元素复制；目标 allocation 必须记录 Mesh ID。
- Mesh Copy / Move 当前已删除，保持该约束。
- Nested Submesh 构造必须显式传递 Mesh OwnerId。
- 不同 Owner 容器不得直接 swap。

### D. Measurement semantics

- Payload Used：容器 size 对应的数据字节。
- Payload Capacity：容器 capacity 对应的数据字节。
- CPU Requested：自研 Allocator 接收到的原始请求字节。
- Allocator Charge：small allocation 的 Bin Block Size；system allocation 为 allocator 请求的系统分配尺寸。
- Page Reserved：独立全局 / Arena 统计，不分摊到 Mesh。
- Payload 与 CPU Allocation 是交叉验证关系，不是可相加的两部分。

## Baseline

- Mesh 已有 `GetCpuPayloadUsage()`，SkeletonMesh 有覆盖。
- Mesh 大型容器已使用 `HeapVector<..., kResource>`，但这些容器当前没有 ObjectId。
- `ImportedMaterialInfo` 和部分 metadata 仍用标准 allocator。
- `ResourceMgr` 以字符串 `object:<id>` 生成 Payload row identity，没有 typed ObjectId。

## Target Outcome

一个合成 Mesh 的统计能够同时得到：

- `ObjectId` 与 Name / Type。
- CPU Payload Used / Capacity。
- CPU Owner Allocation Requested / Allocator Charge / Count，按 Tag 可展开。
- Coverage Note 说明标准容器、对象本体等未归因部分。

Owner Allocation 只统计 Owner-aware allocator 实际经过的内存，不允许为了让数值接近 Payload 而伪造分配记录。

## Relevant Files

- `Engine/Inc/Render/Mesh.h`
- `Engine/Src/Render/Mesh.cpp`
- `Engine/Inc/Assets/MeshArtifact.h`
- `Engine/Src/Assets/MeshArtifact.cpp`
- `Engine/Inc/Framework/Common/CpuPayload.h`
- `Engine/Inc/Framework/Common/MemoryTelemetryTypes.h`
- `Engine/Src/Framework/Common/ResourceMgr.cpp`
- `Engine/Inc/Framework/Core/Containers/AllocatorContainers.h`

## Milestones

1. Add typed ObjectId to CPU Payload object DTO and ResourceMgr capture.
2. Migrate Mesh persistent containers to OwnedHeapVector.
3. Migrate nested Submesh indices and SkeletonMesh payload containers.
4. Audit artifact / FBX / GLTF handoff and ensure OwnerId is rebound at Mesh boundary.
5. Add Mesh owner allocation / payload consistency fixture.

## Current Milestone

M2.

## Progress

- [x] Typed ObjectId added to payload rows.
- [x] Mesh constructor initializes owner-aware members.
- [x] All nested Submesh indices use Mesh OwnerId.
- [x] SkeletonMesh owner containers migrated.
- [x] Import / artifact handoff audited.
- [x] Mesh fixture passes.

## Decision Log

- Mesh is the first owner-aware asset; do not broaden migration to Texture / Animation.
- Standard metadata containers remain Payload-only for now.
- Object size and shared_ptr control block are outside per-owner allocation stats.

## Surprises & Discoveries

Record any Mesh API / parser ownership issue discovered during migration.

## Validation

Create a synthetic Mesh with known Vertices / Normals / UV / Indices / BVH data:

1. Assert `GetCpuPayloadUsage()` Used / Capacity matches known container contents.
2. Query Owner allocation stats for `mesh.ID()` and `EMemoryTag::kResource`.
3. Assert major OwnedHeapVector allocations are attributed to Mesh ID.
4. Verify temporary import vectors with OwnerId 0 do not remain attributed to Owner 0 after transfer into Mesh.
5. Verify nested Submesh `_indices` are included under Mesh OwnerId.
6. Verify SkeletonMesh extra vectors use the same ObjectId.
7. Destroy Mesh and verify active Owner allocation bytes/count return to baseline after allocator deallocation.
8. Confirm Payload can exceed Owner Allocation because standard strings / metadata remain outside Owner-aware allocator; this is expected and must be documented.

Run the targeted Mesh / Asset test and one Engine incremental Debug build at milestone end.

## Acceptance Criteria

- [x] Every listed persistent Mesh / SkeletonMesh container uses Mesh OwnerId.
- [x] No manual `_memory_bytes` counter is added to Mesh.
- [x] Payload provider remains the source of Payload metrics.
- [x] ResourceMgr row contains typed ObjectId.
- [x] Import handoff does not leak temporary OwnerId into persistent Mesh allocations.
- [x] Mesh teardown releases its owner-tracked allocations.
- [x] Coverage clearly distinguishes Payload from Owner-tracked Allocation.

## Known Follow-ups

- Texture / Animation / Skeleton assets may be migrated after this pilot.
- ImportedMaterialInfo standard strings/vectors remain Payload-only.
- Object and shared_ptr control block allocation remains unowned.

## Outcomes

PASS — 2026-12-02: Engine Debug build; MeshMemoryAccountingSmoke 88 checks, AssetHeapContainersSmoke 41 checks, offscreen MemoryTelemetrySmoke 91 checks, all zero failures. Evidence F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M2/. Payload/Owner differences from standard name storage and Debug STL proxies are explicitly reported; serialization round trip passes.

## Resume Protocol

After M2 acceptance, do not immediately migrate every asset. Proceed to M3 GPU ownership. Use Mesh as the reference owner contract.
