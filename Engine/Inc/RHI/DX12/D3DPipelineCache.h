#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include "Render/PsoKey.h"

#include <d3d12.h>
#include <dxgi1_6.h>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <vector>
#include <wrl/client.h>


namespace Ailu::RHI::DX12
{
    using Microsoft::WRL::ComPtr;
    class AILU_API D3DPipelineCache
    {
    public:
        struct Stats
        {
            u64 _load_hit = 0u;
            u64 _load_miss = 0u;
            u64 _load_error = 0u;
            u64 _store_ok = 0u;
            u64 _store_error = 0u;
            u64 _serialize_bytes = 0u;
            double _serialize_ms = 0.0;
        };

        D3DPipelineCache() = default;
        ~D3DPipelineCache();

        D3DPipelineCache(const D3DPipelineCache &) = delete;
        D3DPipelineCache &operator=(const D3DPipelineCache &) = delete;

        bool Initialize(ID3D12Device5 *device, IDXGIAdapter4 *adapter, const WString &cache_root,
                        bool allow_persistent_cache);
        bool TryLoadGraphics(const Render::PsoKey &key, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &desc,
                             ID3D12PipelineState **out_pso);
        bool TryLoadCompute(const Render::PsoKey &key, const D3D12_COMPUTE_PIPELINE_STATE_DESC &desc,
                            ID3D12PipelineState **out_pso);
        void StoreGraphics(const Render::PsoKey &key, ID3D12PipelineState *pso);
        void StoreCompute(const Render::PsoKey &key, ID3D12PipelineState *pso);
        void Flush();
        void Shutdown();

        bool IsAvailable() const;
        const String &DisabledReason() const { return _disabled_reason; }
        Stats GetStats() const;

        static Render::PsoKey MakeComputeKey(std::span<const u8> root_signature,
                                             std::span<const u8> bytecode, u32 node_mask, u32 flags);

    private:
        bool TryCreateLibrary(const void *blob, SIZE_T blob_size);
        bool SerializeLocked();
        WString PipelineName(const char *kind, const Render::PsoKey &key) const;
        void Disable(const String &reason);

    private:
        mutable std::mutex _mutex;
        ComPtr<ID3D12Device1> _device;
        ComPtr<ID3D12PipelineLibrary> _library;
        Vector<u8> _serialized_blob;
        std::filesystem::path _cache_path;
        u32 _vendor_id = 0u;
        u32 _device_id = 0u;
        u64 _adapter_luid = 0u;
        u64 _driver_version = 0u;
        bool _persistent_cache = false;
        bool _available = false;
        bool _shutdown = false;
        String _disabled_reason;
        Stats _stats;
    };
}
