#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <mutex>
#include <unordered_map>

#include "Framework/Core/CoreMinimal.h"
#include "Render/PsoKey.h"

namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;

    class D3DRootSignaturePool
    {
    public:
        static D3DRootSignaturePool &Get();

        ComPtr<ID3D12RootSignature> GetOrCreate(const Vector<u8> &serialized_blob);
        void Clear();

    private:
        struct RootSignatureEntry
        {
            Vector<u8> _serialized_blob;
            ComPtr<ID3D12RootSignature> _signature;
        };
        std::mutex _mutex;
        HashMap<Render::PsoKey, RootSignatureEntry, Render::PsoKeyHash> _root_signatures;
    };
}
