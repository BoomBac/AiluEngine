#include "pch.h"

#include "Framework/Common/Log.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DRootSignaturePool.h"
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    D3DRootSignaturePool &D3DRootSignaturePool::Get()
    {
        static D3DRootSignaturePool s_pool;
        return s_pool;
    }

    ComPtr<ID3D12RootSignature> D3DRootSignaturePool::GetOrCreate(const Vector<u8> &serialized_blob)
    {
        if (serialized_blob.empty())
            return nullptr;
        const auto key = Render::HashPsoBytes(serialized_blob);
        std::lock_guard lock(_mutex);
        if (auto it = _root_signatures.find(key); it != _root_signatures.end())
        {
            if (it->second._serialized_blob != serialized_blob)
                throw std::runtime_error("Root signature content digest collision");
            return it->second._signature;
        }

        auto device = static_cast<D3DContext &>(Render::GraphicsContext::Get()).GetDevice();
        if (device == nullptr)
            return nullptr;
        ComPtr<ID3D12RootSignature> root_signature;
        const HRESULT hr = device->CreateRootSignature(0, serialized_blob.data(), serialized_blob.size(),
                                                        IID_PPV_ARGS(root_signature.GetAddressOf()));
        if (FAILED(hr))
        {
            LOG_ERROR("D3DRootSignaturePool: CreateRootSignature failed, hr = 0x{:08X}", static_cast<u32>(hr));
            return nullptr;
        }
        _root_signatures.emplace(key, RootSignatureEntry{serialized_blob, root_signature});
        return root_signature;
    }

    void D3DRootSignaturePool::Clear()
    {
        std::lock_guard lock(_mutex);
        _root_signatures.clear();
    }
}
