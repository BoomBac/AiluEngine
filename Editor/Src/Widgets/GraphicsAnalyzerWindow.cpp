#include "Widgets/GraphicsAnalyzerWindow.h"
#include "Widgets/FrameDebuggerPanel.h"
#include "Widgets/RenderGraphTexturePanel.h"
#include "Widgets/GraphicsAnalyzerPreviewState.h"
#include "Widgets/RenderGraphCanvas.h"
#include "Widgets/ResourceLifetimePanel.h"
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/Widget.h"
#include <algorithm>
#include <format>

namespace Ailu::Editor
{
    using namespace UI;
    using namespace Render::RDG;

    class GraphicsAnalyzerWindow::PassTableSource final : public TableDataSource
    {
    public:
        Ref<const RenderGraphDebugSnapshot> _graph;
        i32 GetRowCount() const override { return _graph ? static_cast<i32>(_graph->_passes.size()) : 0; }
        String GetCellText(i32 row, i32 column) const override
        {
            if (!_graph || row < 0 || row >= GetRowCount())
                return {};
            const auto &pass = _graph->_passes[row];
            if (column == 0)
                return std::format("#{} {}", pass._record_index, pass._name);
            if (pass._is_debugger_internal)
                return "Internal";
            const char *types[] = {"Graphics", "Compute", "Async", "Copy", "Ray tracing"};
            const auto type = static_cast<u32>(pass._type);
            return type < 5u ? types[type] : "Unknown";
        }
    };

    class GraphicsAnalyzerWindow::AccessTableSource final : public TableDataSource
    {
    public:
        Vector<RenderGraphPassAccessSnapshot> _accesses;
        i32 GetRowCount() const override { return static_cast<i32>(_accesses.size()); }
        String GetCellText(i32 row, i32 column) const override
        {
            if (row < 0 || row >= GetRowCount())
                return {};
            const auto &access = _accesses[row];
            switch (column)
            {
            case 0: return access._resource_name;
            case 1: return std::format("R{} v{}", access._handle._id, access._handle._version);
            case 2: return access._is_output ? "After" : "Before";
            default: return access._is_texture ? "Texture" : "Buffer";
            }
        }
    };

    namespace
    {
        void AddColumn(UITableElement *table, const char *name, f32 width, bool stretch = false)
        {
            TableColumn column;
            column._name = name;
            column._width = width;
            column._stretch = stretch;
            column._sortable = false;
            table->AddColumn(column);
        }

        Text *Section(VerticalBox *parent, const char *caption)
        {
            auto *text = parent->AddChild<Text>(caption);
            text->SetFontRole(EUIFontRole::kMonospace);
            text->FontSize(10.0f);
            text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 24.0f});
            return text;
        }
    }

    GraphicsAnalyzerWindow::GraphicsAnalyzerWindow() : DockWindow("Graphics Analyzer", {1280.0f, 820.0f})
    {
        _events = MakeScope<FrameDebuggerPanel>(false);
        _resources = MakeScope<RenderGraphTexturePanel>(GetGraphicsAnalyzerPreviewState(), false);
        _pass_source = MakeScope<PassTableSource>();
        _access_source = MakeScope<AccessTableSource>();
        BuildUI();
        const Weak<u8> lifetime = _lifetime;
        _events->SetCaptureRequestCallback([this, lifetime]() { if (!lifetime.expired()) RequestCapture(); });
        _resources->SetPixelCaptureRequestCallback([this, lifetime](u32 x, u32 y) { if (!lifetime.expired()) RequestPixelCapture(x, y); });
        _events->SetSelectionCallback([this, lifetime](u32 event_id)
        {
            if (!lifetime.expired() && !_synchronizing && _model.SelectEvent(event_id))
                Synchronize();
        });
        _resources->SetSelectionCallback([this, lifetime](u32 pass, u32 access, bool output, RGHandle handle)
        {
            if (lifetime.expired() || _synchronizing)
                return;
            const bool selected = pass != ~0u ? _model.SelectAccess(pass, access, output) : _model.SelectResource(handle);
            if (selected)
                Synchronize();
        });
        _resources->SetSubresourceCallback([this, lifetime](u32 mip, u32 slice)
        {
            if (!lifetime.expired() && !_synchronizing)
            {
                _model.SelectSubresource(mip, slice);
                Synchronize();
            }
        });
        Synchronize();
    }

    GraphicsAnalyzerWindow::~GraphicsAnalyzerWindow()
    {
        if (auto *pipeline = Render::RenderPipeline::Instance(); pipeline && pipeline->GetRenderer())
            pipeline->GetRenderer()->SetRenderGraphLifetimeDebugEnabled(false);
        _lifetime.reset();
        _resources->SetActive(false);
        _pass_table->SetDataSource(nullptr);
        _access_table->SetDataSource(nullptr);
        _events.reset();
        _resources.reset();
        _content_root->ClearChildren();
    }

    void GraphicsAnalyzerWindow::BuildUI()
    {
        const Weak<u8> lifetime = _lifetime;
        auto *outer = _content_root->AddChild<VerticalBox>();
        outer->Name("GraphicsAnalyzer.Root");
        outer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        auto *toolbar_scroll = outer->AddChild<ScrollView>();
        toolbar_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 40.0f});
        auto *toolbar = toolbar_scroll->AddChild<HorizontalBox>();
        toolbar->SetPadding(Padding(8.0f, 6.0f, 8.0f, 6.0f));
        _capture_button = toolbar->AddChild<Button>("Capture");
        _capture_button->Name("GraphicsAnalyzer.Capture");
        _capture_button->SetTooltip("Capture the next frame using the selected mode. | "
            "Full frame retains per-pass texture snapshots within the selected budget; metadata mode skips pixels.");
        _capture_button->SetStyleId("Primary");
        _capture_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({88.0f, 26.0f});
        _capture_button->OnMouseClick() += [this, lifetime](UIEvent &) { if (!lifetime.expired()) RequestCapture(); };
        const auto dropdown = [toolbar](const char *name, Vector<String> items, f32 width)
        {
            auto *control = toolbar->AddChild<Dropdown>(items);
            control->Name(name);
            control->SetSelectedIndex(0, false);
            control->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                .Size({width, 26.0f}).Margin(Padding(6.0f, 0.0f, 0.0f, 0.0f));
            return control;
        };
        _source_dropdown = dropdown("GraphicsAnalyzer.Source", {"Captured frame", "Live"}, 160.0f);
        _graph_dropdown = dropdown("GraphicsAnalyzer.Graph", {}, 420.0f);
        _content_dropdown = dropdown("GraphicsAnalyzer.Content", {"Events", "Resources", "Graph", "Resource Lifetime"}, 156.0f);
        _source_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (lifetime.expired() || _synchronizing)
                return;
            _pixel_capture_pending = false;
            _pixel_pick_pending = false;
            _model.SetSource(index == 1 ? EFrameAnalysisSource::kLive : EFrameAnalysisSource::kCaptured);
            if (index == 1)
                SetResourceMode(true);
            Synchronize();
        };
        _graph_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (!lifetime.expired() && !_synchronizing && index >= 0 && index < static_cast<i32>(_graph_ids.size()))
            {
                _model.SelectGraph(_graph_ids[index]);
                Synchronize();
            }
        };
        _content_dropdown->_on_selected_changed += [this, lifetime](i32 index)
        {
            if (!lifetime.expired() && !_synchronizing)
            {
                _graph_mode = index == 2;
                _lifetime_mode = index == 3;
                SetResourceMode(index == 1 || (_graph_mode && _resource_mode));
                Synchronize();
            }
        };
        auto *capture_tools_scroll = outer->AddChild<ScrollView>();
        capture_tools_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 34.0f});
        auto *capture_tools = capture_tools_scroll->AddChild<HorizontalBox>();
        capture_tools->SetPadding(Padding(8.0f, 4.0f, 8.0f, 4.0f));
        const auto capture_dropdown = [capture_tools](const char *name, Vector<String> items, f32 width)
        {
            auto *control = capture_tools->AddChild<Dropdown>(items);
            control->Name(name);
            control->SetSelectedIndex(0, false);
            control->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                .Size({width, 26.0f}).Margin(Padding(0.0f, 0.0f, 6.0f, 0.0f));
            return control;
        };
        _capture_mode_dropdown = capture_dropdown("GraphicsAnalyzer.CaptureMode",
            {"Metadata only", "Selected thumbnails", "Selected pass textures", "Full frame (per pass)"}, 190.0f);
        _capture_mode_dropdown->SetSelectedIndex(3, false);
        _capture_budget_dropdown = capture_dropdown("GraphicsAnalyzer.CaptureBudget", {"512 MiB", "1 GiB", "2 GiB", "4 GiB"}, 92.0f);
        _capture_budget_dropdown->SetSelectedIndex(2, false);
        _capture_budget_dropdown->_on_selected_changed += [this, lifetime](i32)
        {
            if (!lifetime.expired()) RefreshCaptureConfiguration();
        };
        _capture_range_dropdown = capture_dropdown("GraphicsAnalyzer.CaptureRange",
            {"Selected mip / slice", "Remaining mips", "Remaining slices", "Remaining mips / slices"}, 180.0f);
        _stage_texture_button = capture_tools->AddChild<Button>("Add selected access");
        _stage_texture_button->Name("GraphicsAnalyzer.StageTexture");
        _stage_texture_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({132.0f, 26.0f});
        _clear_staged_button = capture_tools->AddChild<Button>("Clear staged");
        _clear_staged_button->Name("GraphicsAnalyzer.ClearStaged");
        _clear_staged_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({94.0f, 26.0f});
        _cancel_capture_button = capture_tools->AddChild<Button>("Cancel capture");
        _cancel_capture_button->Name("GraphicsAnalyzer.CancelCapture");
        _cancel_capture_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({100.0f, 26.0f});
        _cancel_capture_button->OnMouseClick() += [this, lifetime](UIEvent &)
        {
            if (!lifetime.expired())
            {
                _pixel_capture_pending = false;
                _pixel_pick_pending = false;
                Render::FrameDebugger::FrameCaptureService::RequestCancelCapture();
                _capture_configuration_message.clear();
                RefreshCaptureConfiguration();
            }
        };
        _capture_selection_dropdown = capture_dropdown("GraphicsAnalyzer.StagedTextures", {}, 420.0f);
        _capture_selection_dropdown->SetDisplayText("No texture accesses staged");
        _stage_texture_button->OnMouseClick() += [this, lifetime](UIEvent &) { if (!lifetime.expired()) StageSelectedTexture(); };
        _clear_staged_button->OnMouseClick() += [this, lifetime](UIEvent &)
        {
            if (lifetime.expired()) return;
            _staged_textures.clear();
            _capture_configuration_message.clear();
            RefreshCaptureConfiguration();
        };
        _capture_mode_dropdown->_on_selected_changed += [this, lifetime](i32)
        {
            if (!lifetime.expired()) RefreshCaptureConfiguration();
        };
        auto *configuration_scroll = outer->AddChild<ScrollView>();
        configuration_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 24.0f});
        _capture_configuration_status = configuration_scroll->AddChild<Text>();
        _capture_configuration_status->Name("GraphicsAnalyzer.CaptureConfiguration");
        _capture_configuration_status->SetFontRole(EUIFontRole::kMonospace);
        _capture_configuration_status->FontSize(11.0f);
        _capture_configuration_status->SetSelectable(true);
        auto *status_scroll = outer->AddChild<ScrollView>();
        status_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
        _status = status_scroll->AddChild<Text>("No completed capture");
        _status->Name("GraphicsAnalyzer.Status");
        _status->SetFontRole(EUIFontRole::kMonospace);
        _status->FontSize(11.5f);
        _status->SetSelectable(true);

        auto *split = outer->AddChild<SplitView>();
        split->Name("GraphicsAnalyzer.MainSplit");
        split->SetRatio(0.25f);
        split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        auto *navigator = split->AddChild<VerticalBox>();
        navigator->SetPadding(Padding(8.0f));
        Section(navigator, "PASSES");
        _pass_table = navigator->AddChild<UITableElement>();
        _pass_table->Name("GraphicsAnalyzer.Passes");
        _pass_table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        AddColumn(_pass_table, "Pass", 210.0f, true);
        AddColumn(_pass_table, "Type", 82.0f);
        _pass_table->SetDataSource(_pass_source.get());
        Section(navigator, "SELECTED PASS ACCESS");
        _access_table = navigator->AddChild<UITableElement>();
        _access_table->Name("GraphicsAnalyzer.PassAccess");
        _access_table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        AddColumn(_access_table, "Resource", 170.0f, true);
        AddColumn(_access_table, "Handle", 90.0f);
        AddColumn(_access_table, "Boundary", 76.0f);
        AddColumn(_access_table, "Kind", 76.0f);
        _access_table->SetDataSource(_access_source.get());
        for (auto *table : {_pass_table, _access_table})
        {
            table->GetStyleOverride().SetRowHeight(26.0f);
            table->GetStyleOverride().SetFontRole(EUIFontRole::kMonospace);
            table->GetStyleOverride().SetFontSize(11.5f);
        }
        _pass_table->_on_selection_changed += [this, lifetime](i32 row)
        {
            if (!lifetime.expired() && !_synchronizing && _model.Graph() && row >= 0 && row < _pass_source->GetRowCount())
            {
                _model.SelectPass(_model.Graph()->_passes[row]._record_index);
                Synchronize();
            }
        };
        _access_table->_on_selection_changed += [this, lifetime](i32 row)
        {
            if (!lifetime.expired() && !_synchronizing && row >= 0 && row < _access_source->GetRowCount())
            {
                const auto &access = _access_source->_accesses[row];
                _model.SelectAccess(_model.Selection()._pass_record_index, access._access_index, access._is_output);
                SetResourceMode(true);
                Synchronize();
            }
        };
        auto *content = split->AddChild<VerticalBox>();
        _lifetime_panel = content->AddChild<ResourceLifetimePanel>();
        _lifetime_panel->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _lifetime_panel->SetSelectionCallback([this, lifetime](u32 pass, u32 access, bool output, RGHandle handle)
        {
            if (lifetime.expired() || _synchronizing) return;
            if (access != ~0u) _model.SelectAccess(pass, access, output);
            else
            {
                if (pass != ~0u) _model.SelectPass(pass);
                if (handle.IsValid()) _model.SelectResource(handle, false);
            }
            Synchronize();
        });
        auto *main = content->AddChild<SplitView>();
        main->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _analysis_host = main;
        main->Name("GraphicsAnalyzer.GraphDetailSplit");
        main->_is_horizontal = false;
        main->SetRatio(0.65f);
        _graph_host = main->AddChild<VerticalBox>();
        _graph_host->Name("GraphicsAnalyzer.GraphHost");
        auto *graph_tools_scroll = _graph_host->AddChild<ScrollView>();
        graph_tools_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 34.0f});
        auto *graph_tools = graph_tools_scroll->AddChild<HorizontalBox>();
        graph_tools->SetPadding(Padding(8.0f, 4.0f, 8.0f, 4.0f));
        auto *fit = graph_tools->AddChild<Button>("Fit");
        fit->Name("GraphicsAnalyzer.GraphFit");
        fit->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({44.0f, 26.0f});
        const auto search = [graph_tools](const char *name, const char *placeholder)
        {
            auto *input = graph_tools->AddChild<InputBlock>();
            input->Name(name);
            input->SetContent({}, false);
            input->SetPlaceholder(placeholder);
            input->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed)
                .Size({160.0f, 24.0f}).Margin(Padding(6.0f, 0.0f, 0.0f, 0.0f));
            return input;
        };
        _pass_search = search("GraphicsAnalyzer.GraphPassSearch", "Search pass");
        _resource_search = search("GraphicsAnalyzer.GraphResourceSearch", "Search resource");
        _type_filter = graph_tools->AddChild<Dropdown>(Vector<String>{"All pass types", "Graphics", "Compute", "Async compute", "Copy", "Ray tracing"});
        _type_filter->Name("GraphicsAnalyzer.GraphType");
        _type_filter->SetSelectedIndex(0, false);
        _type_filter->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({130.0f, 26.0f});
        auto *internal = graph_tools->AddChild<CheckBox>();
        internal->Name("GraphicsAnalyzer.GraphInternal");
        internal->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({26.0f, 26.0f});
        graph_tools->AddChild<Text>("Internal passes")->GetSlotAs<LinearSlot>()
            .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({92.0f, 26.0f});
        _canvas = _graph_host->AddChild<RenderGraphCanvas>();
        _canvas->Name("GraphicsAnalyzer.Canvas");
        _canvas->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        fit->OnMouseClick() += [this, lifetime](UIEvent &) { if (!lifetime.expired()) _canvas->Fit(); };
        const auto filter = [this, lifetime, internal]()
        {
            if (lifetime.expired()) return;
            const auto index = _type_filter->GetSelectedIndex();
            const u32 mask = index <= 0 ? ~0u : (1u << (index - 1));
            _canvas->SetFilter(_pass_search->GetContent(), _resource_search->GetContent(), mask, internal->IsChecked());
        };
        _pass_search->_on_content_changed += [filter](String) { filter(); };
        _resource_search->_on_content_changed += [filter](String) { filter(); };
        _type_filter->_on_selected_changed += [filter](i32) { filter(); };
        internal->_on_click += [filter](bool) { filter(); };
        _canvas->SetPassSelectionCallback([this, lifetime](u32 record)
        {
            if (!lifetime.expired() && _model.SelectPass(record)) { SetResourceMode(false); Synchronize(); }
        });
        _canvas->SetDependencySelectionCallback([this, lifetime](u32 dependency)
        {
            if (!lifetime.expired() && _model.SelectDependency(dependency)) { SetResourceMode(true); Synchronize(); }
        });
        auto *details = main->AddChild<VerticalBox>();
        _events_host = details->AddChild<Border>();
        _events_host->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _events_host->AddChild(_events->Root());
        _events->Root()->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _resources_host = details->AddChild<Border>();
        _resources_host->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _resources_host->AddChild(_resources->Root());
        _resources->Root()->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        auto *footer_scroll = outer->AddChild<ScrollView>();
        footer_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f});
        _selection_status = footer_scroll->AddChild<Text>("Select a pass, event or resource access");
        _selection_status->Name("GraphicsAnalyzer.Selection");
        _selection_status->SetFontRole(EUIFontRole::kMonospace);
        _selection_status->FontSize(11.5f);
        _selection_status->SetSelectable(true);
        SetResourceMode(false);
        RefreshCaptureConfiguration();
        _content_widget->SetUpdateMode(EWidgetUpdateMode::kOnDemand);
        _content_widget->SetTextureCacheMode(EWidgetTextureCacheMode::kGeometry);
    }

    void GraphicsAnalyzerWindow::SetResourceMode(bool resources)
    {
        _resource_mode = resources || _model.Source() == EFrameAnalysisSource::kLive;
        _graph_host->SetVisibility(_graph_mode ? EVisibility::kVisible : EVisibility::kCollapsed);
        _events_host->SetVisibility(_resource_mode ? EVisibility::kCollapsed : EVisibility::kVisible);
        _resources_host->SetVisibility(_resource_mode ? EVisibility::kVisible : EVisibility::kCollapsed);
        _analysis_host->SetVisibility(_lifetime_mode ? EVisibility::kCollapsed : EVisibility::kVisible);
        _lifetime_panel->SetVisibility(_lifetime_mode ? EVisibility::kVisible : EVisibility::kCollapsed);
        _content_dropdown->SetSelectedIndex(_lifetime_mode ? 3 : _graph_mode ? 2 : _resource_mode ? 1 : 0, false);
        _resources->SetActive(!_lifetime_mode && _resource_mode && _content_widget->_visibility == EVisibility::kVisible);
    }

    void GraphicsAnalyzerWindow::RequestCapture()
    {
#if AILU_ENABLE_FRAME_DEBUGGER
        _pixel_capture_pending = false;
        _pixel_pick_pending = false;
        Render::FrameDebugger::FrameCaptureOptions options;
        options._output_mode = static_cast<Render::FrameDebugger::EFrameCaptureOutputMode>(_capture_mode_dropdown->GetSelectedIndex());
        if (options._output_mode == Render::FrameDebugger::EFrameCaptureOutputMode::kFullFrame)
        {
            options._readback_budget = options._cpu_image_budget = (512ull * 1024ull * 1024ull) << _capture_budget_dropdown->GetSelectedIndex();
            options._gpu_preview_budget = 256ull * 1024ull * 1024ull;
        }
        else if (options._output_mode != Render::FrameDebugger::EFrameCaptureOutputMode::kMetadataOnly)
        {
            if (_staged_textures.empty())
            {
                _capture_configuration_message = "Add an explicit texture access before capturing pixels";
                RefreshCaptureConfiguration();
                return;
            }
            options._texture_selections = _staged_textures;
        }
        _model.SetSource(EFrameAnalysisSource::kCaptured);
        _source_dropdown->SetSelectedIndex(0, false);
        Render::FrameDebugger::FrameCaptureService::RequestCapture(options);
        Synchronize();
        RefreshCaptureStatus();
#endif
    }

    void GraphicsAnalyzerWindow::RequestPixelCapture(u32 x, u32 y)
    {
#if AILU_ENABLE_FRAME_DEBUGGER
        using namespace Render::FrameDebugger;
        const auto state = FrameCaptureService::State();
        const auto graph = _model.Graph();
        const auto &selection = _model.Selection();
        const auto *pass = _model.Pass(selection._pass_record_index);
        if (_pixel_capture_pending || state == EFrameCaptureState::kArmed || state == EFrameCaptureState::kCapturing ||
            state == EFrameCaptureState::kFinalizing || _model.Source() != EFrameAnalysisSource::kLive || !graph || !pass)
            return;
        const auto found = std::find_if(pass->_accesses.begin(), pass->_accesses.end(), [&selection](const auto &access)
        {
            return access._access_index == selection._access_index && access._is_output == selection._is_output && access._is_texture;
        });
        if (found == pass->_accesses.end())
            return;
        CapturedTextureSelection texture;
        texture._view_id = graph->_view_id;
        for (const auto &entry : _model.Graphs())
        {
            if (entry == graph) break;
            if (entry->_view_id == graph->_view_id) ++texture._execution_ordinal;
        }
        texture._pass_record_index = pass->_record_index;
        texture._access_index = found->_access_index;
        texture._is_output = found->_is_output;
        texture._mip_level = selection._mip_level;
        texture._array_slice = selection._array_slice;
        texture._expected_pass_name = pass->_name;
        texture._expected_resource_name = found->_resource_name;
        FrameCaptureOptions options;
        options._output_mode = EFrameCaptureOutputMode::kFullOutputHistory;
        options._texture_selections.push_back(std::move(texture));
        _pixel_capture_revision = FrameCaptureService::LatestCaptureRevision();
        _pixel_capture_pending = true;
        _pixel_pick_pending = false;
        _pixel_pick_x = x;
        _pixel_pick_y = y;
        _capture_configuration_message = "Capturing the next frame for this pixel; switches to its retained values when ready";
        FrameCaptureService::RequestCapture(options);
        RefreshCaptureConfiguration();
        RefreshCaptureStatus();
#endif
    }

    void GraphicsAnalyzerWindow::StageSelectedTexture()
    {
        const auto graph = _model.Graph();
        const auto &selection = _model.Selection();
        const auto *pass = _model.Pass(selection._pass_record_index);
        const auto reject = [this](const char *reason)
        {
            _capture_configuration_message = reason;
            RefreshCaptureConfiguration();
        };
        if (!graph || !pass || selection._access_index == ~0u)
            return reject("Select an explicit texture Before / After access first");
        const auto found = std::find_if(pass->_accesses.begin(), pass->_accesses.end(), [&selection](const auto &access)
        {
            return access._access_index == selection._access_index && access._is_output == selection._is_output;
        });
        if (found == pass->_accesses.end() || !found->_is_texture)
            return reject("Only declared texture accesses can be staged for pixel capture");
        const auto texture = std::find_if(graph->_textures.begin(), graph->_textures.end(), [&selection](const auto &entry)
        {
            return entry._handle._id == selection._resource_handle._id;
        });
        if (texture == graph->_textures.end() || !texture->_has_physical_desc)
            return reject("Texture physical description is unavailable");
        const auto &desc = texture->_physical_desc;
        const auto &access = found->_access;
        const u32 mip_begin = access._all_sub_resources ? 0u : access._mip_level;
        const u32 slice_begin = access._all_sub_resources ? 0u : access._array_slice;
        const u64 mip_end = access._all_sub_resources ? desc._mip_levels :
            std::min<u64>(desc._mip_levels, static_cast<u64>(mip_begin) + access._mip_count);
        const u64 slice_end = access._all_sub_resources ? desc._array_layers :
            std::min<u64>(desc._array_layers, static_cast<u64>(slice_begin) + access._array_slice_count);
        if (selection._mip_level < mip_begin || selection._mip_level >= mip_end ||
            selection._array_slice < slice_begin || selection._array_slice >= slice_end)
            return reject("Selected mip / slice is outside this declared access range");
        Render::FrameDebugger::CapturedTextureSelection staged;
        staged._view_id = graph->_view_id;
        for (const auto &entry : _model.Graphs())
        {
            if (entry == graph) break;
            if (entry->_view_id == graph->_view_id) ++staged._execution_ordinal;
        }
        staged._pass_record_index = pass->_record_index;
        staged._access_index = found->_access_index;
        staged._is_output = found->_is_output;
        staged._mip_level = selection._mip_level;
        staged._array_slice = selection._array_slice;
        staged._expected_pass_name = pass->_name;
        staged._expected_resource_name = found->_resource_name;
        const auto range = _capture_range_dropdown->GetSelectedIndex();
        staged._mip_count = range == 1 || range == 3 ? static_cast<u32>(mip_end - staged._mip_level) : 1u;
        staged._array_slice_count = range == 2 || range == 3 ? static_cast<u32>(slice_end - staged._array_slice) : 1u;
        u64 image_count = static_cast<u64>(staged._mip_count) * staged._array_slice_count;
        for (const auto &entry : _staged_textures)
        {
            if (entry._view_id == staged._view_id && entry._execution_ordinal == staged._execution_ordinal &&
                entry._pass_record_index == staged._pass_record_index && entry._access_index == staged._access_index &&
                entry._is_output == staged._is_output && entry._mip_level == staged._mip_level && entry._mip_count == staged._mip_count &&
                entry._array_slice == staged._array_slice && entry._array_slice_count == staged._array_slice_count)
                return reject("This exact access range is already staged");
            image_count += static_cast<u64>(entry._mip_count) * entry._array_slice_count;
        }
        if (_staged_textures.size() >= Render::FrameDebugger::kMaxCapturedTextureSelections ||
            image_count > Render::FrameDebugger::kMaxCapturedTextureImages)
            return reject("Selection limit: 16 accesses / 64 mip-slice images");
        _staged_textures.push_back(std::move(staged));
        _capture_configuration_message = "Staged selections are copied and fixed when Capture is requested";
        RefreshCaptureConfiguration();
    }

    void GraphicsAnalyzerWindow::RefreshCaptureConfiguration()
    {
        if (_capture_configuration_status == nullptr) return;
        Vector<String> labels;
        u64 image_count = 0u;
        for (const auto &entry : _staged_textures)
        {
            image_count += static_cast<u64>(entry._mip_count) * entry._array_slice_count;
            labels.push_back(std::format("V{:x} run{} | #{} {} {} | {} [access {}] | M{}+{} S{}+{}", entry._view_id, entry._execution_ordinal,
                entry._pass_record_index, entry._expected_pass_name, entry._is_output ? "After" : "Before", entry._expected_resource_name,
                entry._access_index, entry._mip_level, entry._mip_count, entry._array_slice, entry._array_slice_count));
        }
        if (labels != _staged_labels)
        {
            _staged_labels = labels;
            _capture_selection_dropdown->SetItems(labels);
            if (!labels.empty()) _capture_selection_dropdown->SetSelectedIndex(static_cast<i32>(labels.size() - 1u), false);
        }
        if (labels.empty()) _capture_selection_dropdown->SetDisplayText("No texture accesses staged");
        const auto mode = _capture_mode_dropdown->GetSelectedIndex();
        const bool metadata_only = mode == 0;
        const bool full_frame = mode == 3;
        const auto staged_visibility = mode == 1 || mode == 2 ? EVisibility::kVisible : EVisibility::kCollapsed;
        _capture_range_dropdown->SetVisibility(staged_visibility);
        _stage_texture_button->SetVisibility(staged_visibility);
        _clear_staged_button->SetVisibility(staged_visibility);
        _capture_selection_dropdown->SetVisibility(staged_visibility);
        _capture_budget_dropdown->SetVisibility(full_frame ? EVisibility::kVisible : EVisibility::kCollapsed);
        const String hint = !_capture_configuration_message.empty() ? _capture_configuration_message :
            metadata_only ? "Metadata only does not capture staged pixels" :
            _staged_textures.empty() ? "Select a texture access and Add selected access" : String();
        if (full_frame)
            _capture_configuration_status->SetText(std::format("Single frame, per-pass texture snapshots, all mips / layers | Readback + CPU: {} each | "
                "Hover to inspect; click to lock | Unsupported / over-budget results are marked partial{}{}",
                std::format("{} MiB", 512u << _capture_budget_dropdown->GetSelectedIndex()),
                _capture_configuration_message.empty() ? "" : " | ", _capture_configuration_message));
        else
            _capture_configuration_status->SetText(std::format("Staged {} accesses / {} images | GPU preview payload 64 MiB | Readback 128 MiB | CPU 128 MiB{}{}",
                _staged_textures.size(), image_count, hint.empty() ? "" : " | ", hint));
        RefreshCaptureStatus();
    }

    void GraphicsAnalyzerWindow::RefreshCaptureStatus()
    {
        using namespace Render::FrameDebugger;
        const auto state = FrameCaptureService::State();
        const bool busy = _pixel_capture_pending || state == EFrameCaptureState::kArmed ||
            state == EFrameCaptureState::kCapturing || state == EFrameCaptureState::kFinalizing;
        const auto mode = _capture_mode_dropdown->GetSelectedIndex();
        const bool selections_ready = mode == 0 || mode == 3 || !_staged_textures.empty();
        _capture_button->SetInteractiveEnabled(!busy && selections_ready && AILU_ENABLE_FRAME_DEBUGGER);
        _capture_mode_dropdown->SetInteractiveEnabled(!busy);
        _capture_budget_dropdown->SetInteractiveEnabled(!busy);
        _capture_range_dropdown->SetInteractiveEnabled(!busy);
        _stage_texture_button->SetInteractiveEnabled(!busy && _model.Selection()._access_index != ~0u);
        _clear_staged_button->SetInteractiveEnabled(!busy && !_staged_textures.empty());
        const auto &selection = _model.Selection();
        const char *state_names[] = {"Idle", "Armed", "Capturing", "Finalizing", "Ready"};
        const auto state_index = static_cast<u32>(state);
        const String frame = _model.Graph() || _model.Capture() ? std::to_string(selection._frame_index) : String("—");
        const String view = _model.Graph() ? std::format("V{:016x} G{}", selection._view_id, selection._graph_execution_id)
                                          : _model.Capture() ? String("All frame events") : String("No graph source");
        String text = std::format("{} | {} | Frame {} | {}",
            state_index < 5u ? state_names[state_index] : "Unknown", _model.Source() == EFrameAnalysisSource::kLive ? "Live" : "Captured frame",
            frame, view);
        if (_model.Source() == EFrameAnalysisSource::kCaptured)
        {
            if (const auto capture = _model.Capture())
            {
                text += std::format(" | Capture {}{}", selection._capture_revision, capture->Statistics()._is_truncated ? " (truncated)" : "");
                u32 ready = 0u, pending = 0u, unavailable = 0u;
                String failure;
                for (const auto &slot : capture->CapturedImages())
                {
                    const auto image = slot->Snapshot();
                    if (image._status == ECapturedTextureStatus::kReady) ++ready;
                    else if (image._status == ECapturedTextureStatus::kPending) ++pending;
                    else
                    {
                        ++unavailable;
                        if (failure.empty()) failure = image._message;
                    }
                }
                if (capture->Options()._output_mode != EFrameCaptureOutputMode::kMetadataOnly)
                {
                    text += std::format(" | Images {} ready / {} pending / {} unavailable{}{}", ready, pending, unavailable,
                        failure.empty() ? "" : " | ", failure);
                    const auto &image_stats = capture->ImageStatistics();
                    if (image_stats._is_partial || unavailable != 0u)
                    {
                        text += " | Partial pass snapshots";
                        if (image_stats._rejected_selection_count != 0u)
                            text += std::format(" ({} access ranges omitted)", image_stats._rejected_selection_count);
                    }
                }
                _cancel_capture_button->SetInteractiveEnabled(busy || pending != 0u);
            }
            else
            {
                text += " | No completed capture";
                _cancel_capture_button->SetInteractiveEnabled(busy);
            }
        }
        else
            _cancel_capture_button->SetInteractiveEnabled(busy);
        if (const auto graph = _model.Graph(); graph && graph->_execution_status != "Executed")
            text += " | " + graph->_execution_status;
        _status->SetText(text);
    }

    void GraphicsAnalyzerWindow::Synchronize()
    {
        if (_synchronizing)
            return;
        _synchronizing = true;
        const auto graph = _model.Graph();
        const auto &selection = _model.Selection();
        // Live/truncated snapshots cannot prove a complete compiled DAG; never guess missing edges.
        const bool live = _model.Source() == EFrameAnalysisSource::kLive;
        const bool truncated = !live && _model.Capture() && _model.Capture()->Statistics()._is_truncated;
        _canvas->SetEmptyMessage(live ? "Live metadata omits dependencies. Capture a frame to inspect the complete DAG."
            : truncated ? "Capture was truncated. Capture again with sufficient metadata budget to inspect the complete DAG."
                        : "Capture a frame and select a View / Graph execution to inspect dependencies.");
        _canvas->SetSnapshot(!live && !truncated ? graph : nullptr);
        _canvas->SetSelection(selection);
        _lifetime_panel->SetSnapshot(_lifetime_mode && !truncated ? graph : nullptr);
        if (_lifetime_mode) _lifetime_panel->SetSelection(selection);
        _graph_ids.clear();
        Vector<String> labels;
        if (_model.Source() == EFrameAnalysisSource::kCaptured)
        {
            _graph_ids.push_back(0u);
            labels.push_back("All frame events");
        }
        i32 selected_index = 0;
        for (const auto &entry : _model.Graphs())
        {
            if (graph == entry)
                selected_index = static_cast<i32>(_graph_ids.size());
            _graph_ids.push_back(entry->_execution_id);
            labels.push_back(_model.Source() == EFrameAnalysisSource::kLive
                ? std::format("{} | V{:x}", entry->_camera_name, entry->_view_id)
                : std::format("{} | V{:x} | G{}", entry->_camera_name, entry->_view_id, entry->_execution_id));
        }
        if (labels != _graph_labels)
        {
            _graph_labels = labels;
            _graph_dropdown->SetItems(labels);
        }
        _graph_dropdown->SetSelectedIndex(selected_index, false);
        if (labels.empty())
            _graph_dropdown->SetDisplayText("No graph source");
        _events->SetCapture(_model.Source() == EFrameAnalysisSource::kCaptured ? _model.Capture() : nullptr);
        _events->SetGraphFilter(selection._view_id, selection._graph_execution_id);
        _events->SelectEvent(selection._event_id);
        _resources->SetSnapshot(graph, _model.Source() == EFrameAnalysisSource::kCaptured);
        _resources->SetCapturedImages(_model.Source() == EFrameAnalysisSource::kCaptured ? _model.Capture() : nullptr);
        if (selection._access_index != ~0u)
        {
            _resources->SelectAccess(selection._pass_record_index, selection._access_index, selection._is_output);
            _resources->SelectSubresource(selection._mip_level, selection._array_slice);
        }
        else
            _resources->SelectResource(selection._resource_handle);
        _pass_source->_graph = graph;
        _pass_table->Refresh();
        _pass_table->ClearSelection();
        if (graph)
            for (u32 row = 0u; row < graph->_passes.size(); ++row)
                if (graph->_passes[row]._record_index == selection._pass_record_index)
                    _pass_table->SetSelectedRow(static_cast<i32>(row));
        _access_source->_accesses.clear();
        if (const auto *pass = _model.Pass(selection._pass_record_index))
            _access_source->_accesses = pass->_accesses;
        _access_table->Refresh();
        _access_table->ClearSelection();
        for (u32 row = 0u; row < _access_source->_accesses.size(); ++row)
            if (_access_source->_accesses[row]._access_index == selection._access_index &&
                _access_source->_accesses[row]._is_output == selection._is_output)
                _access_table->SetSelectedRow(static_cast<i32>(row));
        const String resource = selection._resource_handle.IsValid()
            ? std::format("R{} v{}", selection._resource_handle._id, selection._resource_handle._version) : String("—");
        _selection_status->SetText(std::format("Pass {} | Event {} | {} | {} access {} | Mip {} Slice {} | GPU timing unavailable",
            selection._pass_record_index == ~0u ? String("—") : std::to_string(selection._pass_record_index),
            selection._event_id == ~0u ? String("—") : std::to_string(selection._event_id), resource, selection._is_output ? "After" : "Before",
            selection._access_index == ~0u ? String("—") : std::to_string(selection._access_index), selection._mip_level, selection._array_slice));
        _content_dropdown->SetInteractiveEnabled(true);
        _source_dropdown->SetSelectedIndex(_model.Source() == EFrameAnalysisSource::kLive ? 1 : 0, false);
        _observed_revision = _model.Revision();
        _synchronizing = false;
        RefreshCaptureStatus();
    }

    void GraphicsAnalyzerWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (auto *pipeline = Render::RenderPipeline::Instance(); pipeline && pipeline->GetRenderer())
            pipeline->GetRenderer()->SetRenderGraphLifetimeDebugEnabled(_lifetime_mode && _model.Source() == EFrameAnalysisSource::kLive &&
                _content_widget->_visibility == EVisibility::kVisible);
        if (_content_widget->_visibility != EVisibility::kVisible)
        {
            _resources->SetActive(false);
            return;
        }
        if (auto capture = Render::FrameDebugger::FrameCaptureService::LatestCapture())
        {
            const bool newly_published = capture != _model.Capture();
            const bool pixel_capture_published = _pixel_capture_pending && capture->Statistics()._capture_revision != _pixel_capture_revision;
            if (pixel_capture_published)
            {
                _pixel_capture_pending = false;
                _capture_configuration_message = "Pixel capture published; inspect the retained image when its readback is ready";
                RefreshCaptureConfiguration();
                _model.SetSource(EFrameAnalysisSource::kCaptured);
                _source_dropdown->SetSelectedIndex(0, false);
            }
            _model.SetCapture(capture);
            if (newly_published && _model.Source() == EFrameAnalysisSource::kCaptured &&
                capture->Options()._output_mode != Render::FrameDebugger::EFrameCaptureOutputMode::kMetadataOnly)
                for (const auto &slot : capture->CapturedImages())
                {
                    const auto image = slot->Snapshot();
                    const auto &identity = image._identity;
                    if (capture->Options()._output_mode == Render::FrameDebugger::EFrameCaptureOutputMode::kFullFrame &&
                        image._status != Render::FrameDebugger::ECapturedTextureStatus::kReady &&
                        image._status != Render::FrameDebugger::ECapturedTextureStatus::kPending)
                        continue;
                    if (identity._graph_execution_id != 0u && _model.SelectGraph(identity._graph_execution_id) &&
                        _model.SelectAccess(identity._pass_record_index, identity._access_index, identity._is_output))
                    {
                        _model.SelectSubresource(identity._mip_level, identity._array_slice);
                        if (pixel_capture_published)
                        {
                            _pixel_pick_identity = identity;
                            _pixel_pick_pending = true;
                        }
                        _graph_mode = false;
                        SetResourceMode(true);
                        break;
                    }
                }
        }
        if (_model.Source() == EFrameAnalysisSource::kLive && (_lifetime_mode || !_resources->IsFrozen()))
            if (auto *pipeline = Render::RenderPipeline::Instance(); pipeline && pipeline->GetRenderer())
                _model.SetLiveSnapshots(pipeline->GetRenderer()->GetRenderGraphDebugSnapshots());
        if (_observed_revision != _model.Revision())
            Synchronize();
        _events->Update(dt);
        _resources->SetActive(!_lifetime_mode && _resource_mode);
        _resources->SetFocused(!_lifetime_mode && IsFocus() && _resource_mode && _model.Source() == EFrameAnalysisSource::kLive);
        _resources->Update(dt);
        if (_pixel_pick_pending && _resources->InspectCapturedPixel(_pixel_pick_identity, _pixel_pick_x, _pixel_pick_y))
            _pixel_pick_pending = false;
        _pass_table->SetInteractiveEnabled(!_resources->IsFrozen());
        _access_table->SetInteractiveEnabled(!_resources->IsFrozen());
        RefreshCaptureStatus();
    }

    void GraphicsAnalyzerWindow::TickBackground(f32 dt)
    {
        (void)dt;
        if (_content_widget->_visibility != EVisibility::kVisible)
        {
            _resources->SetActive(false);
            if (auto *pipeline = Render::RenderPipeline::Instance(); pipeline && pipeline->GetRenderer())
                pipeline->GetRenderer()->SetRenderGraphLifetimeDebugEnabled(false);
        }
    }
}
