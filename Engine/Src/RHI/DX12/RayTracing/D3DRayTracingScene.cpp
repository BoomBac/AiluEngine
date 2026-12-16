#include "Framework/Common/Log.h"
#include "Framework/Common/StringConversion.h"
#include "RHI/DX12/RayTracing/D3DRayTracingScene.h"
#include "RHI/DX12/RayTracing/D3DRayTracingGeometry.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/dxhelper.h"
#include "Framework/Common/Application.h"

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    static void FillTransform(const Matrix4x4f &matrix, D3D12_RAYTRACING_INSTANCE_DESC &instance_desc)
    {
        ZeroMemory(instance_desc.Transform, sizeof(instance_desc.Transform));
        for (u32 row = 0; row < 3; ++row)
        {
            instance_desc.Transform[row][0] = matrix[0][row];
            instance_desc.Transform[row][1] = matrix[1][row];
            instance_desc.Transform[row][2] = matrix[2][row];
            instance_desc.Transform[row][3] = matrix[3][row];
        }
    }

    namespace
    {
        u32 GrowInstanceCapacity(u32 required_capacity, u32 current_capacity)
        {
            u32 new_capacity = std::max(4u, current_capacity);
            while (new_capacity < required_capacity)
                new_capacity *= 2u;
            return new_capacity;
        }

        void CreateDefaultBufferResource(D3DContext* ctx,
                                         u64 size,
                                         bool allow_uav,
                                         const String& name,
                                         D3D12_RESOURCE_STATES initial_state,
                                         D3DResource &resource)
        {
            auto desc = CD3DX12_RESOURCE_DESC::Buffer(size);
            if (allow_uav)
                desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

            auto heap_prop = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_DEFAULT);
            ThrowIfFailed(ctx->GetDevice()->CreateCommittedResource(
                &heap_prop,
                D3D12_HEAP_FLAG_NONE,
                &desc,
                initial_state,
                nullptr,
                IID_PPV_ARGS(resource.GetAddressOf())));
            resource->SetName(ToWChar(name).c_str());
            resource._subresource_count = 1u;
            resource.ResetStateId();
            if (initial_state == D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE)
            {
                ctx->SetExternalState(resource, Render::EResourceState::kRaytracingAccelerationStructure);
            }
        }

        void CreateUploadBufferResource(D3DContext* ctx,
                                        const void* data,
                                        u64 size,
                                        const String& name,
                                        D3DResource &resource,
                                        void** mapped_data = nullptr)
        {
            auto desc = CD3DX12_RESOURCE_DESC::Buffer(size);
            auto heap_prop = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);
            ThrowIfFailed(ctx->GetDevice()->CreateCommittedResource(
                &heap_prop,
                D3D12_HEAP_FLAG_NONE,
                &desc,
                D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr,
                IID_PPV_ARGS(resource.GetAddressOf())));
            resource->SetName(ToWChar(name).c_str());

            void* mapped = nullptr;
            ThrowIfFailed(resource->Map(0, nullptr, &mapped));
            memcpy(mapped, data, size);
            if (mapped_data)
                *mapped_data = mapped;
            else
                resource->Unmap(0, nullptr);
            resource.ResetStateId();
        }

        void FillInstanceDesc(const Render::RayTracingInstance& instance, D3D12_RAYTRACING_INSTANCE_DESC& instance_desc)
        {
            FillTransform(instance._transform, instance_desc);
            instance_desc.InstanceID = instance._instance_id;
            instance_desc.InstanceContributionToHitGroupIndex = instance._hit_group_offset;
            instance_desc.InstanceMask = instance._mask;
            instance_desc.AccelerationStructure = static_cast<D3DRayTracingGeometry *>(instance._geometry)->GetBLASGpuAddress();
        }
    }

    D3DRayTracingScene::D3DRayTracingScene()
    {

    }

    D3DRayTracingScene::~D3DRayTracingScene()
    {
    }
    D3DRayTracingSceneBindingSnapshot::~D3DRayTracingSceneBindingSnapshot()
    {
        if (auto *descriptors = D3DDescriptorMgr::TryGet())
            descriptors->Free(std::move(_srv));
    }
    void D3DRayTracingSceneBindingSnapshot::Bind(RHICommandBuffer *command, u16 slot) const
    {
        auto *native_command = static_cast<D3DCommandBuffer *>(command);
        native_command->RequireAccess(_tlas_resource, {EAccessType::kAccelerationStructureRead, EPipelineStage::kRayTracingShader});
        native_command->RetainResource(_tlas_resource.Get());
        D3DDescriptorMgr::Get().CommitDescriptorsForDispatch(native_command, slot, _srv);
    }
    Ref<const RayTracingSceneBindingSnapshot> D3DRayTracingScene::CaptureBindingSnapshot()
    {
        if (!Application::IsMainThread())
            throw std::logic_error("TLAS binding capture requires the main thread");
        if (UploadRevision() == 0u)
            ApplySync();
        auto metadata_lock = LockMetadata();
        if (_instances.empty())
            return {};
        return _binding_snapshot;
    }

    Ref<const RayTracingSceneBuildSnapshot> D3DRayTracingScene::CaptureBuildSnapshot(bool is_update)
    {
        if (!Application::IsMainThread())
            throw std::logic_error("TLAS instance capture requires the main thread");
        const bool recreate = UploadRevision() == 0u || NeedRecreateBuildResource();
        if (recreate && is_update)
            throw std::logic_error("TLAS refit requires a previously built allocation with sufficient capacity");
        if (recreate)
            ApplySync();
        auto metadata_lock = LockMetadata();
        if (_instances.empty())
            return {};
        if (!_tlas_resource || !_scratch_resource)
            throw std::logic_error("TLAS capture requires established native resources");
        auto snapshot = MakeRef<D3DRayTracingSceneBuildSnapshot>();
        snapshot->_tlas_resource = _tlas_resource;
        snapshot->_scratch_resource = _scratch_resource;
        Vector<D3D12_RAYTRACING_INSTANCE_DESC> instance_descs(_instances.size());
        snapshot->_blas_resources.reserve(_instances.size());
        for (u32 index = 0u; index < _instances.size(); ++index)
        {
            const auto &instance = _instances[index];
            if (instance._geometry == nullptr)
                throw std::invalid_argument("TLAS instance requires a geometry owner");
            auto geometry_lock = instance._geometry->LockMetadata();
            auto *native = instance._geometry->NativeResource().As<ID3D12Resource>();
            if (native == nullptr)
                throw std::logic_error("TLAS instance geometry has no established BLAS resource");
            FillInstanceDesc(instance, instance_descs[index]);
            snapshot->_blas_resources.emplace_back(native);
        }
        const u64 instance_bytes = sizeof(D3D12_RAYTRACING_INSTANCE_DESC) * instance_descs.size();
        CreateUploadBufferResource(static_cast<D3DContext *>(&GraphicsContext::Get()), instance_descs.data(), instance_bytes,
                                   "scene_instance_descs_snapshot", snapshot->_instance_descs_resource);
        auto &build_desc = snapshot->_build_desc;
        build_desc.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        build_desc.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        build_desc.Inputs.NumDescs = static_cast<UINT>(instance_descs.size());
        build_desc.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
                                 D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;
        if (is_update)
        {
            build_desc.Inputs.Flags |= D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE;
            build_desc.SourceAccelerationStructureData = snapshot->_tlas_resource->GetGPUVirtualAddress();
        }
        build_desc.Inputs.InstanceDescs = snapshot->_instance_descs_resource->GetGPUVirtualAddress();
        build_desc.DestAccelerationStructureData = snapshot->_tlas_resource->GetGPUVirtualAddress();
        build_desc.ScratchAccelerationStructureData = snapshot->_scratch_resource->GetGPUVirtualAddress();
        return snapshot;
    }

    bool D3DRayTracingScene::NeedRecreateBuildResource() const
    {
        auto metadata_lock = LockMetadata();
        return !_instances.empty() && (!_tlas_resource || _instance_capacity < _instances.size());
    }
    void D3DRayTracingScene::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        if (_instances.empty())
        {
            _tlas_gpu_address = 0u;
            _native_resource = {};
            _binding_snapshot.reset();
            LOG_ERROR("RayTracingScene({}) has no instance, skip building TLAS",Name());
            return;
        }


        AL_ASSERT(rhi_cmd != nullptr);

        auto* dev = dynamic_cast<D3DContext *>(ctx)->GetDevice();
        const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAGS topLevelBuildFlags =
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE |
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE;

        _instance_capacity = GrowInstanceCapacity(static_cast<u32>(_instances.size()), _instance_capacity);

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS topLevelInputs = {};
        topLevelInputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        topLevelInputs.Flags = topLevelBuildFlags;
        topLevelInputs.NumDescs = static_cast<UINT>(_instances.size());
        topLevelInputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_INPUTS allocationInputs = topLevelInputs;
        allocationInputs.NumDescs = _instance_capacity;

        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO topLevelPrebuildInfo = {};
        dev->GetRaytracingAccelerationStructurePrebuildInfo(&allocationInputs, &topLevelPrebuildInfo);
        AL_ASSERT(topLevelPrebuildInfo.ResultDataMaxSizeInBytes > 0);
        const u64 scratch_size = std::max(topLevelPrebuildInfo.ScratchDataSizeInBytes, topLevelPrebuildInfo.UpdateScratchDataSizeInBytes);

        CreateDefaultBufferResource(dynamic_cast<D3DContext *>(ctx),
                         scratch_size,
                         true,
                         "scene_scratch_buffer",
                         D3D12_RESOURCE_STATE_COMMON,
                         _scratch_resource);
        _mem_size = scratch_size;

        CreateDefaultBufferResource(dynamic_cast<D3DContext *>(ctx),
                         topLevelPrebuildInfo.ResultDataMaxSizeInBytes,
                         true,
                         "scene_tlas_buffer",
                         D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE,
                         _tlas_resource);
        _tlas_gpu_address = _tlas_resource->GetGPUVirtualAddress();
        _native_resource = {Render::RendererAPI::ERenderAPI::kDirectX12, _tlas_resource.Get()};
        _mem_size.fetch_add(static_cast<u32>(topLevelPrebuildInfo.ResultDataMaxSizeInBytes), std::memory_order_relaxed);

        auto binding = MakeRef<D3DRayTracingSceneBindingSnapshot>();
        binding->_tlas_resource = _tlas_resource;
        binding->_srv = D3DDescriptorMgr::Get().AllocGPU(1u);
        auto [srv_cpu, srv_gpu] = binding->_srv.At(0);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv_desc.Format = DXGI_FORMAT_UNKNOWN;
        srv_desc.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
        srv_desc.RaytracingAccelerationStructure.Location = _tlas_gpu_address;
        dev->CreateShaderResourceView(nullptr, &srv_desc, srv_cpu);
        binding->_srv.MarkWritten();
        _binding_snapshot = std::move(binding);

        GpuResource::UploadImpl(ctx, rhi_cmd, params);
    }
    void D3DRayTracingScene::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        GpuResource::BindImpl(rhi_cmd, params);
        if (!_binding_snapshot)
            throw std::logic_error("TLAS binding has no native snapshot");
        _binding_snapshot->Bind(rhi_cmd, params._slot);
    }

}
