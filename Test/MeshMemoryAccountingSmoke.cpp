#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Render/Mesh.h"
#include "Render/ShaderInterop.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    struct InspectableMesh final : Mesh
    {
        using Mesh::Mesh;
        const void *SubmeshStorage() const noexcept { return _submeshes.data(); }
        size_t SubmeshCapacity() const noexcept { return _submeshes.capacity(); }
        const void *BvhRangeStorage() const noexcept { return _submesh_bvh_node_ranges.data(); }
        void ResizeNullIndexSlots(size_t count) { _index_buffers.resize(count); }
        const void *IndexSlotsStorage() const noexcept { return _index_buffers.data(); }
        size_t IndexSlotsCapacity() const noexcept { return _index_buffers.capacity(); }
        void AssignStoredUVs(u8 channel, std::span<const Vector2f> values) { _uvs[channel].assign(values.begin(), values.end()); }
    };

    u32 s_checks = 0u;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition) throw std::runtime_error(message);
    }

    Vector<AllocatorOwnerTagStats> CaptureOwner(ObjectId owner_id)
    {
        Vector<AllocatorOwnerTagStats> stats;
        Check(Allocator::Get().CaptureOwnerStats(owner_id, stats), "Debug owner allocation capture is available");
        return stats;
    }

    u64 OwnerRequested(ObjectId owner_id)
    {
        u64 bytes = 0u;
        for (const auto &row : CaptureOwner(owner_id)) bytes += row._requested_bytes;
        return bytes;
    }

    u64 OwnerCharge(ObjectId owner_id)
    {
        u64 bytes = 0u;
        for (const auto &row : CaptureOwner(owner_id)) bytes += row._allocator_charge_bytes;
        return bytes;
    }

    u64 DataRequested(ObjectId owner_id, std::span<const void *const> addresses)
    {
        Vector<AllocatorAllocationSnapshot> allocations;
        Allocator::Get().CaptureActiveAllocations(allocations);
        u64 bytes = 0u;
        for (const auto &allocation : allocations)
            if (allocation._owner_id == owner_id && std::find(addresses.begin(), addresses.end(),
                reinterpret_cast<const void *>(allocation._address)) != addresses.end()) bytes += allocation._requested_size;
        return bytes;
    }

    const AllocatorAllocationSnapshot *FindAllocation(const Vector<AllocatorAllocationSnapshot> &allocations, const void *address)
    {
        const auto value = reinterpret_cast<u64>(address);
        const auto found = std::find_if(allocations.begin(), allocations.end(), [value](const auto &entry)
        { return entry._address == value; });
        return found == allocations.end() ? nullptr : &*found;
    }

    void RequireOwnerAddress(ObjectId owner_id, const void *address, const char *message)
    {
        Check(address != nullptr, message);
        Vector<AllocatorAllocationSnapshot> allocations;
        Allocator::Get().CaptureActiveAllocations(allocations);
        const auto *allocation = FindAllocation(allocations, address);
        Check(allocation != nullptr && allocation->_owner_id == owner_id, message);
        Check(allocation != nullptr && allocation->_tag != nullptr && StringView(allocation->_tag) == "Resource", message);
    }

    template<typename T>
    HeapVector<T, EMemoryTag::kResource> MakeTemporary(std::initializer_list<T> values, size_t capacity)
    {
        HeapVector<T, EMemoryTag::kResource> result;
        result.reserve(capacity);
        result.insert(result.end(), values.begin(), values.end());
        return result;
    }

    u64 ExpectedMeshUsed(const Mesh &mesh, u64 bvh_range_count)
    {
        u64 bytes = 0u;
        bytes += mesh.GetVertices().size() * sizeof(Vector3f);
        bytes += mesh.GetNormals().size() * sizeof(Vector3f);
        bytes += mesh.GetTangents().size() * sizeof(Vector4f);
        bytes += mesh.GetColors().size() * sizeof(Color);
        for (u8 channel = 0u; channel < Mesh::kMaxUVChannels; ++channel)
            bytes += mesh.GetUVs(channel).size() * sizeof(Vector2f);
        bytes += mesh.SubmeshCount() * sizeof(Mesh::Submesh);
        for (u16 index = 0u; index < mesh.SubmeshCount(); ++index)
            bytes += mesh.GetIndices(index).size() * sizeof(u32);
        bytes += mesh.BoundBox().size() * sizeof(AABB);
        bytes += mesh.GetTriangleBounds().size() * sizeof(AABB);
        bytes += mesh.GetTriangleData().size() * sizeof(TriangleData);
        bytes += mesh.GetBVHNodes().size() * sizeof(BVHNode);
        bytes += bvh_range_count * sizeof(Vector2UInt);
        bytes += mesh.SubmeshCount() * sizeof(Ref<IndexBuffer>);
        return bytes;
    }

    void TestMeshAccounting()
    {
        ObjectId mesh_id = kInvalidObjectId;
        {
            InspectableMesh mesh(String{});
            mesh_id = mesh.ID();

            auto vertices = MakeTemporary<Vector3f>({{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f},
                                                     {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}, 6u);
            const void *temporary_vertices = vertices.data();
            RequireOwnerAddress(kInvalidObjectId, temporary_vertices, "import temporary vertices begin unowned");
            mesh.SetVertices(std::move(vertices));
            RequireOwnerAddress(mesh_id, mesh.GetVertices().data(), "persistent vertices are rebound to Mesh ObjectId");
            Check(mesh.GetVertices().data() != temporary_vertices, "owner transfer allocates storage for Mesh");

            auto normals = MakeTemporary<Vector3f>({{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f},
                                                     {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f}}, 5u);
            mesh.SetNormals(std::move(normals));
            mesh.SetTangents(MakeTemporary<Vector4f>({{1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f},
                                                       {1.0f, 0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f, 1.0f}}, 4u));
            mesh.SetColors(MakeTemporary<Color>({Color(1.0f), Color(0.5f), Color(0.25f), Color(0.0f)}, 4u));
            mesh.SetUVs(MakeTemporary<Vector2f>({{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}}, 4u), 0u);
            mesh.SetUVs(MakeTemporary<Vector2f>({{0.25f, 0.25f}, {0.75f, 0.75f}, {0.5f, 0.5f}}, 3u), 1u);
            // Public setters currently support channels 0/1 only. Exercise the other stored containers without expanding rendering behavior.
            const std::array<Vector2f, 2> uv2{{{0.125f, 0.125f}, {0.875f, 0.875f}}};
            const std::array<Vector2f, 1> uv3{{{0.5f, 0.5f}}};
            mesh.AssignStoredUVs(2u, uv2);
            mesh.AssignStoredUVs(3u, uv3);

            auto indices_a = MakeTemporary<u32>({0u, 1u, 2u, 0u, 2u, 3u}, 8u);
            const void *temporary_indices_a = indices_a.data();
            mesh.AddSubmesh(std::move(indices_a));
            auto indices_b = MakeTemporary<u32>({0u, 2u, 1u}, 4u);
            mesh.AddSubmesh(std::move(indices_b));
            RequireOwnerAddress(mesh_id, mesh.GetIndices(0u).data(), "nested submesh indices use Mesh ObjectId");
            RequireOwnerAddress(mesh_id, mesh.GetIndices(1u).data(), "each nested submesh index array uses Mesh ObjectId");
            RequireOwnerAddress(mesh_id, mesh.SubmeshStorage(), "outer Submesh vector allocation uses Mesh ObjectId");
            Check(mesh.GetIndices(0u).data() != temporary_indices_a, "nested index storage is rebound at Mesh boundary");

            Vector<AllocatorAllocationSnapshot> active_allocations;
            Allocator::Get().CaptureActiveAllocations(active_allocations);
            const auto *outer_submeshes = FindAllocation(active_allocations, mesh.SubmeshStorage());
            Check(outer_submeshes != nullptr && outer_submeshes->_requested_size == mesh.SubmeshCapacity() * sizeof(Mesh::Submesh),
                  "outer Submesh allocation request matches its active capacity");

            const std::array<AABB, 3> bounds{{AABB(Vector3f{0, 0, 0}, Vector3f{1, 1, 1}),
                                               AABB(Vector3f{0, 0, 0}, Vector3f{1, 0, 0}),
                                               AABB(Vector3f{0, 0, 0}, Vector3f{0, 1, 0})}};
            mesh.SetBounds(bounds);
            auto triangle_bounds = MakeTemporary<AABB>({AABB(Vector3f{0, 0, 0}, Vector3f{1, 1, 0}),
                                                         AABB(Vector3f{0, 0, 0}, Vector3f{1, 0, 0})}, 3u);
            auto triangle_data = MakeTemporary<TriangleData>({TriangleData{}, TriangleData{}}, 3u);
            auto bvh_nodes = MakeTemporary<BVHNode>({BVHNode{}, BVHNode{}, BVHNode{}}, 4u);
            auto bvh_ranges = MakeTemporary<Vector2UInt>({Vector2UInt{0u, 2u}, Vector2UInt{2u, 1u}}, 3u);
            mesh.SetDerivedData(std::move(triangle_bounds), std::move(triangle_data), std::move(bvh_nodes), std::move(bvh_ranges), 3u);
            RequireOwnerAddress(mesh_id, mesh.BvhRangeStorage(), "submesh BVH range allocation uses Mesh ObjectId");
            mesh.ResizeNullIndexSlots(2u);

            RequireOwnerAddress(mesh_id, mesh.GetNormals().data(), "normal stream allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.GetTangents().data(), "tangent stream allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.GetColors().data(), "color stream allocation attributed to Mesh");
            for (u8 channel = 0u; channel < Mesh::kMaxUVChannels; ++channel)
                RequireOwnerAddress(mesh_id, mesh.GetUVs(channel).data(), "all four UV channel allocations attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.BoundBox().data(), "bounds allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.GetTriangleBounds().data(), "triangle bounds allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.GetTriangleData().data(), "triangle data allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.GetBVHNodes().data(), "BVH allocation attributed to Mesh");
            RequireOwnerAddress(mesh_id, mesh.IndexSlotsStorage(), "null IndexBuffer reference slots use Mesh ObjectId");

            active_allocations.clear();
            Allocator::Get().CaptureActiveAllocations(active_allocations);
            const auto *index_slots = FindAllocation(active_allocations, mesh.IndexSlotsStorage());
            Check(index_slots != nullptr && index_slots->_requested_size == mesh.IndexSlotsCapacity() * sizeof(Ref<IndexBuffer>),
                  "IndexBuffer reference slot allocation request matches capacity");

            const auto payload = mesh.GetCpuPayloadUsage();
            auto name_usage = CpuPayloadUsage::Known("Independent standard name storage");
            name_usage.AddString(mesh.Name());
            Check(payload._available, "Mesh payload is available");
            Check(payload._used_bytes == name_usage._used_bytes + ExpectedMeshUsed(mesh, 2u), "Mesh payload used bytes equal known vectors and name");
            const std::array<const void *, 17> data_addresses{{mesh.GetVertices().data(), mesh.GetNormals().data(), mesh.GetTangents().data(),
                mesh.GetColors().data(), mesh.GetUVs(0u).data(), mesh.GetUVs(1u).data(), mesh.GetUVs(2u).data(), mesh.GetUVs(3u).data(),
                mesh.SubmeshStorage(), mesh.GetIndices(0u).data(), mesh.GetIndices(1u).data(), mesh.BoundBox().data(),
                mesh.GetTriangleBounds().data(), mesh.GetTriangleData().data(), mesh.GetBVHNodes().data(), mesh.BvhRangeStorage(), mesh.IndexSlotsStorage()}};
            const auto data_requested = DataRequested(mesh_id, data_addresses);
            const auto owner_requested = OwnerRequested(mesh_id);
            std::cout << "Mesh CPU payload_used=" << payload._used_bytes << " payload_capacity=" << payload._capacity_bytes
                      << " owner_requested=" << owner_requested << " vector_data_requested=" << data_requested
                      << " name_capacity=" << name_usage._capacity_bytes << " ancillary_owner_requests=" << owner_requested - data_requested << '\n';
            Check(payload._capacity_bytes == name_usage._capacity_bytes + data_requested && owner_requested >= data_requested,
                  "known vector-data allocations reconcile with payload capacity independently from name and STL allocator metadata");
            Check(OwnerCharge(mesh_id) >= OwnerRequested(mesh_id), "allocator charge is reported independently and covers requests");
            Check(payload._capacity_bytes >= payload._used_bytes, "Mesh payload capacity covers used bytes");

            const auto owner_before_metadata = CaptureOwner(mesh_id);
            u64 requested_before_metadata = 0u;
            u64 count_before_metadata = 0u;
            for (const auto &row : owner_before_metadata)
            {
                Check(row._tag == EMemoryTag::kResource, "Mesh persistent arrays retain Resource tag");
                requested_before_metadata += row._requested_bytes;
                count_before_metadata += row._allocation_count;
            }
            Mesh::ImportedMaterialInfo material;
            material._name = std::string(256u, 'm');
            material._local_id = String(std::string(224u, 'l'));
            material._binding_key = String(std::string(240u, 'b'));
            material._textures[0] = std::string(192u, 't');
            mesh.AddCacheMaterial(std::move(material));
            const auto payload_with_metadata = mesh.GetCpuPayloadUsage();
            u64 requested_after_metadata = 0u;
            u64 count_after_metadata = 0u;
            for (const auto &row : CaptureOwner(mesh_id))
            {
                requested_after_metadata += row._requested_bytes;
                count_after_metadata += row._allocation_count;
            }
            Check(payload_with_metadata._used_bytes > payload._used_bytes, "long metadata strings increase CPU Payload bytes");
            Check(requested_after_metadata == requested_before_metadata && count_after_metadata == count_before_metadata,
                  "standard metadata strings/vector remain Payload-only, outside Owner Allocation");
            Check(std::string_view(payload._coverage_note).find("metadata") != std::string_view::npos,
                  "Mesh payload coverage note calls out metadata coverage");
        }

        Check(CaptureOwner(mesh_id).empty(), "Mesh destruction releases all active Owner allocations");
    }

    void TestSkeletonMeshAccounting()
    {
        ObjectId mesh_id = kInvalidObjectId;
        {
            SkeletonMesh mesh(String{});
            mesh_id = mesh.ID();
            mesh.SetVertices(MakeTemporary<Vector3f>({{0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}, 3u));
            mesh.SetBoneWeights(MakeTemporary<Vector4f>({{1.0f, 0.0f, 0.0f, 0.0f}, {0.75f, 0.25f, 0.0f, 0.0f}}, 3u));
            mesh.SetBoneIndices(MakeTemporary<Vector4D<u32>>({Vector4D<u32>{0u}, Vector4D<u32>{1u}}, 3u));
            RequireOwnerAddress(mesh_id, mesh.GetVertices().data(), "SkeletonMesh base geometry uses inherited ObjectId");
            RequireOwnerAddress(mesh_id, mesh.GetBoneWeights().data(), "bone weights use SkeletonMesh ObjectId");
            RequireOwnerAddress(mesh_id, mesh.GetBoneIndices().data(), "bone indices use SkeletonMesh ObjectId");

            const auto payload = mesh.GetCpuPayloadUsage();
            auto name_usage = CpuPayloadUsage::Known("Independent standard name storage");
            name_usage.AddString(mesh.Name());
            const u64 expected_used = mesh.GetVertices().size() * sizeof(Vector3f) +
                mesh.GetBoneWeights().size() * sizeof(Vector4f) + mesh.GetBoneIndices().size() * sizeof(Vector4D<u32>);
            Check(payload._available && payload._used_bytes == name_usage._used_bytes + expected_used,
                  "SkeletonMesh payload includes known geometry, bone arrays and standard name");
            const std::array<const void *, 3> data_addresses{{mesh.GetVertices().data(), mesh.GetBoneWeights().data(), mesh.GetBoneIndices().data()}};
            Check(payload._capacity_bytes == name_usage._capacity_bytes + DataRequested(mesh_id, data_addresses),
                  "SkeletonMesh vector-data capacity reconciles independently from name and ancillary Owner allocations");
            Check(std::string_view(payload._coverage_note).find("previous vertices") != std::string_view::npos,
                  "SkeletonMesh payload documents retained previous-vertex coverage");
        }
        Check(CaptureOwner(mesh_id).empty(), "SkeletonMesh destruction releases all active Owner allocations");
    }
}

int main()
{
    Ailu::Allocator::Init();
    Ailu::LogMgr::Init();
    int result = 0;
    try
    {
        TestMeshAccounting();
        TestSkeletonMeshAccounting();
        std::cout << "MeshMemoryAccountingSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "MeshMemoryAccountingSmoke FAIL: " << error.what() << '\n';
        result = 1;
    }
    Ailu::Allocator::Shutdown();
    Ailu::LogMgr::Shutdown();
    return result;
}
