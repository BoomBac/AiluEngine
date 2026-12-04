#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Framework/Common/Allocator.hpp"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include "Render/FrameDebugger/FrameCaptureFinalizer.h"
#include "Render/FrameDebugger/CapturedTextureCapture.h"
#include "Framework/Common/Log.h"

namespace Ailu::Render::FrameDebugger
{
void FrameCaptureService::RequestCapture(const FrameCaptureOptions &options)
{
    Ref<FrameCapture> previous;
    {
        std::lock_guard lock(s_mutex);
        const EFrameCaptureState state = s_state.load(std::memory_order_acquire);
        if (state != EFrameCaptureState::kIdle && state != EFrameCaptureState::kReady)
            return;
        previous = std::move(s_latest_capture);
        s_options = options;
        s_cancel_requested.store(false, std::memory_order_release);
        s_capture_requested.store(true, std::memory_order_release);
        s_state.store(EFrameCaptureState::kArmed, std::memory_order_release);
    }
    // Replacing a capture cancels only unfinished image transports. Completed immutable pixels remain valid for external readers.
    if (previous)
        for (const auto &image : previous->CapturedImages())
            image->Cancel();
    LOG_INFO("FrameDebugger: Capture requested (mode={})", (u8)options._output_mode);
}

void FrameCaptureService::CancelCapture()
{
    Ref<FrameCapture> previous;
    FrameCaptureSession *session = nullptr;
    {
        std::lock_guard lock(s_mutex);
        s_capture_requested.store(false, std::memory_order_release);
        session = s_active_session.exchange(nullptr, std::memory_order_acq_rel);
        previous = s_latest_capture;
        if (session != nullptr)
            s_latest_capture.reset();
        s_state.store(EFrameCaptureState::kIdle, std::memory_order_release);
    }
    // Image transport cancellation and session/writer destruction may release arbitrary owned callbacks.
    if (previous)
        for (const auto &image : previous->CapturedImages())
            image->Cancel();
    AL_DELETE(session);
}

void FrameCaptureService::RequestCancelCapture()
{
    s_cancel_requested.store(true, std::memory_order_release);
}

void FrameCaptureService::BeginFrame(u64 frame_index)
{
    if (s_cancel_requested.exchange(false, std::memory_order_acq_rel))
        CancelCapture();
    if (!s_capture_requested.load(std::memory_order_acquire))
        return;

    std::lock_guard lock(s_mutex);
    if (s_state.load() != EFrameCaptureState::kArmed && s_state.load() != EFrameCaptureState::kIdle)
        return;

    s_capture_requested.store(false);
    s_current_frame_index = frame_index;

    auto session = AL_NEW_TAG(EMemoryTag::kTemporary, FrameCaptureSession, s_options);
    session->SetFrameIndex(frame_index);
    session->_capture_revision = s_capture_revision.load(std::memory_order_relaxed) + 1u;
    s_active_session.store(session, std::memory_order_release);
    s_state.store(EFrameCaptureState::kCapturing, std::memory_order_release);
}

void FrameCaptureService::FinalizeFrame()
{
    FrameCaptureSession *session = nullptr;
    {
        // Only the capture boundary takes this lock; per-command writers remain independently owned by recording jobs.
        std::unique_lock lock(s_mutex);
        if (s_state.load(std::memory_order_acquire) != EFrameCaptureState::kCapturing)
            return;
        s_state.store(EFrameCaptureState::kFinalizing, std::memory_order_release);
        session = s_active_session.exchange(nullptr, std::memory_order_acq_rel);
        if (session == nullptr)
        {
            s_state.store(EFrameCaptureState::kIdle, std::memory_order_release);
            return;
        }
        try
        {
            Ref<FrameCapture> capture = MakeRef<FrameCapture>();
            CapturedTextureCapture::Seal(*session);
            FrameCaptureFinalizer::Finalize(*session, *capture);
            capture->CalculateStatistics();
            capture->Statistics()._is_truncated = session->IsTruncated();
            capture->Statistics()._capture_cpu_memory = session->ArenaUsedSize();
            const u32 revision = s_capture_revision.load(std::memory_order_relaxed) + 1u;
            capture->Statistics()._capture_revision = revision;
            s_latest_capture = std::move(capture);
            s_capture_revision.store(revision, std::memory_order_release);
            s_state.store(EFrameCaptureState::kReady, std::memory_order_release);
        }
        catch (...)
        {
            s_state.store(EFrameCaptureState::kIdle, std::memory_order_release);
            lock.unlock();
            AL_DELETE(session);
            throw;
        }
    }
    AL_DELETE(session);
}

FrameCaptureSession *FrameCaptureService::ActiveSession()
{
    EFrameCaptureState state = s_state.load(std::memory_order_acquire);
    if (state != EFrameCaptureState::kCapturing)
        return nullptr;
    return s_active_session.load(std::memory_order_acquire);
}

Ref<const FrameCapture> FrameCaptureService::LatestCapture()
{
    std::lock_guard lock(s_mutex);
    return s_latest_capture;
}

EFrameCaptureState FrameCaptureService::State()
{
    return s_state.load(std::memory_order_acquire);
}

} // namespace Ailu::Render::FrameDebugger
