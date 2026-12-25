#include "Framework/Common/Log.h"
#include "pch.h"
#include "Render/GraphicsContext.h"
#include "RHI/DX12/D3DGPUTimer.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "Render/RenderingStates.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
//放到最后，否则编译有报错
#include "RHI/DX12/dxhelper.h"

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
#ifndef IID_GRAPHICS_PPV_ARGS
#define IID_GRAPHICS_PPV_ARGS(x) IID_PPV_ARGS(x)
#endif

    namespace
    {
        inline f32 lerp(f32 a, f32 b, f32 f)
        {
            return (1.f - f) * a + f * b;
        }

        inline f32 UpdateRunningAverage(f32 avg, f32 value)
        {
            return lerp(value, avg, 0.95f);
        }

        inline void DebugWarnings(u32 timerid, uint64_t start, uint64_t end)
        {
#if defined(_DEBUG)
            if (!start && end > 0)
            {
                char buff[128] = {};
                sprintf_s(buff, "ERROR: Timer %u stopped but not started\n", timerid);
                OutputDebugStringA(buff);
            }
            else if (start > 0 && !end)
            {
                char buff[128] = {};
                sprintf_s(buff, "ERROR: Timer %u started but not stopped\n", timerid);
                OutputDebugStringA(buff);
            }
#else
            UNREFERENCED_PARAMETER(timerid);
            UNREFERENCED_PARAMETER(start);
            UNREFERENCED_PARAMETER(end);
#endif
        }


    };

    void D3DGPUTimer::BeginFrame(RHICommandBuffer * cmd)
    {
        auto commandList = static_cast<D3DCommandBuffer*>(cmd)->NativeCmdList();
        UNREFERENCED_PARAMETER(commandList);
    }

    struct D3DGPUTimer::PassReadbackState
    {
        struct Entry
        {
            u64 _serial = 0, _fence = 0;
        };
        std::mutex _mutex;
        std::vector<Entry> _entries;
        std::vector<size_t> _pending;
        std::array<u64, RenderConstants::kMaxGpuTimerNum> _last_read{};
        u64 _serial = 0;
    };

    void D3DGPUTimer::EndFrame()
    {
        const auto state = _pass_readback;
        if (!state || !m_buffer) return;
        const u64 completed = GraphicsContext::Get().GetFenceValueGPU();
        if (completed == ~u64(0)) return; // Device removal is not completion.
        {
            std::lock_guard lock(state->_mutex);
            SIZE_T first = SIZE_MAX, last = 0;
            for (const auto i : state->_pending)
            {
                const auto &entry = state->_entries[i];
                if (entry._fence == 0u || completed < entry._fence) continue;
                const SIZE_T offset = i * 2u * sizeof(u64);
                first = std::min(first, offset);
                last = std::max(last, offset + 2u * sizeof(u64));
            }
            if (first != SIZE_MAX)
            {
                const D3D12_RANGE range{first, last}, no_write{0, 0};
                void *mapped_data = nullptr;
                ThrowIfFailed(m_buffer->Map(0, &range, &mapped_data));
                const auto *mapped = static_cast<const u64 *>(mapped_data);
                for (size_t cursor = 0; cursor < state->_pending.size();)
                {
                    const auto i = state->_pending[cursor];
                    auto &entry = state->_entries[i];
                    if (entry._fence == 0u || completed < entry._fence) { ++cursor; continue; }
                    // Map returns the base of the resource, not the start of range.
                    const u64 *ticks = mapped + 2u * i;
                    const auto timer = i % RenderConstants::kMaxGpuTimerNum;
                    if (entry._serial > state->_last_read[timer] && ticks[0] != 0u && ticks[1] >= ticks[0])
                    {
                        m_timing[timer * 2u] = ticks[0];
                        m_timing[timer * 2u + 1u] = ticks[1];
                        state->_last_read[timer] = entry._serial;
                        m_avg[timer] = UpdateRunningAverage(m_avg[timer], f32(double(ticks[1] - ticks[0]) * m_gpuFreqInv));
                    }
                    entry = {};
                    state->_pending[cursor] = state->_pending.back();
                    state->_pending.pop_back();
                }
                m_buffer->Unmap(0, &no_write);
            }
        }
    }

    struct D3DGPUTimer::SubmissionTimingState
    {
        // Invalid reasons:1 identity,2 occupied slot,3 missing terminal,4 submission failure,5 map failure,
        //6 missing/reversed ticks,7 missing begin,8 device removal. Nonzero external wait count is a flag, not invalidation.
        struct Slot
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
            Render::SubmissionGpuSample _sample;
            Render::FrameTicket _ticket;
            u64 _last_fence = 0u;
            bool _occupied = false, _begin_recorded = false, _end_recorded = false, _invalid_published = false, _unfenced_failure = false;
        };
        std::atomic<bool> _enabled{false};
        std::mutex _mutex;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> _queries;
        std::array<Slot, 3u> _slots;
        u64 _frequency = 0u;
        u64 _last_invalid_frame = Render::kInvalidRenderingFrameId;
        bool _has_invalid_frame = false;

        void Reset(Slot &slot)
        {
            slot._sample = {};
            slot._ticket = {};
            slot._last_fence = 0u;
            slot._occupied = slot._begin_recorded = slot._end_recorded = slot._invalid_published = slot._unfenced_failure = false;
        }
        void Invalid(Slot &slot, u32 reason)
        {
            if (slot._invalid_published)
                return;
            slot._sample._valid = false;
            slot._sample._reason = reason;
            Render::RenderingStates::PublishSubmissionGpuSample(slot._sample);
            slot._invalid_published = true;
        }
        void Rejected(const Render::FrameTicket &ticket, u32 reason)
        {
            if (_has_invalid_frame && _last_invalid_frame == ticket._frame_id)
                return;
            Render::SubmissionGpuSample sample;
            sample._frame_id = ticket._frame_id;
            sample._slot_index = ticket._slot_index;
            sample._slot_epoch = ticket._slot_epoch;
            sample._frequency = _frequency;
            sample._reason = reason;
            Render::RenderingStates::PublishSubmissionGpuSample(sample);
            _last_invalid_frame = ticket._frame_id;
            _has_invalid_frame = true;
        }
        void Collect(Slot &slot, u64 completed, bool final_collection)
        {
            if (!slot._occupied)
                return;
            slot._sample._completed_fence = completed;
            if (slot._unfenced_failure)
                return; // A previous prefix fence does not cover a later executed-but-unfenced timestamp write.
            if (completed == ~u64(0))
            {
                Invalid(slot, 8u);
                return; // Unknown completion remains pinned; do not map or overwrite its query pair.
            }
            if (slot._sample._fence == 0u && !slot._invalid_published)
            {
                if (!final_collection)
                    return;
                Invalid(slot, 3u); // Missing terminal stays fence0 in the invalid sample; a prefix is not a terminal fence.
            }
            const u64 retirement_fence = slot._sample._fence != 0u ? slot._sample._fence : slot._last_fence;
            if (retirement_fence == 0u || completed < retirement_fence)
                return;
            if (!slot._invalid_published)
            {
                if (!slot._begin_recorded || !slot._end_recorded)
                    Invalid(slot, !slot._begin_recorded ? 7u : 3u);
                else
                {
                    const D3D12_RANGE read{0u, sizeof(u64) * 2u}, no_write{0u, 0u};
                    void *mapped = nullptr;
                    if (FAILED(slot._readback->Map(0u, &read, &mapped)) || mapped == nullptr)
                        Invalid(slot, 5u);
                    else
                    {
                        std::array<u64, 2u> ticks{};
                        std::memcpy(ticks.data(), mapped, sizeof(ticks));
                        slot._readback->Unmap(0u, &no_write);
                        slot._sample._begin_tick = ticks[0];
                        slot._sample._end_tick = ticks[1];
                        if (ticks[0] == 0u || ticks[1] < ticks[0] || _frequency == 0u)
                            Invalid(slot, 6u);
                        else
                        {
                            slot._sample._valid = true;
                            Render::RenderingStates::PublishSubmissionGpuSample(slot._sample);
                        }
                    }
                }
            }
            Reset(slot);
        }
        Slot *Prepare(const Render::FrameTicket &ticket, u64 completed)
        {
            if (!ticket.IsValid() || ticket._slot_index >= _slots.size())
            {
                Rejected(ticket, 1u);
                return nullptr;
            }
            auto &slot = _slots[ticket._slot_index];
            if (slot._occupied && slot._ticket != ticket)
            {
                Collect(slot, completed, false);
                if (slot._occupied)
                {
                    Rejected(ticket, 2u);
                    return nullptr;
                }
            }
            if (!slot._occupied)
            {
                slot._occupied = true;
                slot._ticket = ticket;
                slot._sample._frame_id = ticket._frame_id;
                slot._sample._slot_index = ticket._slot_index;
                slot._sample._slot_epoch = ticket._slot_epoch;
                slot._sample._query_pair = ticket._slot_index * 2u;
                slot._sample._frequency = _frequency;
            }
            return slot._invalid_published ? nullptr : &slot;
        }
    };

    void D3DGPUTimer::SetSubmissionTimingEnabled(bool enabled, ID3D12Device *device, ID3D12CommandQueue *queue)
    {
        if (enabled && !_submission_timing)
        {
            auto state = std::make_shared<SubmissionTimingState>();
            ThrowIfFailed(queue->GetTimestampFrequency(&state->_frequency));
            if (state->_frequency == 0u || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
                throw std::runtime_error("Submission GPU timing requires a DIRECT queue with a nonzero timestamp frequency");
            D3D12_QUERY_HEAP_DESC query{};
            query.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            query.Count = 6u;
            ThrowIfFailed(device->CreateQueryHeap(&query, IID_PPV_ARGS(&state->_queries)));
            const auto heap = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);
            const auto buffer = CD3DX12_RESOURCE_DESC::Buffer(sizeof(u64) * 2u);
            for (auto &slot : state->_slots)
                ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                              nullptr, IID_PPV_ARGS(&slot._readback)));
            _submission_timing = std::move(state);
        }
        if (_submission_timing)
            _submission_timing->_enabled.store(enabled, std::memory_order_release);
    }
    bool D3DGPUTimer::SubmissionTimingEnabled() const noexcept
    {
        return _submission_timing && _submission_timing->_enabled.load(std::memory_order_acquire);
    }
    bool D3DGPUTimer::RecordSubmissionBegin(ID3D12GraphicsCommandList *command, const Render::FrameTicket &ticket, u64 completed)
    {
        if (!SubmissionTimingEnabled())
            return false;
        std::lock_guard lock(_submission_timing->_mutex);
        auto *slot = _submission_timing->Prepare(ticket, completed);
        if (slot == nullptr || slot->_begin_recorded)
            return false;
        command->EndQuery(_submission_timing->_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, ticket._slot_index * 2u);
        slot->_begin_recorded = true;
        return true;
    }
    void D3DGPUTimer::RecordSubmissionEnd(ID3D12GraphicsCommandList *command, const Render::FrameTicket &ticket, u64 completed)
    {
        if (!SubmissionTimingEnabled())
            return;
        std::lock_guard lock(_submission_timing->_mutex);
        auto *slot = _submission_timing->Prepare(ticket, completed);
        if (slot == nullptr)
            return;
        if (slot->_end_recorded)
        {
            _submission_timing->Invalid(*slot, 4u);
            return;
        }
        command->EndQuery(_submission_timing->_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, ticket._slot_index * 2u + 1u);
        command->ResolveQueryData(_submission_timing->_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, ticket._slot_index * 2u, 2u,
                                  slot->_readback.Get(), 0u);
        slot->_end_recorded = true;
    }
    void D3DGPUTimer::SubmissionTimingSubmitted(const Render::FrameTicket &ticket, bool terminal, u32 external_wait_count, u64 fence)
    {
        if (!SubmissionTimingEnabled())
            return;
        std::lock_guard lock(_submission_timing->_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= _submission_timing->_slots.size())
            return;
        auto &slot = _submission_timing->_slots[ticket._slot_index];
        if (!slot._occupied || slot._ticket != ticket)
            return;
        if (fence == 0u || fence == ~u64(0))
        {
            slot._unfenced_failure = true;
            _submission_timing->Invalid(slot, 4u);
            return;
        }
        slot._last_fence = std::max(slot._last_fence, fence);
        slot._sample._external_wait_count += external_wait_count;
        if (terminal)
        {
            slot._sample._fence = fence;
            if (!slot._begin_recorded || !slot._end_recorded)
                _submission_timing->Invalid(slot, !slot._begin_recorded ? 7u : 3u);
        }
    }
    void D3DGPUTimer::SubmissionTimingFailed(const Render::FrameTicket &ticket, u64 fence)
    {
        if (!SubmissionTimingEnabled())
            return;
        std::lock_guard lock(_submission_timing->_mutex);
        if (!ticket.IsValid() || ticket._slot_index >= _submission_timing->_slots.size())
        {
            _submission_timing->Rejected(ticket, 1u);
            return;
        }
        auto &slot = _submission_timing->_slots[ticket._slot_index];
        if (slot._occupied && slot._ticket != ticket)
        {
            _submission_timing->Rejected(ticket, 4u);
            return;
        }
        if (!slot._occupied)
        {
            slot._occupied = true;
            slot._ticket = ticket;
            slot._sample._frame_id = ticket._frame_id;
            slot._sample._slot_index = ticket._slot_index;
            slot._sample._slot_epoch = ticket._slot_epoch;
            slot._sample._query_pair = ticket._slot_index * 2u;
            slot._sample._frequency = _submission_timing->_frequency;
        }
        slot._sample._fence = fence; // Unknown submission cannot be replaced by an earlier prefix fence.
        slot._unfenced_failure = fence == 0u || fence == ~u64(0);
        _submission_timing->Invalid(slot, 4u);
    }
    void D3DGPUTimer::AbortIncompleteSubmissionTimings()
    {
        if (!SubmissionTimingEnabled())
            return;
        std::lock_guard lock(_submission_timing->_mutex);
        for (auto &slot : _submission_timing->_slots)
        {
            // A later frame's abort cannot revoke an older frame's successful terminal/fence sample.
            if (slot._occupied && slot._sample._fence == 0u)
                _submission_timing->Invalid(slot, 4u);
        }
    }
    u64 D3DGPUTimer::PendingSubmissionTimingFence() const
    {
        if (!SubmissionTimingEnabled())
            return 0u;
        std::lock_guard lock(_submission_timing->_mutex);
        u64 fence = 0u;
        for (const auto &slot : _submission_timing->_slots)
        {
            if (slot._occupied)
                fence = std::max(fence, std::max(slot._sample._fence, slot._last_fence));
        }
        return fence;
    }
    void D3DGPUTimer::CollectSubmissionTimings(u64 completed, bool final_collection)
    {
        if (!SubmissionTimingEnabled())
            return;
        std::lock_guard lock(_submission_timing->_mutex);
        for (auto &slot : _submission_timing->_slots)
            _submission_timing->Collect(slot, completed, final_collection);
    }

    void D3DGPUTimer::Start(RHICommandBuffer * cmd, u32 timerid)
    {
        auto commandList = static_cast<D3DCommandBuffer*>(cmd)->NativeCmdList();
        if (timerid >= RenderConstants::kMaxGpuTimerNum)
            throw std::out_of_range("Timer ID out of range");

        commandList->EndQuery(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, timerid * 2);
    }

    void D3DGPUTimer::Stop(RHICommandBuffer * cmd, u32 timerid)
    {
        static u32 frame = 0u;
        auto commandList = static_cast<D3DCommandBuffer*>(cmd)->NativeCmdList();
        if (timerid >= RenderConstants::kMaxGpuTimerNum)
            throw std::out_of_range("Timer ID out of range");

        const u32 start_query_index = timerid * 2;
        const u32 end_query_index = start_query_index + 1;
        commandList->EndQuery(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, end_query_index);
        const auto state = _pass_readback;
        if (state)
        {
            const size_t preferred = GraphicsContext::Get().CurBackbufIndex() * RenderConstants::kMaxGpuTimerNum + timerid;
            std::lock_guard lock(state->_mutex);
            size_t index = preferred;
            if (index >= state->_entries.size() || state->_entries[index]._serial != 0u)
            {
                // A previous query for this timer can still be outstanding in
                // the preferred slot. Use a free sibling before dropping timing.
                for (index = timerid; index < state->_entries.size(); index += RenderConstants::kMaxGpuTimerNum)
                    if (state->_entries[index]._serial == 0u) break;
            }
            if (index < state->_entries.size())
            {
                const u64 serial = ++state->_serial;
                const std::weak_ptr<PassReadbackState> owner = state;
                auto *d3d = static_cast<D3DCommandBuffer *>(cmd);
                d3d->AddPostSubmitCallback([owner, index, serial](u64 fence)
                {
                    if (fence == 0u) return;
                    if (const auto state = owner.lock())
                    {
                        std::lock_guard guard(state->_mutex);
                        auto &entry = state->_entries[index];
                        if (entry._serial == serial) entry._fence = fence;
                    }
                });
                state->_entries[index] = {serial, 0u};
                state->_pending.push_back(index);
                const UINT64 offset = index * 2u * sizeof(u64);
                commandList->ResolveQueryData(m_heap.Get(), D3D12_QUERY_TYPE_TIMESTAMP, start_query_index, 2, m_buffer.Get(), offset);
            }
            // No free per-pass slot? Keep the last completed measurement. Do not
            // overwrite an in-flight/unread sample and do not stall recording.
        }

    }

    void D3DGPUTimer::Reset()
    {
        memset(m_avg, 0, sizeof(m_avg));
    }

    f64 D3DGPUTimer::GetElapsedMS(u32 timerid) const
    {
        if (timerid >= RenderConstants::kMaxGpuTimerNum)
        {
            LOG_WARNING("Timer ID out of range");
            return 0.0;
        }

        u64 start = m_timing[timerid * 2];
        u64 end = m_timing[timerid * 2 + 1];

        if (end < start)
            return 0.0;

        return f64(end - start) * m_gpuFreqInv;
    }

    void D3DGPUTimer::ReleaseDevice()
    {
        _pass_readback.reset();
        std::memset(m_timing, 0, sizeof(m_timing));
        _submission_timing.reset();
        m_heap.Reset();
        m_buffer.Reset();
    }

    void D3DGPUTimer::RestoreDevice(ID3D12Device* device, ID3D12CommandQueue* commandQueue, UINT maxFrameCount)
    {
        m_maxframeCount = maxFrameCount;

        // Filter a debug warning coming when accessing a readback resource for the timing queries.
        // The readback resource handles multiple frames data via per-frame offsets within the same resource and CPU
        // maps an offset written "frame_count" frames ago and the data is guaranteed to had been written to by GPU by this time. 
        // Therefore the race condition doesn't apply in this case.
        ComPtr<ID3D12InfoQueue> d3dInfoQueue;
        if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&d3dInfoQueue))))
        {
            // Suppress individual messages by their ID.
            D3D12_MESSAGE_ID denyIds[] =
            {
                D3D12_MESSAGE_ID_EXECUTECOMMANDLISTS_GPU_WRITTEN_READBACK_RESOURCE_MAPPED,
            };

            D3D12_INFO_QUEUE_FILTER filter = {};
            filter.DenyList.NumIDs = _countof(denyIds);
            filter.DenyList.pIDList = denyIds;
            d3dInfoQueue->AddStorageFilterEntries(&filter);
            OutputDebugString(L"Warning: D3DGPUTimer is disabling an unwanted D3D12 debug layer warning: D3D12_MESSAGE_ID_EXECUTECOMMANDLISTS_GPU_WRITTEN_READBACK_RESOURCE_MAPPED.");
        }


        u64 gpuFreq;
        ThrowIfFailed(commandQueue->GetTimestampFrequency(&gpuFreq));
        LOG_WARNING("GPU Freq: {}", gpuFreq);
        m_gpuFreqInv = 1000.0 / double(gpuFreq);

        D3D12_QUERY_HEAP_DESC desc = {};
        desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
        desc.Count = c_timerSlots;
        ThrowIfFailed(device->CreateQueryHeap(&desc, IID_GRAPHICS_PPV_ARGS(m_heap.ReleaseAndGetAddressOf())));
        SetName(m_heap.Get(),L"D3DGPUTimerHeap");

        auto readBack = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_READBACK);

        // We allocate m_maxframeCount + 1 instances as an instance is guaranteed to be written to if maxPresentFrameCount frames
        // have been submitted since. This is due to a fact that Present stalls when none of the m_maxframeCount frames are done/available.
        size_t nPerFrameInstances = m_maxframeCount + 1;

        const size_t sample_count = nPerFrameInstances * RenderConstants::kMaxGpuTimerNum;
        _pass_readback = std::make_shared<PassReadbackState>();
        _pass_readback->_entries.resize(sample_count);
        _pass_readback->_pending.reserve(sample_count);
        std::memset(m_timing, 0, sizeof(m_timing));
        std::memset(m_avg, 0, sizeof(m_avg));
        auto bufferDesc = CD3DX12_RESOURCE_DESC::Buffer(sample_count * 2u * sizeof(u64));
        ThrowIfFailed(device->CreateCommittedResource(
            &readBack,
            D3D12_HEAP_FLAG_NONE,
            &bufferDesc,
            D3D12_RESOURCE_STATE_COPY_DEST,
            nullptr,
            IID_GRAPHICS_PPV_ARGS(m_buffer.ReleaseAndGetAddressOf()))
        );
        SetDebugResourceName(m_buffer.Get(), "D3DGPUTimerBuffer");
    }
}
