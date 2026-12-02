#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/Types/Buffer.h"
#include <d3d12.h>

namespace Ailu::RHI::DX12
{
    struct BufferCreationResult
    {
        const char *_error = nullptr;
        HRESULT _native_result = S_OK;
        std::uint64_t _allocated_size = 0;
        D3D12_RESOURCE_STATES _initial_state = D3D12_RESOURCE_STATE_COMMON;
        GpuAllocationInfo _allocation;
        explicit operator bool() const { return _error == nullptr && SUCCEEDED(_native_result); }
    };

    // Validation never allocates. Resource size remains requested bytes; only the native Uniform allocation is padded.
    AILU_API const char *BuildBufferResourceDesc(ID3D12Device *device, const BufferDesc &desc, D3D12_RESOURCE_DESC &native_desc,
                                                D3D12_HEAP_PROPERTIES &heap, D3D12_RESOURCE_STATES &initial_state);

    // Keeps creation-policy selection inside the DX12 factory; allocator and budget are borrowed from the owning context.
    AILU_API BufferCreationResult CreateBufferResource(ID3D12Device *device, const BufferDesc &desc,
                                                       D3DGpuMemoryAllocator &allocation_owner, GpuResourceIdentity identity, bool allow_placed,
                                                       const DxgiVideoMemoryStats *budget, ID3D12Resource **resource);
    AILU_API BufferCreationResult CreateBufferResource(ID3D12Device *device, const BufferDesc &desc,
                                                       D3DGpuMemoryAllocator &allocation_owner, bool allow_placed,
                                                       const DxgiVideoMemoryStats *budget, ID3D12Resource **resource);

    // Returns one native COM reference. Registry identity, descriptors and Fence retirement belong to the existing caller/owner.
    AILU_API BufferCreationResult CreateCommittedBuffer(ID3D12Device *device, const BufferDesc &desc, ID3D12Resource **resource);
}
