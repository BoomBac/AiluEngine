#pragma once

#include "UI/Container.h"
#include "Widgets/GraphicsAnalyzerModel.h"
#include "Widgets/ResourceLifetimeModel.h"
#include <functional>

namespace Ailu::UI { class Text; class InputBlock; class Dropdown; class CheckBox; class UITableElement; }

namespace Ailu::Editor
{
    // Owns immutable diagnostic values only; selection is routed through GraphicsAnalyzerModel by the window.
    class ResourceLifetimePanel final : public UI::VerticalBox
    {
    public:
        ResourceLifetimePanel();
        ~ResourceLifetimePanel() override;
        void SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot);
        void SetSelection(const FrameAnalysisSelection &selection);
        void SetSelectionCallback(std::function<void(u32, u32, bool, Render::RDG::RGHandle)> callback) { _on_selected = std::move(callback); }

    private:
        class Timeline;
        class AccessSource;
        void ApplyFilter();
        void RefreshDetails();
        void RefreshStatus();
        void Select(u32 pass, u32 access, bool output, Render::RDG::RGHandle handle);
        ResourceLifetimeModel _model;
        Ref<const Render::RDG::RenderGraphDebugSnapshot> _snapshot;
        FrameAnalysisSelection _selection;
        Scope<AccessSource> _access_source;
        Timeline *_timeline = nullptr;
        UI::InputBlock *_search = nullptr;
        UI::Dropdown *_type = nullptr;
        UI::Dropdown *_group = nullptr;
        UI::Dropdown *_sort = nullptr;
        UI::CheckBox *_live = nullptr;
        UI::Text *_metrics = nullptr;
        UI::Text *_inspector = nullptr;
        UI::Text *_status = nullptr;
        UI::UITableElement *_access_table = nullptr;
        bool _refreshing = false;
        std::function<void(u32, u32, bool, Render::RDG::RGHandle)> _on_selected;
    };
}
