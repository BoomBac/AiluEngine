#pragma once
#ifndef __AUTOMATION_VFX_PREVIEW_SERVICE_H__
#define __AUTOMATION_VFX_PREVIEW_SERVICE_H__

#include "Automation/AutomationRegistry.h"
#include "Framework/Common/NonCopyable.h"

#include <memory>

namespace Ailu::Editor
{
    struct VfxPreviewStatus;
    class AutomationVfxPreviewService final : public NonCopyable
    {
    public:
        AutomationVfxPreviewService();
        ~AutomationVfxPreviewService();

        void Register(EditorAutomationRegistry &registry);
        void Tick();
        void BeforeRender();
        void Shutdown();
        AutomationResult InspectRuntime(EditorAutomationContext &context, const AutomationObject &arguments);

    private:
        struct PreviewSession;
        struct CaptureJob;
        enum class CaptureState : u8
        {
            kSeeking,
            kCapturing,
            kCompleted,
            kFailed,
            kCancelled
        };
        struct State;
        std::unique_ptr<State> _state;

        AutomationResult HandlePreview(const AutomationObject &arguments);
        AutomationResult HandleCapture(const AutomationObject &arguments);
        AutomationResult HandleCaptureStatus(const AutomationObject &arguments) const;
        AutomationResult HandleCaptureRead(const AutomationObject &arguments) const;
        AutomationResult HandleCaptureCancel(const AutomationObject &arguments);
        AutomationResult HandleSample(const AutomationObject &arguments) const;
        void BeginFrameCapture(CaptureJob &job, const VfxPreviewStatus &status);
        void SubmitFrameRender(CaptureJob &job);
        void CancelCapturesForSession(u64 session_id, StringView reason);
        void FailCapture(CaptureJob &job, String code, String message, bool cancel_image_capture);
        void PruneCaptures();
        AutomationValue BuildPreviewStatus(const PreviewSession &session) const;
        AutomationValue BuildCaptureStatus(const CaptureJob &job) const;
        bool RefreshSessionRevision(PreviewSession &session) const;
    };
} // namespace Ailu::Editor

#endif // __AUTOMATION_VFX_PREVIEW_SERVICE_H__
