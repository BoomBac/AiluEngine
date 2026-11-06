#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace Ailu::Tests
{
    // Tool-owned resources. The caller owns the queue, submission fence, waits and recording lifetime.
    // Each slot has its own readback resource: mapping a completed slot never maps an in-flight resource.
    class BenchmarkGpuQueries final
    {
    public:
        struct Result
        {
            uint64_t _frame_id = 0, _submit_id = 0, _fence_value = 0, _completed_value = 0, _frequency = 0;
            uint32_t _slot = 0, _query_pair = 0;
            std::array<uint64_t, 4> _ticks{};
        };
        BenchmarkGpuQueries(ID3D12Device *device, ID3D12CommandQueue *queue, uint32_t capacity) : _device(device), _slots(capacity)
        {
            Require(device && queue && capacity > 0 && capacity <= 16, "Invalid GPU query capacity/device/queue");
            Require(queue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT, "Benchmark queries require the DIRECT queue");
            Check(queue->GetTimestampFrequency(&_frequency), "Timestamp frequency query failed");
            Require(_frequency != 0, "Zero timestamp frequency");
            D3D12_QUERY_HEAP_DESC query{};
            query.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            query.Count = capacity * 4;
            Check(device->CreateQueryHeap(&query, IID_PPV_ARGS(&_queries)), "Timestamp heap creation failed");
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = 4 * sizeof(uint64_t);
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1;
            buffer.SampleDesc.Count = 1;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            for (auto &slot: _slots)
                Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST,
                                                      nullptr, IID_PPV_ARGS(&slot._readback)), "Timestamp readback creation failed");
        }
        BenchmarkGpuQueries(const BenchmarkGpuQueries &) = delete;
        BenchmarkGpuQueries &operator=(const BenchmarkGpuQueries &) = delete;
        void Begin(ID3D12GraphicsCommandList *command, uint32_t slot_index, uint64_t frame_id)
        {
            auto &slot = _slots.at(slot_index);
            Require(slot._state == State::kIdle, "GPU query slot reused before collection");
            Require(!_has_frame || frame_id > _last_frame, "Duplicate/nonmonotonic GPU frame ID");
            _has_frame = true;
            _last_frame = frame_id;
            slot._result = {};
            slot._result._slot = slot_index;
            slot._result._query_pair = slot_index * 4;
            slot._result._frame_id = frame_id;
            slot._result._frequency = _frequency;
            slot._state = State::kRecording;
            command->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot_index * 4);
            command->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot_index * 4 + 1);
        }
        void End(ID3D12GraphicsCommandList *command, uint32_t slot_index)
        {
            auto &slot = _slots.at(slot_index);
            Require(slot._state == State::kRecording, "Missing GPU query Begin");
            command->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot_index * 4 + 2);
            command->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot_index * 4 + 3);
            command->ResolveQueryData(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, slot_index * 4, 4, slot._readback.Get(), 0);
            slot._state = State::kResolved;
        }
        void Submitted(uint32_t slot_index, uint64_t submit_id, uint64_t fence_value)
        {
            auto &slot = _slots.at(slot_index);
            Require(slot._state == State::kResolved && fence_value > _last_fence && submit_id > _last_submit, "Invalid GPU submission identity");
            _last_fence = slot._result._fence_value = fence_value;
            _last_submit = slot._result._submit_id = submit_id;
            slot._state = State::kSubmitted;
        }
        bool Ready(uint32_t slot_index, ID3D12Fence *fence) const
        {
            return Ready(slot_index, fence->GetCompletedValue());
        }
        bool Ready(uint32_t slot_index, uint64_t completed) const
        {
            const auto &slot = _slots.at(slot_index);
            Require(slot._state == State::kSubmitted, "Query not submitted");
            Check(_device->GetDeviceRemovedReason(), "GPU device removed");
            Require(completed != UINT64_MAX, "GPU device removed (Fence sentinel)");
            return completed >= slot._result._fence_value;
        }
        Result Collect(uint32_t slot_index, ID3D12Fence *fence)
        {
            return Collect(slot_index, fence->GetCompletedValue());
        }
        Result Collect(uint32_t slot_index, uint64_t completed)
        {
            Require(Ready(slot_index, completed), "GPU Fence not ready; query readback rejected");
            auto &slot = _slots.at(slot_index);
            slot._result._completed_value = completed;
            const D3D12_RANGE range{0, sizeof(slot._result._ticks)}, no_write{0, 0};
            void *mapped = nullptr;
            Check(slot._readback->Map(0, &range, &mapped), "Timestamp map failed");
            std::memcpy(slot._result._ticks.data(), mapped, range.End);
            slot._readback->Unmap(0, &no_write);
            const auto &ticks = slot._result._ticks;
            Require(ticks[0] > 0 && ticks[0] <= ticks[1] && ticks[1] <= ticks[2] && ticks[2] <= ticks[3], "Missing/reversed GPU query");
            slot._state = State::kIdle;
            return slot._result;
        }
    private:
        enum class State { kIdle, kRecording, kResolved, kSubmitted };
        struct Slot
        {
            Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
            Result _result;
            State _state = State::kIdle;
        };
        static void Require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
        static void Check(HRESULT value, const char *message) { Require(SUCCEEDED(value), message); }
        ID3D12Device *_device;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> _queries;
        std::vector<Slot> _slots;
        uint64_t _frequency = 0, _last_frame = 0, _last_fence = 0, _last_submit = 0;
        bool _has_frame = false;
    };
}
