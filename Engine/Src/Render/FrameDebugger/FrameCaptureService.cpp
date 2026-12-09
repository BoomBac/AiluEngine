#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#include "Render/FrameDebugger/FrameCaptureFinalizer.h"
#include "Render/FrameDebugger/CapturedTextureCapture.h"
#include "Framework/Common/Log.h"
#include "Render/GraphicsContext.h"
#include <stdexcept>

namespace Ailu::Render::FrameDebugger
{
namespace
{
bool DrainCaptureRecorders()
{
    auto *context = g_pGfxContext;
    if (context == nullptr)
        return true;
    if (!context->IsFrontendOwnerThread())
        return false;
    if (context->HasProducingFrame())
    {
        const u64 frame_id = context->GetProducingFrameId();
        // A reserved identity is not admitted yet. An admitted unsealed producer must defer rather than wait for its own Seal.
        if (context->IsSubmissionFrameAdmitted(frame_id) && !context->IsSubmissionFrameSealed(frame_id))
            return false;
    }
    context->DrainSubmissionFrames();
    // BeginFrame runs after Reserve but before Begin. The reserved frontend identity does not own backend borrowers yet.
    // Prefix drain also joins standalone capture writers; it neither seals the new frame nor waits for GPU idle.
    context->FlushPendingCommands();
    return true;
}
}
void FrameCaptureService::RequestCapture(const FrameCaptureOptions &options)
{
    if ((g_pGfxContext != nullptr && !g_pGfxContext->IsFrontendOwnerThread()) ||
        (Application::Instance() != nullptr && !Application::IsMainThread()))
        throw std::logic_error("Frame capture requests require the Main owner");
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
    if (!DrainCaptureRecorders())
    {
        RequestCancelCapture();
        return;
    }
    CancelCaptureAfterRecorderRetirement();
}

void FrameCaptureService::CancelCaptureAfterRecorderRetirement()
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

bool FrameCaptureService::NeedsSerializedSubmission()
{
    const auto state = s_state.load(std::memory_order_acquire);
    return s_capture_requested.load(std::memory_order_acquire) || s_cancel_requested.load(std::memory_order_acquire) ||
           state == EFrameCaptureState::kArmed || state == EFrameCaptureState::kCapturing || state == EFrameCaptureState::kFinalizing;
}

void FrameCaptureService::BeginFrame(u64 frame_index)
{
    const auto state = s_state.load(std::memory_order_acquire);
    const bool needs_boundary = s_capture_requested.load(std::memory_order_acquire) || s_cancel_requested.load(std::memory_order_acquire) ||
                                state == EFrameCaptureState::kCapturing || state == EFrameCaptureState::kFinalizing;
    if (!needs_boundary)
        return;
    // No service mutex is held: the older backend may finalize its session while this CPU-only boundary joins it.
    if (!DrainCaptureRecorders())
        throw std::logic_error("Frame capture admission requires Main before the next unsealed submission frame");
    if (s_cancel_requested.exchange(false, std::memory_order_acq_rel))
        CancelCaptureAfterRecorderRetirement();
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
