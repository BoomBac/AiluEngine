#pragma once

#include "Framework/Common/Application.h"
#include "RHI/Device.h"
#include "Render/Buffer.h"
#include "Render/Texture.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <d3d12.h>
#include <d3dcommon.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <vector>
#include <wrl/client.h>

namespace Ailu::Tests
{
    // Test-owned observer only; Application owns the sole resource/queue finalization protocol.
    class GpuMemoryAllocatorBaselineProbe final
    {
        struct Inbox
        {
            struct Event { std::shared_ptr<Inbox> _inbox; Event *_next = nullptr; };
            std::mutex _mutex;
            Event *_events = nullptr;
            u32 _count = 0u;
            ~Inbox() { while (_events) { auto *event = _events; _events = event->_next; delete event; } }
            u32 Count() { std::lock_guard lock(_mutex); return _count; }
            static void CALLBACK OnDestroyed(void *data)
            {
                auto *event = static_cast<Event *>(data);
                auto inbox = std::move(event->_inbox);
                std::lock_guard lock(inbox->_mutex);
                event->_next = inbox->_events; inbox->_events = event; ++inbox->_count;
            }
        };
        struct Record
        {
            u32 _index = 0u, _width = 0u, _height = 0u;
            u64 _native_id = 0u, _requested_bytes = 0u, _allocation_bytes = 0u, _alignment = 0u;
            double _elapsed_ms = 0.0;
            bool _texture = false, _desc_matches = false, _allocation_ready = false, _creation_fence_ready = false;
        };
        static void Require(bool valid, const char *message) { if (!valid) throw std::runtime_error(message); }

    public:
        static bool IsEnabled()
        {
            wchar_t value[2]{};
            return GetEnvironmentVariableW(L"AILU_GPU_MEMORY_BASELINE_PROBE", value, 2u) == 1u && value[0] == L'1';
        }
        bool Run(const std::filesystem::path &directory)
        {
            using Clock = std::chrono::steady_clock;
            constexpr u32 kCount = 300u, kSeed = 17u;
            Require(!_ran, "Creation probe cannot run twice");
            _ran = true; _directory = directory;
            std::vector<std::shared_ptr<Render::GpuResource>> owners;
            try
            {
                std::filesystem::create_directories(_directory);
                owners.reserve(kCount); _records.reserve(kCount);
                auto &context = Render::GraphicsContext::Get();
                Require(!Application::Get()._is_multi_thread_rendering.load(), "Creation probe requires serialized rendering");
                for (u32 index = 0u; index < kCount; ++index)
                {
                    Record record;
                    record._index = index; record._texture = (index & 1u) != 0u;
                    record._width = record._texture ? 32u << ((index / 2u + kSeed) % 5u) : 0u;
                    record._height = record._width;
                    record._requested_bytes = record._texture ? u64(record._width) * record._height * 4u : 4096ull << ((index / 2u + kSeed) % 9u);
                    const RHI::BufferDesc buffer{record._requested_bytes, RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                                 RHI::EMemoryUsage::kGpuOnly};
                    RHI::TextureDesc texture;
                    texture._extent = {record._width, record._height, 1u};
                    texture._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
                    std::shared_ptr<Render::GpuResource> owner;
                    const auto begin = Clock::now();
                    if (record._texture) owner = context.Device().CreateTexture(texture, "GPU memory baseline texture");
                    else owner = context.Device().CreateBuffer(buffer, "GPU memory baseline buffer");
                    record._elapsed_ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
                    Require(owner != nullptr, "Creation probe returned no wrapper");
                    owners.push_back(std::move(owner)); // All 300 natives stay simultaneously live while identities are checked.
                    auto *native = owners.back()->NativeResource().As<ID3D12Resource>();
                    Require(native != nullptr, "Creation probe returned no native resource");
                    record._native_id = reinterpret_cast<u64>(native);
                    const auto desc = native->GetDesc();
                    D3D12_HEAP_PROPERTIES heap{};
                    record._alignment = desc.Alignment;
                    record._desc_matches = (desc.Alignment == 0u || desc.Alignment == D3D12_DEFAULT_RESOURCE_PLACEMENT_ALIGNMENT) &&
                        desc.DepthOrArraySize == 1u && desc.MipLevels == 1u && desc.SampleDesc.Count == 1u && desc.SampleDesc.Quality == 0u &&
                        desc.Flags == D3D12_RESOURCE_FLAG_NONE &&
                        (record._texture ? desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && desc.Width == record._width &&
                            desc.Height == record._height && desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM && desc.Layout == D3D12_TEXTURE_LAYOUT_UNKNOWN :
                            desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER && desc.Width == record._requested_bytes && desc.Height == 1u &&
                            desc.Format == DXGI_FORMAT_UNKNOWN && desc.Layout == D3D12_TEXTURE_LAYOUT_ROW_MAJOR) &&
                        SUCCEEDED(native->GetHeapProperties(&heap, nullptr)) && heap.Type == D3D12_HEAP_TYPE_DEFAULT;
                    record._allocation_ready = record._desc_matches;
                    const bool unique = std::none_of(_records.begin(), _records.end(), [&](const auto &old) { return old._native_id == record._native_id; });
                    std::optional<u64> allocation_bytes;
                    u64 backing_id = 0u; bool dedicated = false;
                    context.QueryNativeResourceBackingInfo(native, allocation_bytes, backing_id, dedicated);
                    record._allocation_bytes = allocation_bytes.value_or(0u);
                    _records.push_back(record);
                    Require(record._desc_matches && unique, "Creation probe native descriptor or simultaneous identity differs");
                    Require(allocation_bytes && *allocation_bytes >= record._requested_bytes, "Creation probe allocation bytes unavailable or too small");
                    Require(std::isfinite(record._elapsed_ms) && record._elapsed_ms >= 0.0, "Creation probe CPU sample is invalid");
                    Microsoft::WRL::ComPtr<ID3DDestructionNotifier> notifier;
                    Require(SUCCEEDED(native->QueryInterface(IID_PPV_ARGS(&notifier))), "Creation probe destruction notifier unavailable");
                    auto event = std::make_unique<Inbox::Event>();
                    event->_inbox = _inbox;
                    UINT callback_id = 0u;
                    Require(SUCCEEDED(notifier->RegisterDestructionCallback(Inbox::OnDestroyed, event.get(), &callback_id)),
                            "Creation probe destruction callback registration failed");
                    event.release(); ++_registered;
                }
                for (u32 index = 0u; index < owners.size(); ++index)
                {
                    // CreateResourceSync submits a creation Fence; synchronous native allocation does not promise its completion.
                    _records[index]._creation_fence_ready = owners[index]->IsReady();
                    _fence_ready_snapshot += _records[index]._creation_fence_ready;
                }
                Require(_inbox->Count() == 0u, "Creation probe lost simultaneous native ownership");
            }
            catch (const std::exception &error) { _failure = error.what(); }
            catch (...) { _failure = "Unknown creation probe exception"; }
            owners.clear(); // Only release CPU refs. Normal Application Finalize owns Registry/native/GPU cleanup.
            return WriteReport(false);
        }
        bool Finish()
        {
            if (_failure.empty() && (!_ran || _records.size() != 300u || _registered != 300u || _inbox->Count() != 300u))
                _failure = "Creation/native destruction evidence incomplete after Application Finalize";
            return WriteReport(true); // Records and shared inbox only; no Context/wrapper/native access after Finalize.
        }

    private:
        bool WriteReport(bool finalized)
        {
            std::ofstream csv(_directory / "creation-samples.csv");
            csv << std::setprecision(12)
                << "sample_id,kind,requested_bytes,width,height,native_id,allocation_bytes,alignment,create_cpu_ms,desc_matches,"
                   "allocation_ready,creation_fence_ready\n";
            u64 requested_bytes = 0u, allocation_bytes = 0u;
            u32 allocation_ready = 0u;
            for (const auto &record : _records)
            {
                csv << record._index << ',' << (record._texture ? "texture" : "buffer") << ',' << record._requested_bytes << ','
                    << record._width << ',' << record._height << ',' << record._native_id << ',' << record._allocation_bytes << ','
                    << record._alignment << ',' << record._elapsed_ms << ',' << record._desc_matches << ',' << record._allocation_ready << ','
                    << record._creation_fence_ready << '\n';
                requested_bytes += record._requested_bytes; allocation_bytes += record._allocation_bytes;
                allocation_ready += record._allocation_ready;
            }
            csv.flush();
            if (!csv.good() && _failure.empty()) _failure = "Creation probe CSV write failed";
            if (!_failure.empty()) std::ofstream(_directory / "failure.txt") << _failure << '\n';
            std::ofstream report(_directory / "creation-summary.json");
            const char *status = !_failure.empty() ? "FAIL" : finalized ? "PASS" : "IN_PROGRESS";
            report << "{\"version\":2,\"status\":\"" << status << "\",\"seed\":17,\"expected\":300,\"created\":" << _records.size()
                << ",\"registered\":" << _registered << ",\"destroyed\":" << _inbox->Count() << ",\"native_allocation_ready\":" << allocation_ready
                << ",\"creation_fence_ready_snapshot\":" << _fence_ready_snapshot << ",\"application_finalized\":" << (finalized ? "true" : "false")
                << ",\"requested_bytes\":" << requested_bytes << ",\"allocation_info_bytes\":" << allocation_bytes
                << ",\"scope\":\"Post-sampling/golden CreateBuffer/CreateTexture inclusive validation, wrapper, Registry, CreateResourceSync/submit;"
                   " not pure native creation; no initialization/payload oracle\",\"native_bytes_scope\":\"GetResourceAllocationInfo, not residency\","
                   "\"readiness_scope\":\"allocation_ready checks native existence/desc; creation_fence_ready is only an IsReady snapshot before CPU release\","
                   "\"destruction_scope\":\"Exact probe natives; sole Application Finalize owns cleanup; callback only publishes preallocated event/count\"}\n";
            report.flush();
            return _failure.empty() && csv.good() && report.good();
        }
        std::filesystem::path _directory;
        std::shared_ptr<Inbox> _inbox = std::make_shared<Inbox>();
        std::vector<Record> _records;
        String _failure;
        u32 _registered = 0u, _fence_ready_snapshot = 0u;
        bool _ran = false;
    };
}