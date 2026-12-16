#include "Render/GpuResourceRegistry.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryDebugService.h"
#include "Objects/Object.h"
#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/GpuResource.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string_view>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::RHI::DX12;

    u32 s_checks = 0u;
    u32 s_failures = 0u;
    String s_adapter_name = "Unavailable";

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    const GpuNativeAllocationInfo *FindAllocation(const GpuMemorySnapshot &snapshot, u64 allocation_id)
    {
        const auto found = std::find_if(snapshot._allocations.begin(), snapshot._allocations.end(),
            [allocation_id](const auto &entry) { return entry._allocation_id == allocation_id; });
        return found == snapshot._allocations.end() ? nullptr : &*found;
    }

    u32 FindOwnerAllocationCount(const GpuMemorySnapshot &snapshot, ObjectId resource_id, ObjectId owner_id)
    {
        return static_cast<u32>(std::count_if(snapshot._allocations.begin(), snapshot._allocations.end(),
            [resource_id, owner_id](const auto &entry)
            { return entry._resource_object_id == resource_id && entry._owner_object_id == owner_id && entry._managed; }));
    }

    D3D12_RESOURCE_DESC BufferDesc(u64 size)
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1u;
        desc.DepthOrArraySize = 1u;
        desc.MipLevels = 1u;
        desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return desc;
    }

    void TestStandaloneLedger(D3DContext &context)
    {
        GraphicsContext::Get().WaitForGpu();
        D3DGpuMemoryAllocatorConfig config;
        config._heap_size = 2ull * 1024ull * 1024ull;
        config._large_resource_threshold = config._heap_size;
        D3DGpuMemoryAllocator allocator(context.GetDevice(), config);

        ObjectId resource_id = kInvalidObjectId;
        ObjectId owner_id = kInvalidObjectId;
        u64 retiring_allocation_id = 0u;
        {
            Object owner("GpuLedgerOwnerLifetime");
            owner_id = owner.ID();
            auto desc = BufferDesc(64ull * 1024ull);
            D3DGpuResourceRequest request{desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                          owner_id + 10000u, owner_id};
            resource_id = request._resource_object_id;
            auto placed = allocator.CreateResource(request);
            Check(static_cast<bool>(placed), "Owner-tagged placed allocation is created");
            Check(placed._allocation._resource_object_id == resource_id && placed._allocation._owner_object_id == owner_id,
                  "placed result retains separate resource and logical owner IDs");
            Check(placed._allocation._kind == EGpuAllocationKind::kPlaced,
                  "small standalone buffer exercises a placed native allocation");
            retiring_allocation_id = placed._allocation._allocation_id;
            placed._resource.Reset();

            auto snapshot = allocator.CaptureSnapshot(true);
            const auto *retiring = FindAllocation(snapshot, retiring_allocation_id);
            Check(retiring != nullptr && retiring->_retiring && retiring->_resource_object_id == resource_id &&
                      retiring->_owner_object_id == owner_id,
                  "native destruction keeps numeric owner metadata while allocation retires");
        }

        auto snapshot = allocator.CaptureSnapshot(true);
        const auto *retiring = FindAllocation(snapshot, retiring_allocation_id);
        Check(retiring != nullptr && retiring->_owner_object_id == owner_id,
              "destroying owner Object does not erase retiring allocation identity");
        allocator.Collect(6u, 7u);
        snapshot = allocator.CaptureSnapshot(true);
        retiring = FindAllocation(snapshot, retiring_allocation_id);
        Check(retiring != nullptr && retiring->_retiring && retiring->_retire_fence == 7u && retiring->_owner_object_id == owner_id,
              "retiring identity remains while the submitted fence is incomplete");
        allocator.Collect(7u, 7u);
        snapshot = allocator.CaptureSnapshot(true);
        Check(FindAllocation(snapshot, retiring_allocation_id) == nullptr,
              "owner-tagged retiring allocation disappears after its fence completes");

        const auto unowned_desc = BufferDesc(32ull * 1024ull);
        D3DGpuResourceRequest unowned_request{unowned_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr};
        auto unowned_native = allocator.CreateResource(unowned_request);
        Check(static_cast<bool>(unowned_native), "unowned managed fixture allocation is created");
        const auto unowned_snapshot = allocator.CaptureSnapshot(true);
        const auto unowned_aggregate = MemoryDebugService::AggregateGpuAllocations(unowned_snapshot);
        Check(unowned_aggregate._available && unowned_aggregate._unowned_allocation_count == 1u &&
                  unowned_aggregate._unowned_bytes == unowned_native._allocation._size && unowned_aggregate._owners.empty(),
              "managed physical bytes without an owner are reported separately, never as a zero-byte object row");
        const auto unavailable_aggregate = MemoryDebugService::AggregateGpuAllocations(GpuMemorySnapshot{});
        Check(!unavailable_aggregate._available && unavailable_aggregate._owners.empty(),
              "unavailable physical details remain unavailable instead of becoming zero allocations");
        unowned_native._resource.Reset();
        allocator.Collect(0u, 0u);

        const auto texture_desc = [&]
        {
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = 16u;
            desc.Height = 16u;
            desc.DepthOrArraySize = 1u;
            desc.MipLevels = 1u;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1u;
            desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            return desc;
        }();
        Object texture_owner("GpuLedgerTextureOwner");
        const auto texture_size = context.GetDevice()->GetResourceAllocationInfo(0u, 1u, &texture_desc).SizeInBytes;
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = 1u;
        heap.VisibleNodeMask = 1u;
        Microsoft::WRL::ComPtr<ID3D12Resource> committed_texture;
        const auto native_result = context.GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture_desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&committed_texture));
        Check(SUCCEEDED(native_result) && committed_texture != nullptr, "committed test texture is created by D3D12");
        if (committed_texture)
        {
            const u64 texture_resource_id = texture_owner.ID() + 20000u;
            Check(SUCCEEDED(allocator.TagCommittedResource(committed_texture.Get(), EGpuFallbackReason::kDisabled,
                  GpuResourceIdentity{texture_resource_id, texture_owner.ID()})),
                  "committed texture registration accepts separate resource/owner IDs");
            Check(SUCCEEDED(allocator.TagCommittedResource(committed_texture.Get(), EGpuFallbackReason::kDisabled,
                  GpuResourceIdentity{texture_resource_id, texture_owner.ID()})),
                  "committed texture registration with the same identity is idempotent");
            Check(FAILED(allocator.TagCommittedResource(committed_texture.Get(), EGpuFallbackReason::kDisabled,
                  GpuResourceIdentity{texture_resource_id, texture_owner.ID() + 1u})),
                  "committed texture registration rejects a conflicting owner identity");
            GpuAllocationInfo allocation;
            Check(allocator.TryGetAllocationInfo(committed_texture.Get(), allocation) && allocation._size == texture_size &&
                      allocation._resource_object_id == texture_resource_id && allocation._owner_object_id == texture_owner.ID(),
                  "committed texture ledger retains owner and native allocation size");
            committed_texture.Reset();
            allocator.Collect(0u, 0u);
        }

        const auto committed_buffer_desc = BufferDesc(64ull * 1024ull);
        const u64 committed_buffer_size = context.GetDevice()->GetResourceAllocationInfo(0u, 1u, &committed_buffer_desc).SizeInBytes;
        Microsoft::WRL::ComPtr<ID3D12Resource> committed_buffer;
        const auto committed_buffer_result = context.GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE,
            &committed_buffer_desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&committed_buffer));
        Check(SUCCEEDED(committed_buffer_result) && committed_buffer != nullptr, "committed fallback buffer is created");
        if (committed_buffer)
        {
            Object buffer_owner("GpuLedgerCommittedBufferOwner");
            const GpuResourceIdentity identity{buffer_owner.ID() + 30000u, buffer_owner.ID()};
            Check(SUCCEEDED(allocator.TagCommittedResource(committed_buffer.Get(), EGpuFallbackReason::kDisabled, identity,
                  committed_buffer_size, D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT)),
                  "committed fallback buffer enters the ledger with separate identity fields");
            GpuAllocationInfo committed_info;
            Check(allocator.TryGetAllocationInfo(committed_buffer.Get(), committed_info) &&
                      committed_info._resource_object_id == identity._resource_object_id && committed_info._owner_object_id == identity._owner_object_id,
                  "committed fallback buffer snapshot retains ResourceId and OwnerId");
            committed_buffer.Reset();
            allocator.Collect(0u, 0u);
        }

        Microsoft::WRL::ComPtr<ID3D12Resource> external;
        const auto external_result = context.GetDevice()->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture_desc,
            D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&external));
        Check(SUCCEEDED(external_result), "unregistered external native texture is created");
        GpuAllocationInfo external_info;
        Check(external != nullptr && !allocator.TryGetAllocationInfo(external.Get(), external_info),
              "unregistered external texture remains absent from managed ledger");
        external.Reset();
        allocator.Collect(0u, 0u);

        snapshot = allocator.CaptureSnapshot(true);
        Check(snapshot._allocations.empty(), "standalone owner fixture drains all tagged physical allocations");
        allocator.Trim(true);
        allocator.ShutdownAfterQueueStopped();
    }

    void TestWrappers()
    {
        auto &graphics = GraphicsContext::Get();
        graphics.WaitForGpu();
        auto &context = static_cast<D3DContext &>(graphics);

        Mesh mesh("GpuOwnerMeshFixture");
        const std::array<Vector3f, 3> vertices{{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}};
        const std::array<Vector3f, 3> normals{{{0, 0, 1}, {0, 0, 1}, {0, 0, 1}}};
        const std::array<Vector2f, 3> uvs{{{0, 0}, {1, 0}, {0, 1}}};
        const std::array<Vector4f, 3> tangents{{{1, 0, 0, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}}};
        const std::array<u32, 3> indices_a{{0u, 1u, 2u}};
        const std::array<u32, 3> indices_b{{2u, 1u, 0u}};
        mesh.SetVertices(vertices);
        mesh.SetNormals(normals);
        mesh.SetUVs(uvs, 0u);
        mesh.SetTangents(tangents);
        mesh.AddSubmesh(indices_a);
        mesh.AddSubmesh(indices_b);
        mesh.Apply();
        // The offscreen fixture disables the render worker. EndFrame drains each queued resource upload once.
        graphics.EndFrame();
        graphics.WaitForGpu();

        const auto mesh_id = mesh.ID();
        const auto vertex_id = mesh.GetVertexBuffer()->ID();
        const auto index0_id = mesh.GetIndexBuffer(0u)->ID();
        const auto index1_id = mesh.GetIndexBuffer(1u)->ID();
        Check(mesh.GetVertexBuffer()->AllocationOwnerId() == mesh_id && mesh.GetIndexBuffer(0u)->AllocationOwnerId() == mesh_id &&
                  mesh.GetIndexBuffer(1u)->AllocationOwnerId() == mesh_id,
              "Mesh exclusively owned child wrappers inherit Mesh ObjectId as allocation owner");
        Check(vertex_id != index0_id && vertex_id != index1_id && index0_id != index1_id,
              "Mesh vertex and index wrappers retain distinct resource ObjectIds");

        auto snapshot = graphics.QueryGpuMemorySnapshot(true);
        const auto adapter_stats = graphics.QueryDxgiVideoMemoryStats();
        s_adapter_name = adapter_stats._available ? adapter_stats._adapter_name : "Unavailable: "+adapter_stats._unavailable_reason;
        Check(snapshot._available && snapshot._details_included, "detailed GPU ledger is available for wrapper attribution");
        Check(FindOwnerAllocationCount(snapshot, vertex_id, mesh_id) >= 4u,
              "VertexBuffer native allocations include every uploaded stream under Mesh owner");
        Check(FindOwnerAllocationCount(snapshot, index0_id, mesh_id) >= 1u && FindOwnerAllocationCount(snapshot, index1_id, mesh_id) >= 1u,
              "each Mesh submesh IndexBuffer native allocation retains its own resource ID and shared Mesh owner");
        std::ofstream mesh_allocations(std::filesystem::current_path() / "mesh-gpu-allocations.csv");
        mesh_allocations << "allocation_id,resource_object_id,owner_object_id,allocation_size,placed,retiring\n";
        for (const auto &allocation : snapshot._allocations)
            if (allocation._managed && allocation._owner_object_id == mesh_id)
                mesh_allocations << allocation._allocation_id << ',' << allocation._resource_object_id << ',' << allocation._owner_object_id << ','
                                 << allocation._allocation_size << ',' << allocation._placed << ',' << allocation._retiring << '\n';

        const auto duplicated = MemoryDebugService::AggregateGpuAllocations(snapshot);
        u64 ledger_live = 0u;
        u64 ledger_retiring = 0u;
        for (const auto &allocation : snapshot._allocations)
            if (allocation._managed && allocation._owner_object_id != kInvalidObjectId)
            {
                if (allocation._retiring) ledger_retiring += allocation._allocation_size;
                else ledger_live += allocation._allocation_size;
            }
        u64 aggregate_live = 0u;
        u64 aggregate_retiring = 0u;
        for (const auto &row : duplicated._owners)
        {
            aggregate_live += row._live_bytes;
            aggregate_retiring += row._retiring_bytes;
        }
        Check(duplicated._available && aggregate_live + aggregate_retiring == ledger_live + ledger_retiring,
              "owner aggregation reconciles against unique managed AllocationId ledger bytes");

        if (!snapshot._allocations.empty())
        {
            const auto owned = std::find_if(snapshot._allocations.begin(), snapshot._allocations.end(),
                [](const auto &entry) { return entry._managed && entry._owner_object_id != kInvalidObjectId; });
            if (owned != snapshot._allocations.end())
            {
                auto missing_resource = snapshot;
                missing_resource._allocations.clear();
                auto missing_resource_record = *owned;
                missing_resource_record._resource_object_id = kInvalidObjectId;
                missing_resource._allocations.push_back(missing_resource_record);
                const auto partial_owner = MemoryDebugService::AggregateGpuAllocations(missing_resource);
                Check(partial_owner._partial && partial_owner._owners.size() == 1u &&
                          partial_owner._owners[0]._owner_id == owned->_owner_object_id &&
                          partial_owner._owners[0]._live_bytes + partial_owner._owners[0]._retiring_bytes == owned->_allocation_size,
                      "missing resource identity lowers coverage while preserving the separately known owner bytes");

                auto identical = snapshot;
                identical._allocations.push_back(*owned);
                const auto deduplicated = MemoryDebugService::AggregateGpuAllocations(identical);
                Check(deduplicated._duplicate_allocation_count == 1u,
                      "physical owner aggregation ignores an identical duplicate AllocationId record");
                u64 deduplicated_total = 0u;
                for (const auto &row : deduplicated._owners) deduplicated_total += row._live_bytes + row._retiring_bytes;
                Check(deduplicated_total == aggregate_live + aggregate_retiring,
                      "identical duplicated physical record does not change owner byte totals");

                auto conflict = snapshot;
                auto conflicting = *owned;
                conflicting._allocation_size += 4096u;
                conflict._allocations.push_back(conflicting);
                const auto rejected = MemoryDebugService::AggregateGpuAllocations(conflict);
                Check(rejected._partial && rejected._conflicting_allocation_count == 1u,
                      "conflicting duplicate AllocationId is excluded and lowers aggregate coverage");

                auto metadata_conflict = snapshot;
                auto conflicting_metadata = *owned;
                conflicting_metadata._heap_capacity += 4096u;
                metadata_conflict._allocations.push_back(conflicting_metadata);
                const auto metadata_rejected = MemoryDebugService::AggregateGpuAllocations(metadata_conflict);
                u64 metadata_conflict_total = 0u;
                for (const auto &row : metadata_rejected._owners)
                    metadata_conflict_total += row._live_bytes + row._retiring_bytes;
                Check(metadata_rejected._partial && metadata_rejected._conflicting_allocation_count == 1u &&
                          metadata_conflict_total + owned->_allocation_size == aggregate_live + aggregate_retiring,
                      "metadata-only duplicate conflict excludes the ambiguous AllocationId from physical totals");
            }
            else
                Check(false, "wrapper fixture contains at least one managed allocation with an explicit owner");
        }

        TextureDesc texture_desc(16u, 16u, ERenderTargetFormat::kDefault);
        auto texture = Texture2D::Create(texture_desc);
        texture->ApplySync();
        graphics.WaitForGpu();
        Check(texture->AllocationOwnerId() == texture->ID(), "Texture defaults its allocation owner to itself");
        snapshot = graphics.QueryGpuMemorySnapshot(true);
        const auto texture_id = texture->ID();
        const auto texture_allocations = FindOwnerAllocationCount(snapshot, texture_id, texture_id);
        Check(texture_allocations == 1u, "managed Texture native allocation carries self ResourceId and OwnerId");
        Check(!texture->SetAllocationOwnerId(mesh_id), "materialized Texture rejects a later owner change");

        auto render_texture = RenderTexture::Create(texture_desc, "GpuOwnerCommittedRenderTexture");
        graphics.WaitForGpu();
        snapshot = graphics.QueryGpuMemorySnapshot(true);
        const auto render_texture_id = render_texture->ID();
        const auto render_texture_native = std::find_if(snapshot._allocations.begin(), snapshot._allocations.end(),
            [render_texture_id](const auto &entry)
            { return entry._managed && entry._resource_object_id == render_texture_id && entry._owner_object_id == render_texture_id; });
        Check(render_texture_native != snapshot._allocations.end() && !render_texture_native->_placed,
              "RenderTexture factory records committed RTDS fallback allocation with self identity");

        ConstantBuffer *constant_a = ConstBufferPool::Acquire(256u);
        ConstantBuffer *constant_b = ConstBufferPool::Acquire(256u);
        graphics.WaitForGpu();
        snapshot = graphics.QueryGpuMemorySnapshot(true);
        Check(FindOwnerAllocationCount(snapshot, constant_a->ID(), constant_a->ID()) == 0u &&
                  FindOwnerAllocationCount(snapshot, constant_b->ID(), constant_b->ID()) == 0u,
              "shared ConstantBuffer pages do not create per-object physical ledger allocations");

        texture.reset();
        render_texture.reset();
        GpuResourceRegistry::Get().Sync(graphics.GetFenceValueGPU());
        graphics.WaitForGpu();
        GpuResourceRegistry::Get().Sync(graphics.GetFenceValueGPU());
        mesh.Clear();
    }

    void TestBufferVersionsAndCounter()
    {
        auto &graphics = GraphicsContext::Get();
        graphics.WaitForGpu();
        const RHI::BufferDesc version_desc{256u, RHI::EBufferUsage::kVertex, RHI::EMemoryUsage::kCpuUpload};
        auto versioned = GPUBuffer::Create(version_desc, "GpuOwnerVersionFixture");
        Object owner("GpuOwnerVersionFixture");
        Check(versioned->SetAllocationOwnerId(owner.ID()), "versioned GPUBuffer accepts its logical owner before materialization");
        graphics.EndFrame();
        graphics.WaitForGpu();
        std::array<u8, 64> bytes_a{};
        std::array<u8, 80> bytes_b{};
        versioned->SetPersistentData(bytes_a.data(), static_cast<u32>(bytes_a.size()));
        const auto version_a = versioned->CurrentDataVersion();
        versioned->SetPersistentData(bytes_b.data(), static_cast<u32>(bytes_b.size()));
        const auto version_b = versioned->CurrentDataVersion();
        Check(version_a.IsValid() && version_b.IsValid() && version_a._generation != version_b._generation,
              "GPUBuffer produces two valid distinct immutable data versions");

        auto command = RHICommandBufferPool::Get("GpuOwnerBufferVersions");
        auto *d3d_command = static_cast<D3DCommandBuffer *>(command.get());
        auto *d3d_buffer = static_cast<D3DGPUBuffer *>(versioned.get());
        Check(d3d_command->EnsureBufferVersion(d3d_buffer, version_a), "first immutable version materializes through command path");
        auto resource_a = d3d_command->ResolveBufferResource(d3d_buffer);
        Check(d3d_command->EnsureBufferVersion(d3d_buffer, version_b), "second immutable version materializes through command path");
        auto resource_b = d3d_command->ResolveBufferResource(d3d_buffer);
        GpuAllocationInfo allocation_a, allocation_b;
        auto &allocator = static_cast<D3DContext &>(graphics).GpuMemoryAllocator();
        Check(allocator.TryGetAllocationInfo(resource_a.Get(), allocation_a) && allocator.TryGetAllocationInfo(resource_b.Get(), allocation_b) &&
              allocation_a._allocation_id != allocation_b._allocation_id && allocation_a._resource_object_id == versioned->ID() &&
              allocation_b._resource_object_id == versioned->ID() && allocation_a._owner_object_id == owner.ID() &&
              allocation_b._owner_object_id == owner.ID(), "both exact native upload versions retain distinct allocation identities and the same owner");
        auto snapshot = graphics.QueryGpuMemorySnapshot(true);
        std::vector<u64> version_ids;
        for (const auto &allocation : snapshot._allocations)
            if (allocation._resource_object_id == versioned->ID() && allocation._owner_object_id == owner.ID())
                version_ids.push_back(allocation._allocation_id);
        Check(version_ids.size() >= 2u && version_ids[0] != version_ids[1],
              "two GPUBuffer upload versions each retain distinct physical AllocationIds and the same owner");
        Check(!versioned->SetAllocationOwnerId(owner.ID() + 1u), "materialized versioned GPUBuffer rejects owner reassignment");

        Render::BufferDesc counter_desc;
        counter_desc._size = 256u;
        counter_desc._element_num = 16u;
        counter_desc._element_size = 16u;
        counter_desc._target = EGPUBufferTarget::kStructured | EGPUBufferTarget::kCounter;
        auto counter = GPUBuffer::CreateSync(counter_desc, "GpuOwnerCounterFixture");
        graphics.WaitForGpu();
        snapshot = graphics.QueryGpuMemorySnapshot(true);
        Check(FindOwnerAllocationCount(snapshot, counter->ID(), counter->ID()) >= 2u,
              "GPUBuffer counter native allocation inherits wrapper ResourceId and OwnerId");

        command->ReleaseTrackedResources();
        RHICommandBufferPool::Release(command);
        resource_a.Reset();
        resource_b.Reset();
        counter.reset();
        versioned.reset();
        graphics.WaitForGpu();
    }

    int Run(const std::filesystem::path &out_dir)
    {
        std::filesystem::create_directories(out_dir);
        const auto run_root = out_dir / "runtime";
        std::filesystem::create_directories(run_root);
        std::filesystem::current_path(run_root);
        Application::SetAppCachePath((run_root / L"Cache").wstring());

        LogMgr::Init();
        ApplicationInitContext init;
        init._require_project = false;
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._enable_audio = false;
        ApplicationDesc desc;
        desc._window_width = 320u;
        desc._window_height = 200u;
        desc._gameview_width = 320u;
        desc._gameview_height = 200u;

        int result = 0;
        {
            Application app;
            const int init_result = app.Initialize(desc, init);
            Check(init_result == 0, "offscreen Application initializes DirectX context");
            if (init_result == 0)
            {
                app.SetMultiThreadRendering(false);
                auto &context = static_cast<D3DContext &>(GraphicsContext::Get());
                TestStandaloneLedger(context);
                TestBufferVersionsAndCounter();
                TestWrappers();
                GraphicsContext::Get().WaitForGpu();
                app.Finalize();
            }
            else
                result = 1;
        }
        LogMgr::Shutdown();

        std::ofstream report(out_dir / "gpu-owner-accounting-smoke.txt");
        report << "adapter=" << s_adapter_name << '\n' << "checks=" << s_checks << " failures=" << s_failures << '\n';
        if (s_failures != 0u) result = 1;
        return result;
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path out_dir = L"F:/AiluEngine/TestArtifacts/MemoryAccounting_20261202/M3/gpu-owner-smoke";
    for (int index = 1; index + 1 < argc; ++index)
        if (std::string_view(argv[index]) == "--out") out_dir = argv[index + 1];

    const int result = Run(out_dir);
    std::cout << "GpuOwnerAccountingSmoke checks=" << s_checks << " failures=" << s_failures << '\n';
    return result;
}
