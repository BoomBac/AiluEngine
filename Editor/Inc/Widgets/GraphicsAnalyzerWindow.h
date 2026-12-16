#pragma once

#include "Dock/DockWindow.h"
#include "Widgets/GraphicsAnalyzerModel.h"
#include "Render/FrameDebugger/CapturedTextureImage.h"
#include "generated/GraphicsAnalyzerWindow.gen.h"

namespace Ailu
{
namespace UI
{
    class UIElement;
    class Border;
    class Button;
    class Dropdown;
    class Text;
    class UITableElement;
    class InputBlock;
    class VerticalBox;
}
}

namespace Ailu
{
namespace Editor
{
    class FrameDebuggerPanel;
    class RenderGraphTexturePanel;
    class RenderGraphCanvas;
    class ResourceLifetimePanel;

    ACLASS()
    class GraphicsAnalyzerWindow : public DockWindow
    {
        GENERATED_BODY()
    public:
        GraphicsAnalyzerWindow();
        ~GraphicsAnalyzerWindow() override;
        void Update(f32 dt) override;
        void TickBackground(f32 dt) override;
        String GetDockPersistenceId() const override { return "Ailu.GraphicsAnalyzerWindow"; }

    private:
        class PassTableSource;
        class AccessTableSource;
        void BuildUI();
        void RequestCapture();
        void RequestPixelCapture(u32 x, u32 y);
        void Synchronize();
        void SetResourceMode(bool resources);
        void RefreshCaptureStatus();
        void StageSelectedTexture();
        void RefreshCaptureConfiguration();

        GraphicsAnalyzerModel _model;
        Scope<FrameDebuggerPanel> _events;
        Scope<RenderGraphTexturePanel> _resources;
        Scope<PassTableSource> _pass_source;
        Scope<AccessTableSource> _access_source;
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        UI::Button *_capture_button = nullptr;
        UI::Button *_cancel_capture_button = nullptr;
        UI::Dropdown *_capture_mode_dropdown = nullptr;
        UI::Dropdown *_capture_budget_dropdown = nullptr;
        UI::Dropdown *_capture_range_dropdown = nullptr;
        UI::Dropdown *_capture_selection_dropdown = nullptr;
        UI::Button *_stage_texture_button = nullptr;
        UI::Button *_clear_staged_button = nullptr;
        UI::Text *_capture_configuration_status = nullptr;
        Vector<Render::FrameDebugger::CapturedTextureSelection> _staged_textures;
        Vector<String> _staged_labels;
        String _capture_configuration_message;
        UI::Dropdown *_source_dropdown = nullptr;
        UI::Dropdown *_graph_dropdown = nullptr;
        UI::Dropdown *_content_dropdown = nullptr;
        UI::Text *_status = nullptr;
        UI::Text *_selection_status = nullptr;
        UI::UITableElement *_pass_table = nullptr;
        UI::UITableElement *_access_table = nullptr;
        UI::Border *_events_host = nullptr;
        UI::Border *_resources_host = nullptr;
        UI::VerticalBox *_graph_host = nullptr;
        RenderGraphCanvas *_canvas = nullptr;
        ResourceLifetimePanel *_lifetime_panel = nullptr;
        UI::UIElement *_analysis_host = nullptr;
        bool _lifetime_mode = false;
        UI::InputBlock *_pass_search = nullptr;
        UI::InputBlock *_resource_search = nullptr;
        UI::Dropdown *_type_filter = nullptr;
        bool _graph_mode = true;
        Vector<u64> _graph_ids;
        Vector<String> _graph_labels;
        bool _resource_mode = false;
        bool _synchronizing = false;
        bool _pixel_capture_pending = false;
        bool _pixel_pick_pending = false;
        u32 _pixel_pick_x = 0u;
        u32 _pixel_pick_y = 0u;
        Render::FrameDebugger::CapturedTextureIdentity _pixel_pick_identity;
        u32 _pixel_capture_revision = 0u;
        u64 _observed_revision = ~u64(0u);
    };
}
}
