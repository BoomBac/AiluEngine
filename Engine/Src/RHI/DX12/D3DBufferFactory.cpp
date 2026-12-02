#include "RHI/DX12/D3DBufferFactory.h"

namespace Ailu::RHI::DX12
{
    const char *BuildBufferResourceDesc(ID3D12Device *device, const BufferDesc &desc, D3D12_RESOURCE_DESC &native_desc,
                                      D3D12_HEAP_PROPERTIES &heap, D3D12_RESOURCE_STATES &initial_state)
    {
        native_desc = {};
        heap = {};
        initial_state = D3D12_RESOURCE_STATE_COMMON;
        if (device == nullptr) return "Buffer creation requires a device";
        if (const auto error = ValidateBufferDesc(desc)) return error;
        // AS resources have a permanent native state. Ordinary copy, IA, shader-UAV or indirect permissions cannot be honored.
        if (HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure) && desc._usage != EBufferUsage::kAccelerationStructure)
            return "DX12 acceleration structure buffers cannot combine ordinary buffer usage permissions";

        D3D12_FEATURE_DATA_GPU_VIRTUAL_ADDRESS_SUPPORT address_support{};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_GPU_VIRTUAL_ADDRESS_SUPPORT, &address_support, sizeof(address_support))))
            return "Buffer GPU virtual address capability query failed";
        const auto address_bits = address_support.MaxGPUVirtualAddressBitsPerResource;
        if (address_bits == 0 || address_bits >= 64) return "Buffer GPU virtual address capability is invalid";
        BufferLimits limits;
        limits._max_size = std::uint64_t{1} << address_bits;
        limits._uniform_alignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;
        limits._supports_acceleration_structure = false;
        if (HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure))
        {
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))))
                return "Buffer acceleration structure capability query failed";
            limits._supports_acceleration_structure = options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
        }
        if (const auto error = ValidateBufferDesc(desc, limits)) return error;
        std::uint64_t allocated_size = 0;
        if (!TryGetBufferAllocationSize(desc, limits, allocated_size)) return "Buffer allocation size is invalid or overflows";

        D3D12_RESOURCE_DESC validated{};
        validated.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        validated.Width = allocated_size;
        validated.Height = validated.DepthOrArraySize = validated.MipLevels = 1;
        validated.SampleDesc.Count = 1;
        validated.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (HasAnyFlags(desc._usage, EBufferUsage::kStorage | EBufferUsage::kAccelerationStructure))
            validated.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        D3D12_HEAP_PROPERTIES validated_heap{};
        validated_heap.Type = desc._memory == EMemoryUsage::kCpuUpload ? D3D12_HEAP_TYPE_UPLOAD :
            (desc._memory == EMemoryUsage::kCpuReadback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT);
        validated_heap.CreationNodeMask = validated_heap.VisibleNodeMask = 1;
        initial_state = desc._memory == EMemoryUsage::kCpuUpload ? D3D12_RESOURCE_STATE_GENERIC_READ :
            (desc._memory == EMemoryUsage::kCpuReadback ? D3D12_RESOURCE_STATE_COPY_DEST :
             (HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure) ? D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE :
                                                                           D3D12_RESOURCE_STATE_COMMON));
        native_desc = validated;
        heap = validated_heap;
        return nullptr;
    }

    BufferCreationResult CreateCommittedBuffer(ID3D12Device *device, const BufferDesc &desc, ID3D12Resource **resource)
    {
        if (resource == nullptr) return {"Buffer creation requires an output address", E_INVALIDARG};
        *resource = nullptr;
        D3D12_RESOURCE_DESC native_desc;
        D3D12_HEAP_PROPERTIES heap;
        D3D12_RESOURCE_STATES initial_state;
        if (const auto error = BuildBufferResourceDesc(device, desc, native_desc, heap, initial_state)) return {error, E_INVALIDARG};
        const auto result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &native_desc, initial_state, nullptr, IID_PPV_ARGS(resource));
        return {FAILED(result) ? "DX12 buffer allocation failed" : nullptr, result, native_desc.Width, initial_state};
    }

    BufferCreationResult CreateBufferResource(ID3D12Device *device, const BufferDesc &desc, D3DGpuMemoryAllocator &allocation_owner,
                                               GpuResourceIdentity identity, bool allow_placed, const DxgiVideoMemoryStats *budget,
                                               ID3D12Resource **resource)
    {
        if (resource == nullptr) return {"Buffer creation requires an output address", E_INVALIDARG};
        *resource = nullptr;

        D3D12_RESOURCE_DESC native_desc;
        D3D12_HEAP_PROPERTIES heap;
        D3D12_RESOURCE_STATES initial_state;
        if (const auto error = BuildBufferResourceDesc(device, desc, native_desc, heap, initial_state)) return {error, E_INVALIDARG};

        const bool is_acceleration_structure = HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure);
        if (desc._memory == EMemoryUsage::kGpuOnly && !is_acceleration_structure && allow_placed)
        {
            const D3DGpuResourceRequest request{native_desc, EGpuHeapClass::kBuffer, initial_state, nullptr,
                                                identity._resource_object_id, identity._owner_object_id};
            auto created = allocation_owner.CreateResource(request, budget);
            if (!created)
                return {created._error ? created._error : "DX12 buffer allocator returned no native resource",
                        FAILED(created._native_result) ? created._native_result : E_FAIL, native_desc.Width, initial_state, created._allocation};

            BufferCreationResult result{nullptr, S_OK, native_desc.Width, initial_state, created._allocation};
            *resource = created._resource.Detach();
            return result;
        }

        ComPtr<ID3D12Resource> committed_resource;
        const HRESULT create_result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &native_desc, initial_state, nullptr,
                                                                       IID_PPV_ARGS(committed_resource.GetAddressOf()));
        if (FAILED(create_result)) return {"DX12 buffer allocation failed", create_result, native_desc.Width, initial_state};

        const auto fallback_reason = is_acceleration_structure ? EGpuFallbackReason::kAccelerationStructure :
            (desc._memory == EMemoryUsage::kCpuUpload ? EGpuFallbackReason::kUpload :
             (desc._memory == EMemoryUsage::kCpuReadback ? EGpuFallbackReason::kReadback : EGpuFallbackReason::kDisabled));
        const HRESULT tag_result = allocation_owner.TagCommittedResource(committed_resource.Get(), fallback_reason, identity);
        if (FAILED(tag_result)) return {"DX12 committed buffer allocation tagging failed", tag_result, native_desc.Width, initial_state};

        GpuAllocationInfo allocation;
        if (!allocation_owner.TryGetAllocationInfo(committed_resource.Get(), allocation))
            return {"DX12 committed buffer allocation metadata is unavailable", E_FAIL, native_desc.Width, initial_state};

        BufferCreationResult result{nullptr, S_OK, native_desc.Width, initial_state, allocation};
        *resource = committed_resource.Detach();
        return result;
    }

    BufferCreationResult CreateBufferResource(ID3D12Device *device, const BufferDesc &desc, D3DGpuMemoryAllocator &allocation_owner,
                                               bool allow_placed, const DxgiVideoMemoryStats *budget, ID3D12Resource **resource)
    {
        return CreateBufferResource(device, desc, allocation_owner, GpuResourceIdentity{}, allow_placed, budget, resource);
    }
}
