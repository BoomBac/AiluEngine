#pragma once

#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/Types/Texture.h"
#include <d3d12.h>

namespace Ailu::RHI::DX12
{
    struct TextureCreationResult
    {
        const char *_error = nullptr;
        HRESULT _native_result = S_OK;
        GpuAllocationInfo _allocation;
        explicit operator bool() const { return _error == nullptr && SUCCEEDED(_native_result); }
    };

    // Does not allocate. Validation errors leave native_desc empty and never substitute a different format or usage.
    AILU_API const char *BuildTextureResourceDesc(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_DESC &native_desc);

    // Keeps creation-policy selection inside the DX12 factory; allocator and budget are borrowed from the owning context.
    AILU_API TextureCreationResult CreateTextureResource(ID3D12Device *device, const TextureDesc &desc,
                                                         D3D12_RESOURCE_STATES initial_state,
                                                         const D3D12_CLEAR_VALUE *optimized_clear,
                                                         D3DGpuMemoryAllocator &allocation_owner, GpuResourceIdentity identity, bool allow_placed,
                                                         const DxgiVideoMemoryStats *budget, ID3D12Resource **resource);
    AILU_API TextureCreationResult CreateTextureResource(ID3D12Device *device, const TextureDesc &desc,
                                                         D3D12_RESOURCE_STATES initial_state,
                                                         const D3D12_CLEAR_VALUE *optimized_clear,
                                                         D3DGpuMemoryAllocator &allocation_owner, bool allow_placed,
                                                         const DxgiVideoMemoryStats *budget, ID3D12Resource **resource);

    // Returns one COM reference to the caller. Registry registration, naming, state identity and fence retirement remain with the existing owner.
    // Optimized clear is an optional backend creation hint, not part of the physical resource identity or a pass clear operation.
    AILU_API TextureCreationResult CreateCommittedTexture(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_STATES initial_state,
                                                         const D3D12_CLEAR_VALUE *optimized_clear, ID3D12Resource **resource);
}
