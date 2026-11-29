#pragma once

#include "Render/FrameDebugger/FrameCapture.h"
#include "Render/ImageCapture/ImageCaptureTypes.h"
#include <functional>

namespace Ailu::Render
{
    struct RenderGraphCaptureSelector;
}

namespace Ailu::UI
{
    class Border;
    class Button;
    class ScrollView;
    class Text;
    class TreeView;
    class UITableElement;
    class UITheme;
    class VerticalBox;
}// namespace Ailu::UI

namespace Ailu::Editor
{
    // A native UI subtree. External mode receives immutable captures and delegates requests to its host.
    class FrameDebuggerPanel final
    {
    public:
        explicit FrameDebuggerPanel(bool standalone = true);
        ~FrameDebuggerPanel();
        FrameDebuggerPanel(const FrameDebuggerPanel &) = delete;
        FrameDebuggerPanel &operator=(const FrameDebuggerPanel &) = delete;

        Ref<UI::Border> Root() const { return _root; }
        void Update(f32 dt);
        void SetCapture(Ref<const Render::FrameDebugger::FrameCapture> capture);
        void SetGraphFilter(u64 view_id, u64 execution_id);
        // Programmatic selection does not invoke the host callback.
        void SelectEvent(u32 event_id);
        void SetSelectionCallback(std::function<void(u32)> callback) { _selection_callback = std::move(callback); }
        void SetCaptureRequestCallback(std::function<void()> callback) { _capture_request_callback = std::move(callback); }

    private:
        void BuildUI();
        void BindTreeEvents();
        void OnCaptureClicked();
        void RefreshCapture();
        void RefreshEventTree();
        void RefreshSelectedEventDetails(u32 event_id);
        void RefreshBindingCacheDetails(u32 binding_range_begin, u16 binding_count);
        void ClearBindingCacheDetails();
        void AddDiagnosticText(const String &text, Color color);
        void SetActiveTab(u32 tab_index);
        void SetEventFilter(u32 filter);
        void ApplyTheme();
        void CancelImageCapture();
        bool ResolveImageCaptureSelector(u32 event_id, u32 input_index, Render::RenderGraphCaptureSelector &selector, String &reason) const;
        void StartImageCapture(u32 event_id, u32 input_index);

        class EventTreeDataSource;
        class BindingCacheTableDataSource;
        class BindingInvalidationTableDataSource;
        Ref<UI::Border> _root;
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        Scope<EventTreeDataSource> _data_source;
        Scope<BindingCacheTableDataSource> _binding_table_source;
        Scope<BindingInvalidationTableDataSource> _invalidation_table_source;
        Ref<const Render::FrameDebugger::FrameCapture> _capture;
        std::function<void(u32)> _selection_callback;
        std::function<void()> _capture_request_callback;
        bool _standalone = true;
        u64 _view_id = 0u;
        u64 _execution_id = 0u;
        const UI::UITheme *_theme = nullptr;
        u64 _theme_revision = 0u;
        Render::FrameDebugger::EFrameCaptureState _observed_state = Render::FrameDebugger::EFrameCaptureState::kIdle;
        UI::Button *_capture_button = nullptr;
        UI::Text *_status_text = nullptr;
        UI::Text *_image_capture_status_text = nullptr;
        UI::Text *_summary_text = nullptr;
        UI::Text *_tree_title = nullptr;
        UI::Text *_event_title = nullptr;
        UI::TreeView *_event_tree = nullptr;
        UI::ScrollView *_detail_scroll = nullptr;
        UI::VerticalBox *_detail_content = nullptr;
        UI::ScrollView *_binding_scroll = nullptr;
        UI::VerticalBox *_binding_content = nullptr;
        UI::VerticalBox *_diagnostic_content = nullptr;
        UI::UITableElement *_binding_table = nullptr;
        UI::UITableElement *_invalidation_table = nullptr;
        Vector<UI::Button *> _tab_buttons;
        Vector<UI::Border *> _tab_frames;
        Vector<UI::Button *> _filter_buttons;
        u32 _active_tab = 0u;
        u32 _event_filter = 0u;
        u32 _selected_event_id = ~0u;
        Render::ImageCaptureSessionId _image_capture_session_id = 0u;
    };
}// namespace Ailu::Editor
