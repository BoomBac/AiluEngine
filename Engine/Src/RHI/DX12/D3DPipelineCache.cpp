#include "pch.h"

#include "RHI/DX12/D3DPipelineCache.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"

#include <chrono>
#include <cstring>
#include <fstream>

namespace Ailu::RHI::DX12
{
    namespace
    {
        constexpr u32 kCacheMagic = 0x4F534F50u; // "PSOP"
        constexpr u32 kCacheVersion = 1u;
        constexpr u64 kMaxSerializedLibraryBytes = 256ull * 1024ull * 1024ull;
        constexpr u32 kAtomicReplaceRetryCount = 8u;
        constexpr DWORD kAtomicReplaceRetryDelayMs = 10u;

        void AppendU32(Vector<u8> &bytes, u32 value)
        {
            for (u32 shift = 0u; shift < 32u; shift += 8u)
                bytes.emplace_back(static_cast<u8>(value >> shift));
        }

        void AppendU64(Vector<u8> &bytes, u64 value)
        {
            AppendU32(bytes, static_cast<u32>(value));
            AppendU32(bytes, static_cast<u32>(value >> 32u));
        }

        u32 ReadU32(const Vector<u8> &bytes, size_t &offset)
        {
            u32 value = 0u;
            for (u32 shift = 0u; shift < 32u; shift += 8u)
                value |= static_cast<u32>(bytes[offset++]) << shift;
            return value;
        }

        u64 ReadU64(const Vector<u8> &bytes, size_t &offset)
        {
            const u64 low = ReadU32(bytes, offset);
            const u64 high = ReadU32(bytes, offset);
            return low | (high << 32u);
        }

        WString MakeAdapterDirectory(u32 vendor_id, u32 device_id, u64 adapter_luid, u64 driver_version)
        {
            return std::format(L"{:08X}_{:08X}_{:016X}_{:016X}", vendor_id, device_id, adapter_luid, driver_version);
        }

        String HResultText(HRESULT hr)
        {
            return std::format("0x{:08X}", static_cast<u32>(hr));
        }
    }

    D3DPipelineCache::~D3DPipelineCache()
    {
        Shutdown();
    }

    bool D3DPipelineCache::Initialize(ID3D12Device5 *device, IDXGIAdapter4 *adapter, const WString &cache_root,
                                      bool allow_persistent_cache)
    {
        std::lock_guard lock(_mutex);
        if (_library != nullptr || _shutdown)
            return _available;
        if (device == nullptr || adapter == nullptr)
        {
            Disable("missing DX12 device or adapter");
            return false;
        }

        ComPtr<ID3D12Device1> device1;
        const HRESULT query_hr = device->QueryInterface(IID_PPV_ARGS(&device1));
        if (FAILED(query_hr) || device1 == nullptr)
        {
            Disable("ID3D12Device1 unavailable, hr=" + HResultText(query_hr));
            LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
            return false;
        }
        _device = device1;

        D3D12_FEATURE_DATA_SHADER_CACHE shader_cache{};
        const HRESULT feature_hr = device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE, &shader_cache,
                                                                sizeof(shader_cache));
        if (FAILED(feature_hr))
        {
            Disable("shader cache capability probe failed, hr=" + HResultText(feature_hr));
            LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
            return false;
        }
        const bool library_supported = (shader_cache.SupportFlags & D3D12_SHADER_CACHE_SUPPORT_LIBRARY) != 0u;
        LOG_INFO("[PsoValidation] DX12 shader cache capability flags=0x{:08X} library_supported={}",
                 static_cast<u32>(shader_cache.SupportFlags), library_supported);
        if (!library_supported)
        {
            Disable("D3D12_SHADER_CACHE_SUPPORT_LIBRARY not reported");
            LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
            return false;
        }

        DXGI_ADAPTER_DESC3 adapter_desc{};
        if (FAILED(adapter->GetDesc3(&adapter_desc)))
        {
            Disable("adapter metadata unavailable");
            LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
            return false;
        }
        _vendor_id = adapter_desc.VendorId;
        _device_id = adapter_desc.DeviceId;
        _adapter_luid = (static_cast<u64>(static_cast<u32>(adapter_desc.AdapterLuid.HighPart)) << 32u) |
                        static_cast<u32>(adapter_desc.AdapterLuid.LowPart);
        LARGE_INTEGER driver_version{};
        if (FAILED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver_version)))
            driver_version.QuadPart = 0;
        _driver_version = static_cast<u64>(driver_version.QuadPart);
        _persistent_cache = allow_persistent_cache;

        if (!_persistent_cache)
        {
            if (TryCreateLibrary(nullptr, 0u))
            {
                _available = true;
                LOG_INFO("[PsoValidation] DX12 pipeline library available persistent=false reason=d3d12_debug_layer "
                         "vendor=0x{:04X} device=0x{:04X} luid=0x{:016X} driver=0x{:016X}",
                         _vendor_id, _device_id, _adapter_luid, _driver_version);
                return true;
            }
            Disable("CreatePipelineLibrary failed for in-process debug library");
            LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
            return false;
        }

        _cache_path = std::filesystem::path(cache_root) / L"pso" / L"dx12" /
                      MakeAdapterDirectory(_vendor_id, _device_id, _adapter_luid, _driver_version) /
                      L"pipeline_library.bin";

        _serialized_blob.clear();
        Vector<u8> blob;
        bool cache_file_present = false;
        std::error_code file_error;
        if (std::filesystem::exists(_cache_path, file_error) && !file_error)
        {
            cache_file_present = true;
            const auto file_size = std::filesystem::file_size(_cache_path, file_error);
            if (!file_error && file_size <= kMaxSerializedLibraryBytes + 128u)
            {
                std::ifstream file(_cache_path, std::ios::binary);
                if (file)
                {
                    blob.resize(static_cast<size_t>(file_size));
                    file.read(reinterpret_cast<char *>(blob.data()), static_cast<std::streamsize>(blob.size()));
                    if (!file || blob.size() < 60u)
                        blob.clear();
                }
            }
        }

        constexpr size_t kHeaderSize = 60u;
        bool valid_blob = blob.size() >= kHeaderSize;
        if (valid_blob)
        {
            size_t offset = 0u;
            const u32 magic = ReadU32(blob, offset);
            const u32 version = ReadU32(blob, offset);
            const u32 key_schema = ReadU32(blob, offset);
            const u32 vendor_id = ReadU32(blob, offset);
            const u32 device_id = ReadU32(blob, offset);
            const u64 adapter_luid = ReadU64(blob, offset);
            const u64 driver = ReadU64(blob, offset);
            const u64 blob_size = ReadU64(blob, offset);
            const Render::PsoKey checksum{ReadU64(blob, offset), ReadU64(blob, offset)};
            valid_blob = magic == kCacheMagic && version == kCacheVersion && key_schema == Render::kPsoKeySchemaVersion &&
                         vendor_id == _vendor_id && device_id == _device_id && adapter_luid == _adapter_luid &&
                         driver == _driver_version && blob_size <= kMaxSerializedLibraryBytes &&
                         blob_size == blob.size() - kHeaderSize;
            if (valid_blob)
            {
                Vector<u8> payload(blob.begin() + kHeaderSize, blob.end());
                valid_blob = Render::HashPsoBytes(payload) == checksum;
                if (valid_blob)
                    _serialized_blob = std::move(payload);
            }
            if (!valid_blob)
                blob.clear();
        }
        if (cache_file_present && !valid_blob)
            LOG_WARNING("[PsoValidation] DX12 pipeline library header/payload rejected; rebuilding empty library.");

        bool library_created = TryCreateLibrary(_serialized_blob.empty() ? nullptr : _serialized_blob.data(),
                                                _serialized_blob.size());
        if (!library_created && !_serialized_blob.empty())
        {
            LOG_WARNING("[PsoValidation] DX12 pipeline library restore failed; retrying with an empty library.");
            _serialized_blob.clear();
            library_created = TryCreateLibrary(nullptr, 0u);
        }
        if (library_created)
        {
            _available = true;
            LOG_INFO(L"[PsoValidation] DX12 pipeline library available path={} restored={} vendor=0x{:04X} device=0x{:04X} luid=0x{:016X} driver=0x{:016X}",
                     _cache_path.wstring(), !_serialized_blob.empty(), _vendor_id, _device_id, _adapter_luid,
                     _driver_version);
            return true;
        }
        Disable("CreatePipelineLibrary failed");
        LOG_WARNING("[PsoValidation] DX12 pipeline library unavailable: {}", _disabled_reason);
        return false;
    }

    bool D3DPipelineCache::TryCreateLibrary(const void *blob, SIZE_T blob_size)
    {
        if (_device == nullptr)
            return false;
        _library.Reset();
        const HRESULT hr = _device->CreatePipelineLibrary(blob, blob_size, IID_PPV_ARGS(&_library));
        if (FAILED(hr))
            LOG_WARNING("[PsoValidation] CreatePipelineLibrary failed blob_bytes={} hr={}", blob_size, HResultText(hr));
        return SUCCEEDED(hr) && _library != nullptr;
    }

    bool D3DPipelineCache::TryLoadGraphics(const Render::PsoKey &key, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &desc,
                                           ID3D12PipelineState **out_pso)
    {
        if (out_pso == nullptr)
            return false;
        *out_pso = nullptr;
        std::lock_guard lock(_mutex);
        if (!_available || _library == nullptr || _shutdown)
        {
            ++_stats._load_miss;
            return false;
        }
        ComPtr<ID3D12PipelineState> pso;
        const HRESULT hr = _library->LoadGraphicsPipeline(PipelineName("graphics", key).c_str(), &desc,
                                                           IID_PPV_ARGS(&pso));
        if (SUCCEEDED(hr) && pso != nullptr)
        {
            *out_pso = pso.Detach();
            ++_stats._load_hit;
            return true;
        }
        ++_stats._load_miss;
        if (FAILED(hr) && hr != DXGI_ERROR_NOT_FOUND && hr != E_INVALIDARG)
            ++_stats._load_error;
        return false;
    }

    bool D3DPipelineCache::TryLoadCompute(const Render::PsoKey &key, const D3D12_COMPUTE_PIPELINE_STATE_DESC &desc,
                                          ID3D12PipelineState **out_pso)
    {
        if (out_pso == nullptr)
            return false;
        *out_pso = nullptr;
        std::lock_guard lock(_mutex);
        if (!_available || _library == nullptr || _shutdown)
        {
            ++_stats._load_miss;
            return false;
        }
        ComPtr<ID3D12PipelineState> pso;
        const HRESULT hr = _library->LoadComputePipeline(PipelineName("compute", key).c_str(), &desc,
                                                          IID_PPV_ARGS(&pso));
        if (SUCCEEDED(hr) && pso != nullptr)
        {
            *out_pso = pso.Detach();
            ++_stats._load_hit;
            return true;
        }
        ++_stats._load_miss;
        if (FAILED(hr) && hr != DXGI_ERROR_NOT_FOUND && hr != E_INVALIDARG)
            ++_stats._load_error;
        return false;
    }

    void D3DPipelineCache::StoreGraphics(const Render::PsoKey &key, ID3D12PipelineState *pso)
    {
        if (pso == nullptr)
            return;
        std::lock_guard lock(_mutex);
        if (!_available || _library == nullptr || _shutdown)
            return;
        const HRESULT hr = _library->StorePipeline(PipelineName("graphics", key).c_str(), pso);
        if (SUCCEEDED(hr))
            ++_stats._store_ok;
        else
            ++_stats._store_error;
    }

    void D3DPipelineCache::StoreCompute(const Render::PsoKey &key, ID3D12PipelineState *pso)
    {
        if (pso == nullptr)
            return;
        std::lock_guard lock(_mutex);
        if (!_available || _library == nullptr || _shutdown)
            return;
        const HRESULT hr = _library->StorePipeline(PipelineName("compute", key).c_str(), pso);
        if (SUCCEEDED(hr))
            ++_stats._store_ok;
        else
            ++_stats._store_error;
    }

    void D3DPipelineCache::Flush()
    {
        std::lock_guard lock(_mutex);
        if (!_persistent_cache || !_available || _library == nullptr || _shutdown)
            return;
        SerializeLocked();
    }

    bool D3DPipelineCache::SerializeLocked()
    {
        const auto serialize_started = std::chrono::steady_clock::now();
        const SIZE_T serialized_size = _library->GetSerializedSize();
        if (serialized_size == 0u || serialized_size > kMaxSerializedLibraryBytes)
        {
            ++_stats._store_error;
            return false;
        }
        Vector<u8> payload(serialized_size);
        const HRESULT serialize_hr = _library->Serialize(payload.data(), payload.size());
        if (FAILED(serialize_hr))
        {
            ++_stats._store_error;
            LOG_WARNING("[PsoValidation] Pipeline library serialization failed hr={}", HResultText(serialize_hr));
            return false;
        }

        Vector<u8> file_bytes;
        file_bytes.reserve(60u + payload.size());
        AppendU32(file_bytes, kCacheMagic);
        AppendU32(file_bytes, kCacheVersion);
        AppendU32(file_bytes, Render::kPsoKeySchemaVersion);
        AppendU32(file_bytes, _vendor_id);
        AppendU32(file_bytes, _device_id);
        AppendU64(file_bytes, _adapter_luid);
        AppendU64(file_bytes, _driver_version);
        AppendU64(file_bytes, payload.size());
        const Render::PsoKey checksum = Render::HashPsoBytes(payload);
        AppendU64(file_bytes, checksum._low);
        AppendU64(file_bytes, checksum._high);
        file_bytes.insert(file_bytes.end(), payload.begin(), payload.end());

        std::error_code directory_error;
        std::filesystem::create_directories(_cache_path.parent_path(), directory_error);
        if (directory_error)
        {
            ++_stats._store_error;
            return false;
        }
        const std::filesystem::path temporary_path = _cache_path.wstring() + L".tmp";
        {
            std::ofstream file(temporary_path, std::ios::binary | std::ios::trunc);
            if (!file)
            {
                ++_stats._store_error;
                return false;
            }
            file.write(reinterpret_cast<const char *>(file_bytes.data()), static_cast<std::streamsize>(file_bytes.size()));
            file.flush();
            if (!file)
            {
                ++_stats._store_error;
                return false;
            }
        }
        DWORD replace_error = ERROR_SUCCESS;
        bool replaced = false;
        for (u32 attempt = 0u; attempt < kAtomicReplaceRetryCount; ++attempt)
        {
            if (MoveFileExW(temporary_path.c_str(), _cache_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
            {
                replaced = true;
                break;
            }
            replace_error = GetLastError();
            if (replace_error != ERROR_ACCESS_DENIED && replace_error != ERROR_SHARING_VIOLATION)
                break;
            Sleep(kAtomicReplaceRetryDelayMs);
        }
        if (!replaced)
        {
            ++_stats._store_error;
            LOG_WARNING("[PsoValidation] Pipeline library atomic replace failed error={}", replace_error);
            return false;
        }
        _stats._serialize_bytes = payload.size();
        _stats._serialize_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - serialize_started).count();
        return true;
    }

    void D3DPipelineCache::Shutdown()
    {
        std::lock_guard lock(_mutex);
        if (_shutdown)
            return;
        if (_persistent_cache && _available && _library != nullptr)
            SerializeLocked();
        LOG_INFO("[PsoValidation] DX12 pipeline library summary available={} hits={} misses={} errors={} stores={} store_errors={} bytes={} serialize_ms={}",
                 _available, _stats._load_hit, _stats._load_miss, _stats._load_error, _stats._store_ok,
                 _stats._store_error, _stats._serialize_bytes, _stats._serialize_ms);
        _library.Reset();
        _serialized_blob.clear();
        _device.Reset();
        _available = false;
        _shutdown = true;
    }

    bool D3DPipelineCache::IsAvailable() const
    {
        std::lock_guard lock(_mutex);
        return _available && !_shutdown;
    }

    D3DPipelineCache::Stats D3DPipelineCache::GetStats() const
    {
        std::lock_guard lock(_mutex);
        return _stats;
    }

    Render::PsoKey D3DPipelineCache::MakeComputeKey(std::span<const u8> root_signature,
                                                    std::span<const u8> bytecode, u32 node_mask, u32 flags)
    {
        Vector<u8> bytes;
        bytes.reserve(24u + root_signature.size() + bytecode.size());
        AppendU32(bytes, Render::kPsoKeySchemaVersion);
        AppendU32(bytes, 1u); // DX12 backend.
        AppendU32(bytes, 2u); // Compute discriminator.
        AppendU32(bytes, node_mask);
        AppendU32(bytes, flags);
        AppendU32(bytes, static_cast<u32>(root_signature.size()));
        bytes.insert(bytes.end(), root_signature.begin(), root_signature.end());
        AppendU32(bytes, static_cast<u32>(bytecode.size()));
        bytes.insert(bytes.end(), bytecode.begin(), bytecode.end());
        return Render::HashPsoBytes(bytes);
    }

    WString D3DPipelineCache::PipelineName(const char *kind, const Render::PsoKey &key) const
    {
        const wchar_t *kind_name = std::strcmp(kind, "compute") == 0 ? L"compute" : L"graphics";
        return std::format(L"{}_{:016X}{:016X}", kind_name, key._high, key._low);
    }

    void D3DPipelineCache::Disable(const String &reason)
    {
        _available = false;
        _disabled_reason = reason;
    }
}
