#pragma once
#include "Automation/AutomationTypes.h"
#include "Common/CameraControllers.h"
#include "Editors/AssetEditor.h"
#include "Vfx/VfxPreview.h"
#include <unordered_set>
namespace Ailu::UI
{
    class UIElement;
    class VerticalBox;
    class Image;
    class Text;
}// namespace Ailu::UI
namespace Ailu::Editor
{
    class VfxEditorTimeline;
    struct VfxEditorRenderState;
    class VfxAssetEditor final : public AssetEditor
    {
    public:
        VfxAssetEditor();
        ~VfxAssetEditor() override;
        bool ApplyDraft();
        bool IsDirty() const override;
        bool Save() override;
        bool DiscardChanges() override;
        void CancelDraft();
        bool HasDraft() const { return _draft_dirty; }
        const AutomationValue &GetDraft() const { return _draft; }
        bool SetDraftValue(StringView path, AutomationValue value);
        VfxPreviewStatus PreviewStatus() const;

    protected:
        bool OnOpen() override;
        void OnClose() override;
        void OnUpdate(f32 dt) override;
        void OnAssetReloaded() override;
        void OnBeforeSave() override;

    private:
#if defined(AILU_ENABLE_EDITOR_TEST_HARNESSES) && AILU_ENABLE_EDITOR_TEST_HARNESSES
        friend struct VfxEditorLifecycleProbe;
#endif
        void ReadCurrent();
        void BuildPanels();
        void BuildPreviewParameters();
        void BuildPreviewEvents();
        void QueuePreviewControl(String action, Guid event_id = Guid::EmptyGuid(), f64 time = 0.0);
        void QueuePreviewParameter(Guid parameter_id, String value_json);
        void BuildField(UI::UIElement *parent, const String &label, const String &path, const AutomationValue &value);
        void RebindPreview();
        void CreatePreview();
        void UpdatePreview(f32 dt);
        void UpdateCamera();
        void StartCapture();
        void CancelCapture();
        void SubmitPreview();
        void EditEmitters(StringView action);
        void SetError(String message);
        UI::VerticalBox *_emitters = nullptr;
        UI::VerticalBox *_modules = nullptr;
        UI::Image *_image = nullptr;
        VfxEditorTimeline *_timeline = nullptr;
        UI::Text *_status = nullptr;
        UI::Text *_message = nullptr;
        AutomationValue _draft;
        AutomationValue _schema;
        Guid _selected = Guid::EmptyGuid();
        u64 _revision = 0u;
        u64 _snapshot_revision = 0u;
        bool _draft_dirty = false;
        bool _conflict = false;
        bool _rebuild = false;
        bool _playing = false;
        bool _loop_preview = false;
        bool _camera_dirty = false;
        bool _rebind_pending = false;
        String _error;
        String _clipboard;
        String _capture_directory;
        u64 _capture_id = 0u;
        u32 _capture_age = 0u;
        std::shared_ptr<VfxEditorRenderState> _render_state;
        std::unordered_set<String> _invalid_inputs;
        Ref<VfxPreview> _preview;
        VfxPreviewSettings _settings;
        Vector<VfxPreviewParameterOverride> _parameter_requests;
        struct PreviewControlRequest
        {
            String _action;
            Guid _event_id = Guid::EmptyGuid();
            f64 _time = 0.0;
            u32 _parameter_index = ~0u;
        };
        Vector<PreviewControlRequest> _control_requests;
        OrbitCameraController _orbit;
        u32 _settle_frames = 0u;
        u64 _last_preview_frame = ~u64(0);
        u64 _theme_revision = 0u;
        std::shared_ptr<u8> _lifetime = std::make_shared<u8>(0u);
    };
}// namespace Ailu::Editor
