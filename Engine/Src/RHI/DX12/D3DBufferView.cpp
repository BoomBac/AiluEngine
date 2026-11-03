#include "RHI/DX12/D3DBufferView.h"
#include "RHI/DX12/D3DFormat.h"
#include <wrl/client.h>

namespace Ailu::RHI::DX12
{
    const char *BuildBufferViewDesc(ID3D12Device *device, const RHI::BufferViewDesc &view, const RHI::BufferDesc &resource_desc,
                                    ID3D12Resource *resource, BufferViewNativeDesc &native,
                                    const RHI::BufferDesc *counter_desc, ID3D12Resource *counter)
    {
        native = {};
        const BufferViewLimits limits{D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT, D3D12_REQ_CONSTANT_BUFFER_ELEMENT_COUNT * 16ull,
                                      D3D12_UAV_COUNTER_PLACEMENT_ALIGNMENT, D3D12_REQ_MULTI_ELEMENT_STRUCTURE_SIZE_IN_BYTES};
        if (const char *error = ValidateBufferViewDesc(view, resource_desc, limits, counter_desc)) return error;
        if (!device || !resource) return "Buffer view requires a device and native resource";
        const auto physical = resource->GetDesc();
        if (physical.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || physical.Width < resource_desc._size)
            return "Native buffer allocation does not match the physical descriptor";
        Microsoft::WRL::ComPtr<ID3D12Device> resource_device;
        Microsoft::WRL::ComPtr<IUnknown> expected_device, resource_identity;
        if (FAILED(device->QueryInterface(IID_PPV_ARGS(&expected_device))) ||
            FAILED(resource->GetDevice(IID_PPV_ARGS(&resource_device))) || FAILED(resource_device.As(&resource_identity)) ||
            resource_identity.Get() != expected_device.Get())
            return "Buffer view resource belongs to another device";
        if (view._counter.IsValid())
        {
            if (!counter || counter == resource) return "Counter requires a separate native buffer";
            const auto counter_physical = counter->GetDesc();
            if (counter_physical.Dimension != D3D12_RESOURCE_DIMENSION_BUFFER || counter_physical.Width < counter_desc->_size ||
                !(counter_physical.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS)) return "Native counter allocation is incompatible";
            Microsoft::WRL::ComPtr<ID3D12Device> counter_device;
            Microsoft::WRL::ComPtr<IUnknown> counter_identity;
            if (FAILED(counter->GetDevice(IID_PPV_ARGS(&counter_device))) || FAILED(counter_device.As(&counter_identity)) ||
                counter_identity.Get() != expected_device.Get())
                return "Counter resource belongs to another device";
        }
        else if (counter) return "Native counter requires an explicit counter binding";
        if (view._type == EBufferViewType::kStorage && !(physical.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS))
            return "Native buffer does not permit UAV views";
        if (view._type == EBufferViewType::kConstant)
        {
            const auto aligned_size = (view._size + limits._uniform_alignment - 1) / limits._uniform_alignment * limits._uniform_alignment;
            if (view._offset > physical.Width || aligned_size > physical.Width - view._offset)
                return "Aligned constant view exceeds the native allocation";
            native._cbv.BufferLocation = resource->GetGPUVirtualAddress() + view._offset;
            native._cbv.SizeInBytes = static_cast<UINT>(aligned_size);
            return nullptr;
        }
        native._srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        if (view._mode == EBufferViewMode::kAccelerationStructure)
        {
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) ||
                options.RaytracingTier == D3D12_RAYTRACING_TIER_NOT_SUPPORTED) return "Acceleration structure views are unsupported";
            native._srv.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
            native._srv.RaytracingAccelerationStructure.Location = resource->GetGPUVirtualAddress();
            return nullptr;
        }
        DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
        std::uint64_t element_size = view._stride;
        if (view._mode == EBufferViewMode::kRaw)
        {
            format = DXGI_FORMAT_R32_TYPELESS;
            element_size = 4;
        }
        else if (view._mode == EBufferViewMode::kTyped)
        {
            if (ToDxgiFormat(view._format, format) != EFormatStatus::kSuccess) return "Typed buffer format mapping failed";
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
                return "Typed buffer format query failed";
            if (!(support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) ||
                (view._type == EBufferViewType::kShaderResource && !(support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD)) ||
                (view._type == EBufferViewType::kStorage && !(support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)))
                return "Typed buffer format is unsupported for this view";
            element_size = GetFormatInfo(view._format)._bytes_per_block;
        }
        native._srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        native._srv.Format = format;
        native._srv.Buffer.FirstElement = view._offset / element_size;
        native._srv.Buffer.NumElements = static_cast<UINT>(view._size / element_size);
        native._srv.Buffer.StructureByteStride = view._mode == EBufferViewMode::kStructured ? view._stride : 0;
        native._srv.Buffer.Flags = view._mode == EBufferViewMode::kRaw ? D3D12_BUFFER_SRV_FLAG_RAW : D3D12_BUFFER_SRV_FLAG_NONE;
        native._uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        native._uav.Format = format;
        native._uav.Buffer.FirstElement = native._srv.Buffer.FirstElement;
        native._uav.Buffer.NumElements = native._srv.Buffer.NumElements;
        native._uav.Buffer.StructureByteStride = native._srv.Buffer.StructureByteStride;
        native._uav.Buffer.CounterOffsetInBytes = view._counter._offset;
        native._uav.Buffer.Flags = view._mode == EBufferViewMode::kRaw ? D3D12_BUFFER_UAV_FLAG_RAW : D3D12_BUFFER_UAV_FLAG_NONE;
        return nullptr;
    }
}
