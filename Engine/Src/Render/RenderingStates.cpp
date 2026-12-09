#include "pch.h"
#include "Render/RenderingStates.h"

#include "Framework/Common/Application.h"

#include <mutex>
#include <chrono>
#include <vector>

namespace Ailu::Render
{
    namespace
    {
        CommandRenderingStatesData s_frontend_data;
        void RequireFrontendOwner();
        std::mutex s_snapshot_mutex, s_capture_mutex;
        SubmissionCaptureStatus s_capture_status;

        template<typename value_t>
        struct SubmissionCaptureRing
        {
            std::vector<value_t> _storage;
            size_t _head = 0u, _count = 0u;
            void Push(const value_t &value, u64 &overflow)
            {
                if (_count == _storage.size())
                {
                    ++overflow;
                    return;
                }
                _storage[(_head + _count) % _storage.size()] = value;
                ++_count;
            }
            void Drain(Vector<value_t> &out)
            {
                for (size_t index = 0u; index < _count; ++index)
                    out.emplace_back(_storage[(_head + index) % _storage.size()]);
                _head = (_head + _count) % std::max<size_t>(1u, _storage.size());
                _count = 0u;
            }
        };
        SubmissionCaptureRing<RenderingStatesData> s_completed_submissions;
        SubmissionCaptureRing<SubmissionTraceEvent> s_submission_events;
        SubmissionCaptureRing<SubmissionGpuSample> s_submission_gpu_samples;

        template<typename value_t>
        void DrainRing(SubmissionCaptureRing<value_t> &ring, Vector<value_t> &out)
        {
            RequireFrontendOwner();
            size_t capacity;
            {
                std::lock_guard lock(s_capture_mutex);
                capacity = ring._storage.size();
            }
            // Configuration/draining share the Main owner. Reserve outside the collector lock; all stored values are POD.
            out.reserve(out.size() + capacity);
            std::lock_guard lock(s_capture_mutex);
            ring.Drain(out);
        }

        void RequireFrontendOwner()
        {
            if (Application::Instance() != nullptr && !Application::IsMainThread())
                throw std::logic_error("Frontend rendering statistics require the application main thread");
        }
    }

    CommandRenderingStatesData &RenderingStates::FrontendData(u64 frame_id)
    {
        RequireFrontendOwner();
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid frontend statistics frame");
        if (s_frontend_data._frontend_frame_id != kInvalidRenderingFrameId && s_frontend_data._frontend_frame_id != frame_id)
            throw std::logic_error("Frontend rendering statistics must be sealed before advancing frames");
        s_frontend_data._frontend_frame_id = frame_id;
        return s_frontend_data;
    }

    CommandRenderingStatesData RenderingStates::TakeFrontendData(u64 frame_id)
    {
        RequireFrontendOwner();
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid frontend statistics frame");
        if (s_frontend_data._frontend_frame_id != kInvalidRenderingFrameId && s_frontend_data._frontend_frame_id != frame_id)
            throw std::logic_error("Cannot seal frontend rendering statistics into a different frame");
        const auto data = s_frontend_data;
        s_frontend_data.Reset();
        return data;
    }

    void RenderingStates::DiscardFrontendData()
    {
        RequireFrontendOwner();
        s_frontend_data.Reset();
    }

    void RenderingStates::BeginBackendFrame(u64 frame_id)
    {
        if (frame_id == kInvalidRenderingFrameId)
            throw std::invalid_argument("Invalid backend statistics frame");
        if (s_render_data._frame_id != frame_id)
            s_render_data._submission = SubmissionFrameTelemetry{};
        s_render_data._frame_id = frame_id;
    }

    RenderingStatesData RenderingStates::DisplayData()
    {
        std::lock_guard lock(s_snapshot_mutex);
        return s_display_data;
    }

    void RenderingStates::Reset()
    {
        {
            std::lock_guard lock(s_snapshot_mutex);
            s_display_data = s_render_data;
        }
        DiscardBackendData();
    }

    void RenderingStates::DiscardBackendData()
    {
        memset(&s_render_data, 0, offsetof(RenderingStatesData, _flag));
        s_render_data._frame_id = kInvalidRenderingFrameId;
        s_render_data._submission = SubmissionFrameTelemetry{};
    }

    std::atomic<bool> RenderingStates::s_submission_capture_enabled{false};
    std::atomic<bool> RenderingStates::s_submission_trace_enabled{false};

    void RenderingStates::ConfigureSubmissionCapture(bool enabled, u32 frame_capacity, u32 event_capacity)
    {
        RequireFrontendOwner();
        if (!enabled)
        {
            s_submission_trace_enabled.store(false, std::memory_order_relaxed);
            s_submission_capture_enabled.store(false, std::memory_order_relaxed);
            std::lock_guard lock(s_capture_mutex);
            s_capture_status._enabled = false;
            return;
        }
        if (frame_capacity == 0u)
            throw std::invalid_argument("Submission capture needs a nonzero bounded completion capacity");
        SubmissionCaptureRing<RenderingStatesData> frames;
        SubmissionCaptureRing<SubmissionTraceEvent> events;
        SubmissionCaptureRing<SubmissionGpuSample> gpu;
        frames._storage.resize(frame_capacity);
        events._storage.resize(event_capacity);
        gpu._storage.resize(frame_capacity);
        {
            std::lock_guard lock(s_capture_mutex);
            std::swap(s_completed_submissions, frames);
            std::swap(s_submission_events, events);
            std::swap(s_submission_gpu_samples, gpu);
            s_capture_status = {};
            s_capture_status._enabled = true;
        }
        s_submission_capture_enabled.store(true, std::memory_order_relaxed);
        s_submission_trace_enabled.store(event_capacity != 0u, std::memory_order_relaxed);
    }

    SubmissionCaptureStatus RenderingStates::CaptureSubmissionCaptureStatus()
    {
        std::lock_guard lock(s_capture_mutex);
        return s_capture_status;
    }

    void RenderingStates::PublishCompletedSubmission(const RenderingStatesData &data)
    {
        {
            std::lock_guard lock(s_snapshot_mutex);
            s_display_data = data;
        }
        if (!IsSubmissionCaptureEnabled())
            return;
        std::lock_guard lock(s_capture_mutex);
        if (s_capture_status._enabled)
            s_completed_submissions.Push(data, s_capture_status._frame_overflow);
    }

    void RenderingStates::DrainCompletedSubmissions(Vector<RenderingStatesData> &out) { DrainRing(s_completed_submissions, out); }

    void RenderingStates::RecordSubmissionTrace(SubmissionTraceEvent event)
    {
        if (!IsSubmissionTraceEnabled())
            return;
#if AL_PLATFORM_WINDOWS
        if (event._thread_id == 0u)
            event._thread_id = static_cast<u32>(::GetCurrentThreadId());
#endif
        std::lock_guard lock(s_capture_mutex);
        if (s_capture_status._enabled)
            s_submission_events.Push(event, s_capture_status._event_overflow);
    }

    void RenderingStates::DrainSubmissionTrace(Vector<SubmissionTraceEvent> &out) { DrainRing(s_submission_events, out); }

    void RenderingStates::PublishSubmissionGpuSample(const SubmissionGpuSample &sample)
    {
        if (!IsSubmissionCaptureEnabled())
            return;
        std::lock_guard lock(s_capture_mutex);
        if (s_capture_status._enabled)
            s_submission_gpu_samples.Push(sample, s_capture_status._gpu_overflow);
    }

    void RenderingStates::DrainSubmissionGpuSamples(Vector<SubmissionGpuSample> &out) { DrainRing(s_submission_gpu_samples, out); }

    i64 RenderingStates::SubmissionClockNs() noexcept
    {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    SubmissionTraceScope::~SubmissionTraceScope() noexcept
    {
        if (_begin_ns == 0)
            return;
        SubmissionTraceEvent event;
        event._frame_id = _frame_id;
        event._target_frame_id = _target_frame_id;
        event._fence = _fence;
        event._begin_ns = _begin_ns;
        event._end_ns = RenderingStates::SubmissionClockNs();
        event._phase = _phase;
        event._reason = _reason;
        RenderingStates::RecordSubmissionTrace(event);
    }
}
