#pragma once
#ifndef __D3DGPUTIMER_H__
#define __D3DGPUTIMER_H__
#include "Framework/Common/TimeMgr.h"
#include "Render/RenderConstants.h"
#include <d3dx12.h>
#include "Render/RenderFrameTicket.h"
#include <memory>

namespace Ailu::RHI::DX12
{
    //https://github.com/TheRealMJP/DeferredTexturing/blob/experimental/SampleFramework12/v1.01/Graphics/Profiler.cpp
    class D3DGPUTimer : public IGPUTimer
    {
    public:
        D3DGPUTimer() :
            m_gpuFreqInv(1.f),
            m_avg{},
            m_timing{},
            m_maxframeCount(0)
        {}

        D3DGPUTimer(ID3D12Device* device, ID3D12CommandQueue* commandQueue, UINT maxFrameCount) :
            m_gpuFreqInv(1.f),
            m_avg{},
            m_timing{}
        {
            RestoreDevice(device, commandQueue, maxFrameCount);
        }

        D3DGPUTimer(const D3DGPUTimer&) = delete;
        D3DGPUTimer& operator=(const D3DGPUTimer&) = delete;

        D3DGPUTimer(D3DGPUTimer&&) = default;
        D3DGPUTimer& operator=(D3DGPUTimer&&) = default;

        ~D3DGPUTimer() { ReleaseDevice(); }

        // Indicate beginning & end of frame
        void BeginFrame(Render::RHICommandBuffer * cmd) final;
        void EndFrame() final;

        // Start/stop a particular performance timer (don't start same index more than once in a single frame)
        void Start(Render::RHICommandBuffer * cmd, u32 timerid = 0) final;
        void Stop(Render::RHICommandBuffer * cmd, u32 timerid = 0) final;

        // Reset running average
        void Reset() final;

        // Returns delta time in milliseconds
        f64 GetElapsedMS(u32 timerid = 0) const final;

        // Returns running average in milliseconds
        f32 GetAverageMS(u32 timerid = 0) const final
        {
            return (timerid < Render::RenderConstants::kMaxGpuTimerNum) ? m_avg[timerid] : 0.f;
        }

        // Opt-in queue interval timing. Three physical ticket slots, independent readbacks, no legacy profiler timestamp reuse.
        void SetSubmissionTimingEnabled(bool enabled, ID3D12Device *device, ID3D12CommandQueue *queue);
        bool SubmissionTimingEnabled() const noexcept;
        bool RecordSubmissionBegin(ID3D12GraphicsCommandList *command, const Render::FrameTicket &ticket, u64 completed);
        void RecordSubmissionEnd(ID3D12GraphicsCommandList *command, const Render::FrameTicket &ticket, u64 completed);
        void SubmissionTimingSubmitted(const Render::FrameTicket &ticket, bool terminal, u32 external_wait_count, u64 fence);
        void SubmissionTimingFailed(const Render::FrameTicket &ticket, u64 fence = 0u);
        void AbortIncompleteSubmissionTimings();
        u64 PendingSubmissionTimingFence() const;
        void CollectSubmissionTimings(u64 completed, bool final_collection = false);

        // Device management
        void ReleaseDevice() final;

        void RestoreDevice(ID3D12Device* device,ID3D12CommandQueue* commandQueue, UINT maxFrameCount);

    private:
        struct PassReadbackState;
        std::shared_ptr<PassReadbackState> _pass_readback;
        struct SubmissionTimingState;
        std::shared_ptr<SubmissionTimingState> _submission_timing;
        //kMaxGpuTimerNum * kBakcBufferCount
        static const size_t c_timerSlots = Render::RenderConstants::kMaxGpuTimerNum * Render::RenderConstants::kFrameCount;

        Microsoft::WRL::ComPtr<ID3D12QueryHeap> m_heap;
        Microsoft::WRL::ComPtr<ID3D12Resource>  m_buffer;
        // clock/per ms
        f64                                  m_gpuFreqInv;
        f32                                   m_avg[Render::RenderConstants::kMaxGpuTimerNum];
        //timestamp data
        u64                                  m_timing[c_timerSlots];
        //back buffer num
        u64                                  m_maxframeCount;

    };
}

#endif // !D3DGPUTIMER_H__

