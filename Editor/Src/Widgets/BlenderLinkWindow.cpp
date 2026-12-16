#include "Widgets/BlenderLinkWindow.h"

#include "Automation/AutomationService.h"
#include "Common/EditorIconButton.h"
#include "EditorApp.h"
#include "UI/Style/UITheme.h"
#include "UI/TreeView.h"
#include "UI/Widget.h"
#include "UI/Element/UITableElement.h"

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <iterator>

namespace Ailu::Editor
{
    using namespace UI;

    namespace
    {
        constexpr u32 kPageSize = 256u;
        constexpr u32 kMaxRows = 200000u;

        void Fill(UIElement *element, f32 height = -1.0f)
        {
            auto &slot = element->GetSlotAs<LinearSlot>();
            slot.SizePolicy(ESizePolicy::kFill, height < 0.0f ? ESizePolicy::kFill : ESizePolicy::kFixed);
            if (height >= 0.0f)
                slot.Size({0.0f, height});
        }

        u64 ReadUnsigned(const AutomationObject &object, const char *key)
        {
            const auto found = object.find(key);
            return found != object.end() && found->second.IsInt() ? found->second.AsUInt() : 0u;
        }

        const char *BakeLabel(StringView status)
        {
            if (status == "bake")
                return "Bake";
            if (status == "direct")
                return "Direct";
            if (status == "mixed")
                return "Mixed";
            if (status == "approximation")
                return "Approximation";
            return "Unknown";
        }

        String ChannelLabel(const String& status)
        {
            if (status == "constant")
                return "Constant";
            if (status == "direct_texture")
                return "Direct texture";
            if (status == "bake_trigger")
                return "Bake trigger (Full)";
            if (status == "approximation")
                return "Approximation";
            if (status == "not_checked")
                return "Not checked";
            if (status == "not_applicable")
                return "Not applicable";
            return status.empty() ? "Unknown" : status;
        }

        const AutomationObject& ObjectMember(const AutomationObject& object, const char* key)
        {
            const auto found = object.find(key);
            static const AutomationObject s_empty;
            return found != object.end() && found->second.IsObject() ? found->second.AsObject() : s_empty;
        }

        const AutomationArray& ArrayMember(const AutomationObject& object, const char* key)
        {
            const auto found = object.find(key);
            static const AutomationArray s_empty;
            return found != object.end() && found->second.IsArray() ? found->second.AsArray() : s_empty;
        }

        String ScalarText(const AutomationObject& object, const char* key, const String& fallback = "N/A")
        {
            const auto found = object.find(key);
            if (found == object.end() || found->second.IsNull())
                return fallback;
            return found->second.IsString() ? found->second.AsString() : found->second.Dump();
        }

        class AnalysisTable final : public TableDataSource
        {
        public:
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                return row >= 0 && static_cast<size_t>(row) < _rows.size() && column >= 0 && static_cast<size_t>(column) < _rows[row].size()
                    ? _rows[row][column] : String{};
            }
            Vector<Vector<String>> _rows;
        };

        struct AnalysisRow
        {
            TreeItemId _id = 0u;
            TreeItemId _parent = 0u;
            String _kind, _name, _details, _bake_status, _reason, _path, _material_id;
        };

        class AnalysisTree final : public ITreeViewDataSource
        {
        public:
            Vector<TreeItemId> GetRootItems() const override { return GetChildren(0u); }
            Vector<TreeItemId> GetChildren(TreeItemId parent) const override
            {
                const auto found = _children.find(parent);
                return found != _children.end() ? found->second : Vector<TreeItemId>{};
            }
            TreeItemId GetParent(TreeItemId item) const override
            {
                const auto *row = Find(item);
                return row != nullptr ? row->_parent : 0u;
            }
            bool IsValid(TreeItemId item) const override { return _rows.contains(item); }
            const AnalysisRow *Find(TreeItemId item) const
            {
                const auto found = _rows.find(item);
                return found != _rows.end() ? &found->second : nullptr;
            }
            TreeItemPresentation GetPresentation(TreeItemId item) const override
            {
                TreeItemPresentation result;
                const auto *row = Find(item);
                if (row == nullptr)
                    return result;
                result._label = row->_kind == "material" ? std::format("{}  [{}]", row->_name, BakeLabel(row->_bake_status)) : row->_name;
                result._icon = _atlas.get();
                result._icon_uv_rect = EditorIconUV(row->_kind == "mesh" ? EEditorIcon::Cube :
                                                   row->_kind == "material" ? EEditorIcon::Sphere : EEditorIcon::Image);
                if (const auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr)
                {
                    result._text_color = theme->_colors._text_primary;
                    result._icon_color = theme->_colors._text_disabled;
                }
                return result;
            }

            bool Add(const AutomationObject &value)
            {
                AnalysisRow row;
                row._id = ReadUnsigned(value, "id");
                row._parent = ReadUnsigned(value, "parent_id");
                row._kind = ReadStringMember(value, "kind");
                row._name = ReadStringMember(value, "name");
                row._details = ReadStringMember(value, "details");
                row._bake_status = ReadStringMember(value, "bake_status");
                row._reason = ReadStringMember(value, "reason");
                row._path = ReadStringMember(value, "path");
                row._material_id = ReadStringMember(value, "material_id");
                if (row._id == 0u || _rows.size() >= kMaxRows || _rows.contains(row._id) ||
                    (row._kind != "mesh" && row._kind != "material" && row._kind != "texture"))
                    return false;
                _children[row._parent].push_back(row._id);
                _rows.emplace(row._id, std::move(row));
                return true;
            }

            bool Validate() const
            {
                for (const auto &[id, row] : _rows)
                {
                    if (row._kind == "mesh")
                    {
                        if (row._parent != 0u)
                            return false;
                    }
                    else
                    {
                        const auto *parent = Find(row._parent);
                        if (parent == nullptr || parent->_kind != (row._kind == "material" ? "mesh" : "material"))
                            return false;
                    }
                }
                return true;
            }

            HashMap<TreeItemId, AnalysisRow> _rows;
            HashMap<TreeItemId, Vector<TreeItemId>> _children;
            Ref<Render::Texture2D> _atlas;
        };
    }

    struct BlenderLinkWindow::Impl
    {
        Ref<Border> _root = MakeRef<Border>();
        Ref<Render::Texture2D> _atlas = LoadEditorIconAtlas();
        Scope<AnalysisTree> _model = MakeScope<AnalysisTree>();
        Scope<AnalysisTree> _pending;
        TreeView *_tree = nullptr;
        Text *_status = nullptr;
        Text *_summary = nullptr;
        Text *_details = nullptr;
        Text *_message = nullptr;
        Text *_mode_hint = nullptr;
        Text *_mode_status = nullptr;
        Text *_persistence_status = nullptr;
        Dropdown *_sync_mode = nullptr;
        Button *_analyze = nullptr;
        Button *_sync = nullptr;
        Button *_save_assets = nullptr;
        std::array<VerticalBox*, 3u> _hosts{};
        std::array<Button*, 3u> _tabs{};
        Dropdown *_analysis_mode = nullptr, *_route_filter = nullptr, *_reason_filter = nullptr, *_sort = nullptr, *_identity_filter = nullptr;
        InputBlock *_search_input = nullptr;
        UITableElement *_material_table = nullptr, *_reason_table = nullptr, *_channel_table = nullptr, *_reference_table = nullptr;
        UITableElement *_opportunity_table = nullptr;
        Text *_overview_metrics = nullptr, *_overview_routes = nullptr, *_overview_coverage = nullptr;
        Text *_opportunities = nullptr, *_actual_times = nullptr;
        Text *_material_page = nullptr, *_material_info = nullptr, *_evidence = nullptr, *_reference_page = nullptr, *_filter_status = nullptr;
        Text *_reference_info = nullptr;
        Button *_material_prev = nullptr, *_material_next = nullptr, *_reference_prev = nullptr, *_reference_next = nullptr;
        Button *_show_scene = nullptr, *_inspect_scene = nullptr;
        AnalysisTable _materials, _reasons, _channels, _references, _opportunity_rows;
        AutomationArray _material_records, _reference_records, _opportunity_records;
        Vector<String> _reason_codes{String{}}, _identity_options{String{}};
        u64 _snapshot_revision = 0u, _snapshot_epoch = 0u, _detail_revision = 0u;
        u64 _material_offset = 0u, _material_total = 0u, _reference_offset = 0u, _reference_total = 0u;
        TreeItemId _jump_row = 0u, _selected_reference_row = 0u;
        String _selected_material, _search, _selected_reason, _selected_identity, _selected_opportunity;
        i32 _tab = 0, _analysis_mode_index = 0;
        bool _detailed_supported = false, _updating_controls = false;
        bool _overview_dirty = false, _materials_dirty = false, _detail_dirty = false, _references_dirty = false;
        f32 _search_elapsed = -1.0f;
        u64 _registry_revision = 0u;
        u64 _status_revision = 0u;
        u64 _analysis_revision = 0u;
        u64 _loading_revision = 0u;
        u64 _failed_revision = 0u;
        u64 _theme_revision = 0u;
        u32 _next_offset = 0u;
        u32 _expected_rows = 0u;
        f32 _poll_elapsed = 0.5f;
        bool _was_hidden = false;
        bool _available = false;
        bool _connected = false;
        bool _sync_modes_supported = false;
        bool _busy = false;
        bool _can_analyze = false;
        bool _can_sync = false;
        bool _can_save_assets = false;
        i32 _selected_mode_index = 0;
        String _reported_mode;
        String _reported_mode_state;
        String _local_error;

        Impl()
        {
            _model->_atlas = _atlas;
            _root->Name("BlenderLink.Root");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(6.0f));
            auto *layout = _root->AddChild<VerticalBox>();
            Fill(layout);
            _sync_mode = layout->AddChild<Dropdown>(Vector<String>{"Full Transfer", "Quick Preview"});
            _sync_mode->Name("BlenderLink.SyncMode");
            _sync_mode->SetStyleId("Editor.PropertyDropdown");
            _sync_mode->SetSelectedIndex(0, false);
            _sync_mode->SetTooltip("Mode for the next explicit Sync. Selecting a mode does not change the current incremental sync mode.");
            Fill(_sync_mode, 26.0f);
            _sync_mode->_on_selected_changed += [this](i32 index)
            {
                if (_busy || index < 0 || index > 1)
                {
                    _sync_mode->SetSelectedIndex(_selected_mode_index, false);
                    return;
                }
                _selected_mode_index = index;
                RefreshModeControls();
            };
            _mode_hint = AddText(layout, "");
            _mode_hint->Name("BlenderLink.SyncModeHint");
            _mode_status = AddText(layout, "");
            _mode_status->Name("BlenderLink.ActiveSyncMode");
            auto *toolbar = layout->AddChild<HorizontalBox>();
            Fill(toolbar, 30.0f);
            _analyze = toolbar->AddChild<Button>("Analyze");
            _sync = toolbar->AddChild<Button>("Sync");
            _save_assets = toolbar->AddChild<Button>("Save Assets");
            _analyze->Name("BlenderLink.Analyze");
            _sync->Name("BlenderLink.Sync");
            _save_assets->Name("BlenderLink.SaveAssets");
            _save_assets->SetTooltip("Save pending Blender Link assets to the current project.");
            for (auto *button : {_analyze, _sync, _save_assets})
            {
                button->SetStyleId("Editor.ToolbarButtonOutlined");
                button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f}).FillRate(1.0f);
                button->SetInteractiveEnabled(false);
            }
            _sync->GetSlotAs<LinearSlot>().Margin(Padding(4.0f, 0.0f, 0.0f, 0.0f));
            _save_assets->GetSlotAs<LinearSlot>().Margin(Padding(4.0f, 0.0f, 0.0f, 0.0f));
            _analyze->OnMouseClick() += [this](UIEvent &event) { Submit(false); event._is_handled = true; };
            _sync->OnMouseClick() += [this](UIEvent &event) { Submit(true); event._is_handled = true; };
            _save_assets->OnMouseClick() += [this](UIEvent &event) { SaveAssets(); event._is_handled = true; };
            _persistence_status = AddText(layout, "No pending assets.");
            _persistence_status->Name("BlenderLink.PersistenceStatus");
            _status = AddText(layout, "Unavailable - Blender Link plugin is not loaded.");
            _status->Name("BlenderLink.Status");
            _summary = AddText(layout, "");
            _summary->Name("BlenderLink.Snapshot");
            _summary->SetAutoWrap(false);
            Fill(_summary, 20.0f);
            auto *tabs = layout->AddChild<HorizontalBox>();
            Fill(tabs, 30.0f);
            const char* tab_names[] = {"Overview", "Materials", "Scene"};
            for (i32 index = 0; index < 3; ++index)
            {
                _tabs[index] = AddAction(tabs, std::format("BlenderLink.{}Tab", tab_names[index]), tab_names[index], [this, index]() { SelectTab(index); });
            }
            _analysis_mode = layout->AddChild<Dropdown>(Vector<String>{"Analysis: Full Transfer", "Analysis: Quick Preview"});
            _analysis_mode->Name("BlenderLink.AnalysisMode");
            _analysis_mode->SetStyleId("Editor.PropertyDropdown");
            _analysis_mode->SetSelectedIndex(0, false);
            _analysis_mode->SetTooltip("Read a mode from this snapshot. This never runs Analyze or Sync and never changes incremental export policy.");
            Fill(_analysis_mode, 26.0f);
            _analysis_mode->_on_selected_changed += [this](i32 index)
            {
                if (_updating_controls || index < 0 || index > 1)
                    return;
                _analysis_mode_index = index;
                ResetFilters();
                _overview_dirty = _snapshot_revision != 0u;
                _detail_dirty = !_selected_material.empty();
            };
            auto *content = layout->AddChild<VerticalBox>();
            Fill(content);
            for (auto& host : _hosts)
            {
                host = content->AddChild<VerticalBox>();
                Fill(host);
            }
            BuildOverview();
            BuildMaterials();
            _tree = _hosts[2]->AddChild<TreeView>();
            _tree->Name("BlenderLink.AnalysisTree");
            _tree->SetStyleId("Editor.SecondaryTree");
            _tree->SetExpandOnRowClick(true);
            Fill(_tree);
            _tree->SetDataSource(_model.get());
            _tree->_on_selection_changed += [this](TreeItemId) { ShowSelection(); };
            auto *details_scroll = _hosts[2]->AddChild<ScrollView>();
            Fill(details_scroll, 120.0f);
            auto *details_layout = details_scroll->AddChild<VerticalBox>();
            details_layout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _details = AddText(details_layout, "Analyze the connected Blender scene to inspect its export routes.");
            _details->Name("BlenderLink.SceneDetails");
            _details->SetSelectable(true);
            _inspect_scene = _hosts[2]->AddChild<Button>("Inspect selected material");
            _inspect_scene->Name("BlenderLink.InspectSceneMaterial");
            _inspect_scene->SetStyleId("Editor.ToolbarButtonOutlined");
            Fill(_inspect_scene, 26.0f);
            _inspect_scene->SetInteractiveEnabled(false);
            _inspect_scene->OnMouseClick() += [this](UIEvent& event)
            {
                const auto* row = _model->Find(_tree->GetSelectedItem());
                if (row != nullptr && !row->_material_id.empty())
                {
                    const auto material_id = row->_material_id;
                    ClearMaterialSelection();
                    _selected_material = material_id;
                    _material_info->SetText("Loading material details...");
                    SelectTab(1);
                    _detail_dirty = true;
                }
                event._is_handled = true;
            };
            auto* message_scroll = layout->AddChild<ScrollView>();
            Fill(message_scroll, 34.0f);
            auto* message_body = message_scroll->AddChild<VerticalBox>();
            message_body->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _message = AddText(message_body, "");
            _message->Name("BlenderLink.Message");
            RefreshModeControls();
            SelectTab(0);
        }

        ~Impl()
        {
            _tree->SetDataSource(nullptr);
            for (auto* table : {_material_table, _reason_table, _channel_table, _reference_table, _opportunity_table})
                table->SetDataSource(nullptr);
            if (_root->GetParent() != nullptr)
                _root->GetParent()->RemoveChild(_root.get());
            _root->ClearChildren();
        }

        static Text *AddText(VerticalBox *parent, const String &value)
        {
            auto *text = parent->AddChild<Text>(value);
            text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            text->SetAutoWrap(true);
            text->FontSize(11.5f);
            return text;
        }

        static Button* AddAction(HorizontalBox* parent, const String& name, const String& caption, std::function<void()> callback)
        {
            auto* button = parent->AddChild<Button>(caption);
            button->Name(name);
            button->SetStyleId("Editor.ToolbarButtonOutlined");
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f})
                .Margin(Padding(0.0f, 0.0f, 4.0f, 0.0f));
            button->OnMouseClick() += [callback = std::move(callback)](UIEvent& event)
            {
                callback();
                event._is_handled = true;
            };
            return button;
        }

        static UITableElement* AddTable(VerticalBox* parent, const String& name, std::initializer_list<const char*> columns,
                                       TableDataSource* source, f32 height)
        {
            auto* table = parent->AddChild<UITableElement>();
            table->Name(name);
            Fill(table, height);
            table->SetHorizontalScrollEnabled(false);
            table->GetStyleOverride().SetFontSize(11.5f);
            table->GetStyleOverride().SetRowHeight(24.0f);
            for (const auto* caption : columns)
            {
                TableColumn column;
                column._name = caption;
                column._width = 100.0f;
                column._stretch = true;
                column._sortable = false;
                table->AddColumn(column);
            }
            table->SetDataSource(source);
            return table;
        }

        static VerticalBox* ScrollBody(VerticalBox* parent)
        {
            auto* scroll = parent->AddChild<ScrollView>();
            Fill(scroll);
            auto* body = scroll->AddChild<VerticalBox>();
            body->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            body->SetPadding(Padding(4.0f));
            return body;
        }

        void BuildOverview()
        {
            auto* body = ScrollBody(_hosts[0]);
            body->GetParent()->Name("BlenderLink.OverviewScroll");
            AddText(body, "IMPORT OVERVIEW")->SetFontRole(EUIFontRole::kMonospace);
            _overview_metrics = AddText(body, "No current analysis. Click Analyze to inspect the connected scene without exporting assets.");
            _overview_metrics->Name("BlenderLink.OverviewMetrics");
            _overview_metrics->FontSize(14.0f);
            _overview_metrics->SetFontRole(EUIFontRole::kEmphasis);
            _overview_routes = AddText(body, "");
            _overview_routes->Name("BlenderLink.OverviewRoutes");
            AddText(body, "BAKE REASONS / REQUIRED IDENTITIES")->SetFontRole(EUIFontRole::kMonospace);
            _reason_table = AddTable(body, "BlenderLink.BakeReasons", {"Reason", "Materials", "Bake IDs"}, &_reasons, 170.0f);
            _reason_table->_on_selection_changed += [this](i32 row)
            {
                if (_updating_controls || row < 0 || static_cast<size_t>(row + 1) >= _reason_codes.size())
                    return;
                const auto reason = _reason_codes[static_cast<size_t>(row + 1)];
                ResetFilters();
                _selected_reason = reason;
                _updating_controls = true;
                _reason_filter->SetSelectedIndex(row + 1, false);
                _updating_controls = false;
                _material_offset = 0u;
                ClearMaterialSelection();
                _materials_dirty = true;
                SelectTab(1);
            };
            AddText(body, "Reasons overlap. One identity can have several causes; these counts cannot be added.");
            AddText(body, "OPTIMIZATION OPPORTUNITIES")->SetFontRole(EUIFontRole::kMonospace);
            _opportunity_table = AddTable(body, "BlenderLink.OpportunityTable", {"Opportunity", "Affected IDs", "Removable", "Evidence"},
                &_opportunity_rows, 170.0f);
            _opportunity_table->_on_selection_changed += [this](i32 row)
            {
                if (_updating_controls || row < 0 || static_cast<size_t>(row) >= _opportunity_records.size())
                    return;
                const auto& opportunity = _opportunity_records[row].AsObject();
                const auto code = ReadStringMember(opportunity, "code");
                ResetFilters();
                _selected_opportunity = code;
                _opportunities->SetText(OpportunityText(opportunity));
                _materials_dirty = true;
                SelectTab(1);
            };
            _opportunities = AddText(body, "No proven counterfactual results are attached to this snapshot.");
            _opportunities->Name("BlenderLink.Opportunities");
            _opportunities->SetSelectable(true);
            AddText(body, "ACTUAL BAKE TIME")->SetFontRole(EUIFontRole::kMonospace);
            _actual_times = AddText(body, "No matching sync metrics. Required identities do not predict executed bakes or elapsed time.");
            _actual_times->Name("BlenderLink.ActualBakeTime");
            AddText(body, "COVERAGE")->SetFontRole(EUIFontRole::kMonospace);
            _overview_coverage = AddText(body, "No completed snapshot.");
            _overview_coverage->Name("BlenderLink.Coverage");
            _overview_coverage->SetSelectable(true);
        }

        void BuildMaterials()
        {
            auto* body = ScrollBody(_hosts[1]);
            body->GetParent()->Name("BlenderLink.MaterialScroll");
            _search_input = body->AddChild<InputBlock>();
            _search_input->Name("BlenderLink.MaterialSearch");
            _search_input->SetPlaceholder("Search material name or library...");
            _search_input->SetCommitLogEnabled(false);
            Fill(_search_input, 24.0f);
            _search_input->_on_content_changed += [this](String text)
            {
                if (_updating_controls)
                    return;
                _search = std::move(text);
                _search_elapsed = 0.0f;
            };
            _search_input->_on_submit += [this](String text)
            {
                _search = std::move(text);
                _search_elapsed = -1.0f;
                _material_offset = 0u;
                ClearMaterialSelection();
                _materials_dirty = true;
            };
            auto* filters = body->AddChild<HorizontalBox>();
            Fill(filters, 30.0f);
            _route_filter = filters->AddChild<Dropdown>(Vector<String>{"All routes", "Bake", "Direct", "Mixed", "Approximation", "Unknown"});
            _route_filter->Name("BlenderLink.RouteFilter");
            _reason_filter = filters->AddChild<Dropdown>(Vector<String>{"All reasons"});
            _reason_filter->Name("BlenderLink.ReasonFilter");
            for (auto* dropdown : {_route_filter, _reason_filter})
            {
                dropdown->SetStyleId("Editor.PropertyDropdown");
                Fill(dropdown, 26.0f);
                dropdown->SetSelectedIndex(0, false);
                dropdown->GetSlotAs<LinearSlot>().Margin(Padding(0.0f, 0.0f, 4.0f, 0.0f));
            }
            _route_filter->_on_selected_changed += [this](i32)
            {
                if (!_updating_controls)
                {
                    _material_offset = 0u;
                    ClearMaterialSelection();
                    _materials_dirty = true;
                }
            };
            _reason_filter->_on_selected_changed += [this](i32 index)
            {
                if (!_updating_controls && index >= 0 && static_cast<size_t>(index) < _reason_codes.size())
                {
                    _selected_reason = _reason_codes[index];
                    _material_offset = 0u;
                    ClearMaterialSelection();
                    _materials_dirty = true;
                }
            };
            auto* sorting = body->AddChild<HorizontalBox>();
            Fill(sorting, 30.0f);
            _sort = sorting->AddChild<Dropdown>(Vector<String>{"Bake IDs descending", "Name A-Z", "References descending"});
            _sort->Name("BlenderLink.MaterialSort");
            _sort->SetStyleId("Editor.PropertyDropdown");
            _sort->SetSelectedIndex(0, false);
            Fill(_sort, 26.0f);
            _sort->_on_selected_changed += [this](i32)
            {
                if (!_updating_controls)
                {
                    _material_offset = 0u;
                    ClearMaterialSelection();
                    _materials_dirty = true;
                }
            };
            AddAction(sorting, "BlenderLink.ResetFilters", "Reset filters", [this]() { ResetFilters(); });
            _filter_status = AddText(body, "No current material page.");
            _filter_status->Name("BlenderLink.MaterialFilterStatus");
            _material_table = AddTable(body, "BlenderLink.Materials", {"Material", "Route", "Refs", "Bake IDs"}, &_materials, 190.0f);
            _material_table->_on_selection_changed += [this](i32 row)
            {
                if (_updating_controls || row < 0 || static_cast<size_t>(row) >= _material_records.size())
                    return;
                const auto material_id = ReadStringMember(_material_records[row].AsObject(), "id");
                ClearMaterialSelection();
                _updating_controls = true;
                _material_table->SetSelectedRow(row);
                _updating_controls = false;
                _selected_material = material_id;
                _material_info->SetText("Loading material details...");
                _selected_identity.clear();
                _reference_offset = 0u;
                _detail_dirty = true;
            };
            auto* pager = body->AddChild<HorizontalBox>();
            Fill(pager, 30.0f);
            _material_prev = AddAction(pager, "BlenderLink.MaterialPrev", "Previous", [this]()
            {
                _material_offset = _material_offset >= kPageSize ? _material_offset - kPageSize : 0u;
                _material_prev->SetInteractiveEnabled(false);
                _material_next->SetInteractiveEnabled(false);
                ClearMaterialSelection();
                _materials_dirty = true;
            });
            _material_page = pager->AddChild<Text>("0 materials");
            _material_page->Name("BlenderLink.MaterialPage");
            Fill(_material_page, 26.0f);
            _material_next = AddAction(pager, "BlenderLink.MaterialNext", "Next", [this]()
            {
                _material_offset += kPageSize;
                _material_prev->SetInteractiveEnabled(false);
                _material_next->SetInteractiveEnabled(false);
                ClearMaterialSelection();
                _materials_dirty = true;
            });
            _material_info = AddText(body, "Select a source material to inspect its channels, reasons and references.");
            _material_info->Name("BlenderLink.MaterialDetails");
            _material_info->SetSelectable(true);
            _channel_table = AddTable(body, "BlenderLink.Channels", {"Channel", "Status", "Source / reason"}, &_channels, 200.0f);
            AddText(body, "A channel trigger describes the current route; it does not mean independent channel baking is implemented.");
            _evidence = AddText(body, "");
            _evidence->Name("BlenderLink.ReasonEvidence");
            _evidence->SetSelectable(true);
            AddText(body, "IDENTITY / OBJECT REFERENCES")->SetFontRole(EUIFontRole::kMonospace);
            _identity_filter = body->AddChild<Dropdown>(Vector<String>{"All identities"});
            _identity_filter->Name("BlenderLink.IdentityFilter");
            _identity_filter->SetStyleId("Editor.PropertyDropdown");
            _identity_filter->SetSelectedIndex(0, false);
            Fill(_identity_filter, 26.0f);
            _identity_filter->_on_selected_changed += [this](i32 index)
            {
                if (!_updating_controls && index >= 0 && static_cast<size_t>(index) < _identity_options.size())
                {
                    _selected_identity = _identity_options[index];
                    _reference_offset = 0u;
                    _references_dirty = true;
                }
            };
            _reference_table = AddTable(body, "BlenderLink.MaterialReferences", {"Object / prototype", "Route", "Bake identity"}, &_references, 145.0f);
            _reference_table->_on_selection_changed += [this](i32 row)
            {
                if (_updating_controls || row < 0 || static_cast<size_t>(row) >= _reference_records.size())
                    return;
                _selected_reference_row = ReadUnsigned(_reference_records[row].AsObject(), "scene_row_id");
                _show_scene->SetInteractiveEnabled(_selected_reference_row != 0u);
                const auto& binding = _reference_records[row].AsObject();
                const auto& full = ObjectMember(binding, "full");
                String text = std::format("{} | slot {} | {} instance placements\nFull identity basis: {}\nIdentity: {}",
                    ReadStringMember(binding, "object_name"), ReadUnsigned(binding, "slot"), ReadUnsigned(binding, "instance_count"),
                    ReadStringMember(full, "identity_kind", "Unavailable"), ReadStringMember(full, "identity_id", "No required identity"));
                for (const auto& reason : ArrayMember(full, "reasons"))
                    text += "\n" + EvidenceText(reason.AsObject());
                _reference_info->SetText(text);
            };
            _reference_info = AddText(body, "Select a reference to inspect its object route and identity basis.");
            _reference_info->Name("BlenderLink.ReferenceDetails");
            _reference_info->SetSelectable(true);
            auto* refs_pager = body->AddChild<HorizontalBox>();
            Fill(refs_pager, 30.0f);
            _reference_prev = AddAction(refs_pager, "BlenderLink.ReferencePrev", "Previous refs", [this]()
            {
                _reference_offset = _reference_offset >= kPageSize ? _reference_offset - kPageSize : 0u;
                _reference_prev->SetInteractiveEnabled(false);
                _reference_next->SetInteractiveEnabled(false);
                _references_dirty = true;
            });
            _reference_page = refs_pager->AddChild<Text>("0 references");
            _reference_page->Name("BlenderLink.ReferencePage");
            Fill(_reference_page, 26.0f);
            _reference_next = AddAction(refs_pager, "BlenderLink.ReferenceNext", "Next refs", [this]()
            {
                _reference_offset += kPageSize;
                _reference_prev->SetInteractiveEnabled(false);
                _reference_next->SetInteractiveEnabled(false);
                _references_dirty = true;
            });
            auto* jump_tools = body->AddChild<HorizontalBox>();
            Fill(jump_tools, 30.0f);
            _show_scene = AddAction(jump_tools, "BlenderLink.ShowInScene", "Show selected reference in Scene", [this]()
            {
                _jump_row = _selected_reference_row;
                SelectTab(2);
                ResolveSceneJump();
            });
            _show_scene->SetInteractiveEnabled(false);
        }

        static EditorAutomationRegistry *Registry()
        {
            auto *editor = EditorApp::GetEditor();
            auto *service = editor != nullptr ? editor->GetAutomationService() : nullptr;
            return service != nullptr ? &service->Registry() : nullptr;
        }

        static AutomationResult Invoke(StringView method, const AutomationObject &arguments, AutomationPermissionSet policy)
        {
            auto *registry = Registry();
            if (registry == nullptr)
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady, "Automation service is unavailable.");
            AutomationRequestContext request;
            request._caller = "blender-link-window";
            EditorAutomationContext context;
            context._request = &request;
            context._policy = &policy;
            context._registry = registry;
            return registry->Invoke(method, context, arguments);
        }

        const char* AnalysisMode() const { return _analysis_mode_index == 1 ? "preview" : "full"; }

        AutomationObject QueryArguments() const
        {
            return {{"analysis_revision", AutomationValue(_snapshot_revision)}, {"mode", AutomationValue(AnalysisMode())}};
        }

        bool Query(StringView method, AutomationObject arguments, AutomationObject& output)
        {
            const auto* registry = Registry();
            if (!_detailed_supported || _snapshot_revision == 0u || registry == nullptr || registry->Revision() != _registry_revision)
            {
                ClearAnalysis();
                _poll_elapsed = 0.5f;
                return false;
            }
            const auto result = Invoke(method, arguments, AutomationPermissionSet::ReadOnly());
            if (!result._success || !result._data.IsObject() || ReadUnsigned(result._data.AsObject(), "analysis_revision") != _snapshot_revision
                || ReadStringMember(result._data.AsObject(), "mode") != AnalysisMode()
                || ReadUnsigned(result._data.AsObject(), "connection_epoch") == 0u
                || (_snapshot_epoch != 0u && ReadUnsigned(result._data.AsObject(), "connection_epoch") != _snapshot_epoch))
            {
                const auto failed = _snapshot_revision;
                ClearAnalysis();
                _failed_revision = failed;
                _local_error = result._success ? "Snapshot revision or detailed response changed." : result._error._message;
                _message->SetText("Analysis unavailable: " + _local_error);
                _overview_metrics->SetText("Analysis unavailable. Run Analyze again to obtain a current snapshot.");
                return false;
            }
            _snapshot_epoch = ReadUnsigned(result._data.AsObject(), "connection_epoch");
            output = result._data.AsObject();
            return true;
        }

        void LoadOverview()
        {
            _overview_dirty = false;
            AutomationObject response;
            if (!Query("blender_link.analysis_summary", QueryArguments(), response))
                return;
            const auto& summary = ObjectMember(response, "summary");
            const auto& header = ObjectMember(response, "header");
            _overview_metrics->SetText(std::format("Meshes {}   Source materials {}\nRequired bake identities {}   Source images {}",
                ReadUnsigned(summary, "object_count"), ReadUnsigned(summary, "source_material_count"),
                ReadUnsigned(summary, "unique_bake_identity_count"), ReadUnsigned(summary, "source_texture_count")));
            const auto& routes = ObjectMember(summary, "route_counts");
            _overview_routes->SetText(std::format("{} / source materials: Direct {} | Bake {} | Mixed {} | Approx. {} | Unknown {}\n"
                "Identity amplification {} | analysis {} ms | {} instance placements | {} unknown bindings",
                _analysis_mode_index == 1 ? "Quick Preview" : "Full Transfer", ReadUnsigned(routes, "direct"), ReadUnsigned(routes, "bake"),
                ReadUnsigned(routes, "mixed"), ReadUnsigned(routes, "approximation"), ReadUnsigned(routes, "unknown"),
                ScalarText(summary, "identity_amplification_ratio"), std::format("{:.1f}", header.contains("duration_ms") ?
                    header.at("duration_ms").AsFloat() : 0.0), ReadUnsigned(summary, "instance_count"),
                ReadUnsigned(summary, "unknown_binding_count")));
            _updating_controls = true;
            _reason_table->ClearSelection();
            _reasons._rows.clear();
            _reason_codes = {String{}};
            Vector<String> reason_items{"All reasons"};
            for (const auto& value : ArrayMember(summary, "reason_histogram"))
            {
                if (!value.IsObject())
                    continue;
                const auto& reason = value.AsObject();
                const auto code = ReadStringMember(reason, "code");
                _reason_codes.push_back(code);
                reason_items.push_back(code);
                _reasons._rows.push_back({code, std::to_string(ReadUnsigned(reason, "material_count")),
                                          std::to_string(ReadUnsigned(reason, "identity_count"))});
            }
            const auto& reason_groups = ObjectMember(summary, "reason_groups");
            for (const auto& value : ArrayMember(reason_groups, _analysis_mode_index == 1 ? "allowed_approximation" : "potential_blockers"))
            {
                const auto code = ReadStringMember(value.AsObject(), "code");
                if (!code.empty() && std::find(_reason_codes.begin(), _reason_codes.end(), code) == _reason_codes.end())
                {
                    _reason_codes.push_back(code);
                    reason_items.push_back(code);
                }
            }
            _reason_filter->SetItems(reason_items);
            const auto selected = std::find(_reason_codes.begin(), _reason_codes.end(), _selected_reason);
            if (selected == _reason_codes.end())
                _selected_reason.clear();
            _reason_filter->SetSelectedIndex(selected == _reason_codes.end() ? 0 : static_cast<i32>(std::distance(_reason_codes.begin(), selected)), false);
            _reason_table->Refresh();
            _opportunity_table->ClearSelection();
            _opportunity_records = ArrayMember(summary, "opportunities");
            _opportunity_rows._rows.clear();
            for (const auto& value : _opportunity_records)
            {
                const auto& opportunity = value.AsObject();
                const bool proven = ReadStringMember(opportunity, "classification") == "proven_lower_bound";
                _opportunity_rows._rows.push_back({ReadStringMember(opportunity, "code"),
                    std::to_string(ReadUnsigned(opportunity, "affected_identity_count")),
                    ScalarText(opportunity, "provable_removed_identity_count"), proven ? "Proven lower bound" : "Candidate"});
            }
            _opportunity_table->Refresh();
            _opportunities->SetText(_opportunity_records.empty() ? "No opportunity results for this mode in the snapshot." :
                "Select an opportunity to filter Materials. Affected identities are candidates; only proven lower bounds count removable work. "
                "Independent opportunities overlap and cannot be added.\n\n" + OpportunityText(_opportunity_records.front().AsObject()));
            ShowTiming(ObjectMember(summary, "timing"));
            _updating_controls = false;
            String coverage = "Source: " + ReadStringMember(header, "source_path", "Unsaved Blender scene") + "\n";
            for (const auto& [key, value] : ObjectMember(header, "coverage"))
                coverage += key + ": " + (value.IsString() ? value.AsString() : value.Dump()) + "\n";
            for (const auto& warning : ArrayMember(header, "warnings"))
                coverage += warning.AsString() + "\n";
            _overview_coverage->SetText(coverage.empty() ? "Coverage metadata unavailable." : coverage);
        }

        static String OpportunityText(const AutomationObject& opportunity)
        {
            String text = std::format("{} | {} | mode {}\nAffected materials {} / identities {} | provable removal {} | remaining bake identities {}",
                ReadStringMember(opportunity, "code"), ReadStringMember(opportunity, "classification"), ReadStringMember(opportunity, "mode"),
                ReadUnsigned(opportunity, "affected_material_count"), ReadUnsigned(opportunity, "affected_identity_count"),
                ScalarText(opportunity, "provable_removed_identity_count"), ScalarText(opportunity, "remaining_bake_count"));
            text += "\nEngine changes: " + ReadStringMember(opportunity, "required_engine_changes", "Unavailable");
            text += "\nLimits: " + ReadStringMember(opportunity, "limitations", "Unavailable");
            for (const auto& scope : ArrayMember(opportunity, "unknown_scope"))
                text += "\nUnknown: " + scope.AsString();
            for (const auto& evidence : ArrayMember(opportunity, "representative_evidence"))
                text += "\nEvidence: " + evidence.AsString();
            return text;
        }

        void ShowTiming(const AutomationObject& timing)
        {
            const auto& coverage = ObjectMember(timing, "coverage");
            const bool matched = ReadStringMember(timing, "status") == "matched" && ReadStringMember(coverage, "mode") == AnalysisMode();
            if (!matched)
            {
                String reason = ReadStringMember(timing, "reason", "No verified source/run/mode/identity match is attached to this snapshot.");
                if (ReadStringMember(timing, "status") == "matched")
                    reason = "The verified timing mode differs from the current analysis mode.";
                _actual_times->SetText("Unavailable: " + reason + "\nRequired identity counts do not predict executed bakes or elapsed time.");
                return;
            }
            String text = "Matched run: " + ReadStringMember(timing, "run_id") + " | " + AnalysisMode()
                + "\nInclusive batch wall time; shared batches are not apportioned to individual materials.\n";
            for (const auto& value : ArrayMember(timing, "batches"))
            {
                const auto& batch = value.AsObject();
                const auto microseconds = batch.find("inclusive_batch_wall_us");
                if (microseconds != batch.end() && microseconds->second.IsNumber())
                    text += std::format("{} | {:.3f} s | {} identities | {} passes | inclusive batch wall\n", ReadStringMember(batch, "batch_id"),
                        microseconds->second.AsFloat() / 1000000.0, ArrayMember(batch, "identity_ids").size(), ReadUnsigned(batch, "pass_count"));
                else
                    text += std::format("{} | {} s | {} materials | inclusive batch wall\n", ReadStringMember(batch, "label"),
                        ScalarText(batch, "wall_seconds"), ReadUnsigned(batch, "material_count"));
            }
            for (const auto& [key, value] : coverage)
                text += key + ": " + (value.IsString() ? value.AsString() : value.Dump()) + "\n";
            _actual_times->SetText(text);
        }

        void LoadMaterials()
        {
            _materials_dirty = false;
            if (_search.size() > 1024u)
            {
                _filter_status->SetText("Search exceeds 1024 bytes. Shorten the query to continue.");
                return;
            }
            auto arguments = QueryArguments();
            arguments.emplace("offset", AutomationValue(_material_offset));
            arguments.emplace("limit", AutomationValue(kPageSize));
            if (!_search.empty())
                arguments.emplace("search", AutomationValue(_search));
            if (!_selected_reason.empty())
                arguments.emplace("reason", AutomationValue(_selected_reason));
            if (!_selected_opportunity.empty())
                arguments.emplace("opportunity", AutomationValue(_selected_opportunity));
            const char* routes[] = {"", "bake", "direct", "mixed", "approximation", "unknown"};
            const auto route_index = std::clamp(_route_filter->GetSelectedIndex(), 0, 5);
            if (route_index != 0)
                arguments.emplace("route", AutomationValue(routes[route_index]));
            const auto sort = _sort->GetSelectedIndex();
            arguments.emplace("sort_by", AutomationValue(sort == 1 ? "name" : sort == 2 ? "slot_ref_count" : "bake_identity_count"));
            arguments.emplace("descending", AutomationValue(sort != 1));
            AutomationObject response;
            if (!Query("blender_link.query_materials", std::move(arguments), response))
                return;
            const auto& records = ArrayMember(response, "materials");
            const auto next = ReadUnsigned(response, "next_offset");
            const auto total = ReadUnsigned(response, "total_count");
            if (records.size() > kPageSize || next != _material_offset + records.size() || next > total)
            {
                _local_error = "Material page offsets are inconsistent.";
                _message->SetText(_local_error);
                return;
            }
            _updating_controls = true;
            _material_table->ClearSelection();
            _material_records = records;
            _materials._rows.clear();
            _material_total = total;
            for (const auto& value : records)
            {
                const auto& material = value.AsObject();
                _materials._rows.push_back({ReadStringMember(material, "name"), BakeLabel(ReadStringMember(material, "route")),
                    std::to_string(ReadUnsigned(material, "slot_ref_count")), std::to_string(ReadUnsigned(material, "bake_identity_count"))});
            }
            _material_table->Refresh();
            _material_prev->SetInteractiveEnabled(_material_offset != 0u);
            _material_next->SetInteractiveEnabled(next < total);
            _material_page->SetText(std::format("{}-{} / {}", total ? _material_offset + 1u : 0u, next, total));
            String filter_status = std::format("{} results | {}", total, AnalysisMode());
            if (!_selected_reason.empty())
                filter_status += " | reason: " + _selected_reason;
            if (!_selected_opportunity.empty())
                filter_status += " | opportunity: " + _selected_opportunity;
            if (total == 0u)
                filter_status += " | No matching materials. Reset filters to continue.";
            _filter_status->SetText(filter_status);
            const auto selected = std::find_if(records.begin(), records.end(), [this](const auto& value)
            {
                return ReadStringMember(value.AsObject(), "id") == _selected_material;
            });
            if (selected != records.end())
                _material_table->SetSelectedRow(static_cast<i32>(std::distance(records.begin(), selected)));
            else if (_selected_material.empty() && !records.empty())
            {
                _selected_material = ReadStringMember(records.front().AsObject(), "id");
                _material_table->SetSelectedRow(0);
                _detail_dirty = true;
            }
            _updating_controls = false;
        }

        static String EvidenceText(const AutomationObject& reason)
        {
            String text = ReadStringMember(reason, "code");
            const auto role = ReadStringMember(reason, "role");
            if (!role.empty())
                text += " [" + role + "]";
            for (const auto* key : {"node_type", "node_name", "operation", "socket", "output_socket", "decision_stage"})
            {
                const auto value = ReadStringMember(reason, key);
                if (!value.empty())
                    text += std::format(" | {}: {}", key, value);
            }
            const auto& path = ArrayMember(reason, "node_path");
            if (!path.empty())
            {
                text += "\nPath: ";
                for (size_t index = 0u; index < path.size(); ++index)
                    text += (index ? " / " : "") + path[index].AsString();
            }
            for (const auto* key : {"vector_source", "mapping", "space", "uv_map", "strength", "scan_scope", "trigger_slots", "evidence"})
            {
                const auto value = reason.find(key);
                if (value != reason.end())
                    text += std::format("\n{}: {}", key, value->second.IsString() ? value->second.AsString() : value->second.Dump());
            }
            return text;
        }

        void LoadMaterialDetail()
        {
            _detail_dirty = false;
            auto arguments = QueryArguments();
            arguments.emplace("material_id", AutomationValue(_selected_material));
            AutomationObject response;
            if (!Query("blender_link.inspect_material", std::move(arguments), response))
                return;
            const auto& material = ObjectMember(response, "material");
            if (ReadStringMember(material, "id") != _selected_material)
            {
                ClearMaterialSelection();
                _message->SetText("Material detail identity changed.");
                return;
            }
            _detail_revision = _snapshot_revision;
            const auto& diagnostic = ObjectMember(material, "diagnostic");
            const auto& modes = ObjectMember(material, "modes");
            const auto& mode = ObjectMember(modes, AnalysisMode());
            _material_info->SetText(std::format("{}\nLibrary: {}\nShader: {} | Export override: {}\nFull: {} | Preview: {}\n"
                "Object/prototype refs {} | Slot refs {} | Required bake identities {}\nPlanned bake resolution: {} px (not executed)",
                ReadStringMember(material, "name"), ReadStringMember(material, "library").empty() ? "Local source" : ReadStringMember(material, "library"),
                ReadStringMember(ObjectMember(diagnostic, "surface"), "node_type", "No active surface"),
                ReadStringMember(diagnostic, "export_mode"), BakeLabel(ReadStringMember(ObjectMember(modes, "full"), "route")),
                BakeLabel(ReadStringMember(ObjectMember(modes, "preview"), "route")), ReadUnsigned(mode, "object_ref_count"),
                ReadUnsigned(mode, "slot_ref_count"), ReadUnsigned(mode, "bake_identity_count"), ScalarText(material, "bake_resolution")));
            _channels._rows.clear();
            String evidence;
            const auto& first = ObjectMember(diagnostic, "first_failure");
            const bool source_only = ReadStringMember(diagnostic, "coordinate_scope").starts_with("source_only");
            if (!first.empty())
                evidence = String(source_only ? "Potential source graph reason: " : "Full graph / policy reason: ") + EvidenceText(first) + "\n\n";
            if (source_only)
                evidence += "UV compatibility varies by object. Actual routes are listed in References.\n\n";
            if (_analysis_mode_index == 1)
                evidence += "Preview permits material approximation and bypasses native material bake; "
                            "the following channel evidence describes Full eligibility.\n\n";
            for (const auto& value : ArrayMember(diagnostic, "channels"))
            {
                const auto& channel = value.AsObject();
                const auto& reasons = ArrayMember(channel, "reasons");
                const auto& nodes = ArrayMember(channel, "nodes");
                String source = ReadStringMember(channel, "image_name");
                if (source.empty() && !reasons.empty())
                    source = ReadStringMember(reasons.front().AsObject(), "code");
                if (source.empty())
                    source = ScalarText(channel, "constant", "");
                const auto name = ReadStringMember(channel, "channel");
                _channels._rows.push_back({name, ChannelLabel(ReadStringMember(channel, "status", "unknown")), source});
                if (!reasons.empty())
                    evidence += name + ":\n";
                for (const auto& reason : reasons)
                    evidence += EvidenceText(reason.AsObject()) + "\n";
                if (!nodes.empty())
                {
                    evidence += name + " / visited effective path:\n";
                    for (const auto& node : nodes)
                        evidence += EvidenceText(node.AsObject()) + "\n";
                }
            }
            for (const auto& value : ArrayMember(material, "opportunity_details"))
            {
                const auto& detail = value.AsObject();
                if (ReadStringMember(detail, "mode", "full") != AnalysisMode())
                    continue;
                const auto code = ReadStringMember(detail, "code");
                evidence += "\nREAD-ONLY OPPORTUNITY: " + code + "\n";
                const auto opportunity = std::find_if(_opportunity_records.begin(), _opportunity_records.end(), [&](const auto& item)
                {
                    return ReadStringMember(item.AsObject(), "code") == code;
                });
                if (opportunity != _opportunity_records.end())
                    evidence += "Classification: " + ReadStringMember(opportunity->AsObject(), "classification")
                        + "; removal counts are global counterfactual bounds, not per-material savings.\n";
                for (const auto& condition : ArrayMember(detail, "conditions"))
                    evidence += "Condition: " + condition.AsString() + "\n";
                const auto& blockers = ArrayMember(detail, "remaining_blockers");
                evidence += blockers.empty() ? "Remaining blockers: none recorded; candidate status is not an equivalence proof.\n" : "Remaining blockers:\n";
                for (const auto& blocker : blockers)
                    evidence += blocker.AsString() + "\n";
            }
            _channel_table->Refresh();
            _evidence->SetText(evidence.empty() ? "No bake trigger recorded. Unchecked inputs are not certified equivalent." : evidence);
            _selected_identity.clear();
            _reference_offset = 0u;
            _references_dirty = true;
        }

        void LoadReferences()
        {
            _references_dirty = false;
            if (_selected_material.empty() || _detail_revision != _snapshot_revision)
                return;
            auto arguments = QueryArguments();
            arguments.emplace("material_id", AutomationValue(_selected_material));
            arguments.emplace("offset", AutomationValue(_reference_offset));
            arguments.emplace("limit", AutomationValue(kPageSize));
            if (!_selected_identity.empty())
                arguments.emplace("identity_id", AutomationValue(_selected_identity));
            AutomationObject response;
            if (!Query("blender_link.query_material_references", std::move(arguments), response))
                return;
            const auto& records = ArrayMember(response, "bindings");
            const auto next = ReadUnsigned(response, "next_offset");
            const auto total = ReadUnsigned(response, "total_count");
            if (records.size() > kPageSize || next != _reference_offset + records.size() || next > total)
            {
                _message->SetText("Reference page offsets are inconsistent.");
                return;
            }
            _updating_controls = true;
            _reference_table->ClearSelection();
            _reference_records = records;
            _reference_total = total;
            _selected_reference_row = 0u;
            _show_scene->SetInteractiveEnabled(false);
            _reference_info->SetText("Select a reference to inspect its object route and identity basis.");
            _references._rows.clear();
            _identity_options = {String{}};
            if (!_selected_identity.empty())
                _identity_options.push_back(_selected_identity);
            for (const auto& value : records)
            {
                const auto& binding = value.AsObject();
                const auto& mode = ObjectMember(binding, AnalysisMode());
                const auto identity = ReadStringMember(mode, "identity_id");
                _references._rows.push_back({std::format("{} / slot {} / {} instances", ReadStringMember(binding, "object_name"),
                    ReadUnsigned(binding, "slot"), ReadUnsigned(binding, "instance_count")), BakeLabel(ReadStringMember(mode, "route")), identity});
                if (!identity.empty() && std::find(_identity_options.begin(), _identity_options.end(), identity) == _identity_options.end())
                    _identity_options.push_back(identity);
            }
            Vector<String> identities{"All identities (current page choices)"};
            identities.insert(identities.end(), _identity_options.begin() + 1, _identity_options.end());
            _identity_filter->SetItems(identities);
            const auto selected = std::find(_identity_options.begin(), _identity_options.end(), _selected_identity);
            _identity_filter->SetSelectedIndex(selected == _identity_options.end() ? 0 :
                static_cast<i32>(std::distance(_identity_options.begin(), selected)), false);
            _identity_filter->SetInteractiveEnabled(_analysis_mode_index == 0 && _identity_options.size() > 1u);
            _reference_table->Refresh();
            _reference_page->SetText(std::format("{}-{} / {}", total ? _reference_offset + 1u : 0u, next, total));
            _reference_prev->SetInteractiveEnabled(_reference_offset != 0u);
            _reference_next->SetInteractiveEnabled(next < total);
            _updating_controls = false;
        }

        void UpdateViews(f32 dt)
        {
            if (_search_elapsed >= 0.0f)
            {
                _search_elapsed += dt;
                if (_search_elapsed >= 0.3f)
                {
                    _search_elapsed = -1.0f;
                    _material_offset = 0u;
                    ClearMaterialSelection();
                    _materials_dirty = _detailed_supported;
                }
            }
            if (!_detailed_supported || _snapshot_revision == 0u)
                return;
            if (_overview_dirty)
                LoadOverview();
            else if (_tab == 1 && _materials_dirty)
                LoadMaterials();
            else if (_tab == 1 && _detail_dirty && !_selected_material.empty())
                LoadMaterialDetail();
            else if (_tab == 1 && _references_dirty)
                LoadReferences();
        }

        void ClearAnalysis()
        {
            _snapshot_revision = _snapshot_epoch = _detail_revision = 0u;
            _detailed_supported = false;
            _overview_dirty = _materials_dirty = _detail_dirty = _references_dirty = false;
            _jump_row = 0u;
            _overview_metrics->SetText("No current analysis. Click Analyze to inspect the connected scene without exporting assets.");
            _overview_routes->SetText("");
            _overview_coverage->SetText("No completed snapshot.");
            _opportunity_records.clear();
            _opportunity_rows._rows.clear();
            _opportunity_table->Refresh();
            _opportunities->SetText("No opportunity results are attached to a completed snapshot.");
            _actual_times->SetText("No matching sync metrics. Required identities do not predict executed bakes or elapsed time.");
            _reasons._rows.clear();
            _reason_codes = {String{}};
            _reason_filter->SetItems({"All reasons"});
            _reason_table->Refresh();
            ResetFilters();
            _materials_dirty = false;
            _material_records.clear();
            _materials._rows.clear();
            _material_table->Refresh();
            _material_page->SetText("0 materials");
            _filter_status->SetText("No current material page.");
            _material_prev->SetInteractiveEnabled(false);
            _material_next->SetInteractiveEnabled(false);
            _pending.reset();
            _loading_revision = 0u;
            _analysis_revision = 0u;
            _failed_revision = 0u;
            _tree->SetDataSource(nullptr);
            _tree->ClearExpansionState();
            _tree->ClearSelection(false);
            _model = MakeScope<AnalysisTree>();
            _model->_atlas = _atlas;
            _tree->SetDataSource(_model.get());
            ShowSelection();
            RefreshViewControls();
        }

        void ClearMaterialSelection()
        {
            _updating_controls = true;
            _material_table->ClearSelection();
            _reference_table->ClearSelection();
            _updating_controls = false;
            _selected_material.clear();
            _selected_identity.clear();
            _jump_row = 0u;
            _detail_revision = 0u;
            _detail_dirty = _references_dirty = false;
            _reference_records.clear();
            _references._rows.clear();
            _channels._rows.clear();
            _reference_table->Refresh();
            _channel_table->Refresh();
            _selected_reference_row = 0u;
            _show_scene->SetInteractiveEnabled(false);
            _reference_prev->SetInteractiveEnabled(false);
            _reference_next->SetInteractiveEnabled(false);
            _material_info->SetText("Select a source material to inspect its channels, reasons and references.");
            _evidence->SetText("");
            _reference_page->SetText("0 references");
            _reference_info->SetText("Select a reference to inspect its object route and identity basis.");
            _updating_controls = true;
            _identity_options = {String{}};
            _identity_filter->SetItems({"All identities"});
            _identity_filter->SetSelectedIndex(0, false);
            _updating_controls = false;
        }

        void ResetFilters()
        {
            _updating_controls = true;
            _search.clear();
            _selected_reason.clear();
            _selected_opportunity.clear();
            _search_input->SetContent("", false);
            _route_filter->SetSelectedIndex(0, false);
            _reason_filter->SetSelectedIndex(0, false);
            _sort->SetSelectedIndex(0, false);
            _updating_controls = false;
            _search_elapsed = -1.0f;
            _material_offset = 0u;
            ClearMaterialSelection();
            _materials_dirty = _detailed_supported && _snapshot_revision != 0u;
        }

        void RefreshViewControls()
        {
            for (i32 index = 0; index < 3; ++index)
                _tabs[index]->SetInteractiveEnabled(index == 2 || _detailed_supported || _snapshot_revision == 0u);
            _analysis_mode->SetInteractiveEnabled(_detailed_supported && !_busy);
            _analysis_mode->SetVisibility(_detailed_supported ? EVisibility::kVisible : EVisibility::kCollapsed);
            _inspect_scene->SetVisibility(_detailed_supported ? EVisibility::kVisible : EVisibility::kCollapsed);
        }

        void StartTreeLoad()
        {
            if (_snapshot_revision == 0u || _analysis_revision == _snapshot_revision || _pending || _failed_revision == _snapshot_revision)
                return;
            _pending = MakeScope<AnalysisTree>();
            _pending->_atlas = _atlas;
            _next_offset = 0u;
            _loading_revision = _snapshot_revision;
        }

        void SelectTab(i32 tab)
        {
            if (tab < 0 || tab > 2 || (_snapshot_revision != 0u && !_detailed_supported && tab != 2))
                return;
            _tab = tab;
            for (i32 index = 0; index < 3; ++index)
            {
                _hosts[index]->SetVisibility(index == tab ? EVisibility::kVisible : EVisibility::kCollapsed);
                _tabs[index]->SetStyleId(index == tab ? "Primary" : "Editor.ToolbarButtonOutlined");
            }
            if (tab == 2)
                StartTreeLoad();
            else if (tab == 1 && _material_records.empty())
                _materials_dirty = _detailed_supported && _snapshot_revision != 0u;
        }

        void ResolveSceneJump()
        {
            if (_jump_row == 0u || _analysis_revision != _snapshot_revision)
                return;
            if (!_model->IsValid(_jump_row))
            {
                _message->SetText("This reference is not represented by a current Scene row.");
                _jump_row = 0u;
                return;
            }
            _tree->ExpandParents(_jump_row);
            _tree->SetSelectedItem(_jump_row);
            _tree->ScrollItemIntoView(_jump_row, true);
            _jump_row = 0u;
        }

        void ShowSelection()
        {
            const auto *row = _model->Find(_tree->GetSelectedItem());
            _inspect_scene->SetInteractiveEnabled(_detailed_supported && row != nullptr && !row->_material_id.empty());
            if (row == nullptr)
            {
                _details->SetText("Select a mesh, material or texture for its route, reason and path.");
                return;
            }
            String text = std::format("{}: {}", row->_kind, row->_name);
            if (row->_kind == "material")
                text += std::format("\nRoute: {}", BakeLabel(row->_bake_status));
            if (!row->_details.empty())
                text += "\n" + row->_details;
            if (!row->_reason.empty())
                text += "\nReason: " + row->_reason;
            if (!row->_path.empty())
                text += "\nPath: " + row->_path;
            _details->SetText(text);
        }

        void Submit(bool sync)
        {
            auto policy = AutomationPermissionSet::With(EAutomationPermission::kExternalEffect);
            if (sync)
                policy.Grant(EAutomationPermission::kSafeWrite).Grant(EAutomationPermission::kDestructiveWrite);
            // The native button click grants only this one invocation; no policy is retained.
            AutomationObject arguments;
            if (sync)
                arguments.emplace("mode", AutomationValue(_selected_mode_index == 1 ? "preview" : "full"));
            const auto result = Invoke(sync ? "blender_link.sync" : "blender_link.analyze", arguments, policy);
            _local_error = result._success ? String{} : result._error._message;
            _message->SetText(_local_error);
            if (result._success && !sync)
                ClearAnalysis();
            PollStatus();
        }

        void SaveAssets()
        {
            if (!_can_save_assets || _busy)
                return;
            const auto result = Invoke("blender_link.save_assets", {}, AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
            _local_error = result._success ? String{} : result._error._message;
            _message->SetText(_local_error);
            PollStatus();
        }

        void RefreshModeControls()
        {
            const bool preview = _selected_mode_index == 1;
            _sync_mode->SetInteractiveEnabled(!_busy);
            _analyze->SetInteractiveEnabled(_can_analyze);
            _sync->SetInteractiveEnabled(_can_sync && (!preview || _sync_modes_supported));
            _save_assets->SetInteractiveEnabled(_can_save_assets && !_busy);
            String hint = preview ? "Quick Preview: no material baking; approximate materials. World lighting/background retained. Next explicit Sync only."
                                  : "Full Transfer: preserves the existing material quality. Applies to the next explicit Sync only.";
            if (preview && _connected && !_sync_modes_supported)
                hint += " This add-on does not support Quick Preview. Select Full Transfer or update the add-on.";
            _mode_hint->SetText(hint);
            const char *mode = _reported_mode == "preview" ? "Quick Preview" : _reported_mode == "full" ? "Full Transfer" : nullptr;
            if (mode == nullptr)
                _mode_status->SetText("No active or successful Sync.");
            else if (_reported_mode_state == "active")
                _mode_status->SetText(std::format("Active Sync: {}", mode));
            else if (_reported_mode_state == "last_successful")
                _mode_status->SetText(std::format("Last successful Sync: {}", mode));
            else
                _mode_status->SetText(std::format("Reported Sync mode: {}", mode));
            RefreshViewControls();
        }

        void FailAnalysis(const String &error)
        {
            _failed_revision = _loading_revision;
            _loading_revision = 0u;
            _pending.reset();
            _local_error = error;
            _message->SetText("Analysis unavailable: " + error);
        }

        void PollStatus()
        {
            auto *registry = Registry();
            if (registry == nullptr || !registry->Contains("blender_link.status"))
            {
                if (_available)
                    ClearAnalysis();
                _available = false;
                _can_analyze = _can_sync = _can_save_assets = _connected = _sync_modes_supported = _busy = false;
                _reported_mode.clear();
                _reported_mode_state.clear();
                RefreshModeControls();
                _status->SetText("Unavailable - Blender Link plugin is not loaded.");
                _persistence_status->SetText("Asset status unavailable.");
                _summary->SetText("");
                _message->SetText(_local_error);
                return;
            }
            if (!_available || _registry_revision != registry->Revision())
            {
                ClearAnalysis();
                _status_revision = 0u;
                _registry_revision = registry->Revision();
            }
            _available = true;
            const auto result = Invoke("blender_link.status", {}, AutomationPermissionSet::ReadOnly());
            if (!result._success || !result._data.IsObject())
            {
                ClearAnalysis();
                _status_revision = 0u;
                _can_analyze = _can_sync = _can_save_assets = _connected = _sync_modes_supported = _busy = false;
                _reported_mode.clear();
                _reported_mode_state.clear();
                RefreshModeControls();
                _status->SetText("Unavailable - Blender Link status query failed.");
                _persistence_status->SetText("Asset status unavailable.");
                _message->SetText(result._success ? "Invalid status response." : result._error._message);
                return;
            }
            const auto &status = result._data.AsObject();
            const String state = ReadStringMember(status, "state", "disconnected");
            const bool connected = ReadBoolMember(status, "connected");
            const bool supported = ReadBoolMember(status, "control_supported");
            const bool saving = ReadBoolMember(status, "saving");
            const bool busy = state == "analyzing" || state == "syncing" || saving;
            _connected = connected;
            _busy = busy;
            _sync_modes_supported = supported && ReadBoolMember(status, "sync_modes_supported");
            _reported_mode = ReadStringMember(status, "sync_mode");
            _reported_mode_state = ReadStringMember(status, "sync_mode_state");
            _can_analyze = connected && supported && !busy && registry->Contains("blender_link.analyze");
            _can_sync = connected && supported && !busy && registry->Contains("blender_link.sync");
            _can_save_assets = !busy && ReadBoolMember(status, "can_save_assets") && registry->Contains("blender_link.save_assets");
            const String save_error = ReadStringMember(status, "save_error");
            _persistence_status->SetText(std::format("{} | {} pending assets", saving ? "Saving assets" : "Assets",
                ReadUnsigned(status, "pending_assets")));
            _persistence_status->SetTooltip(save_error.empty() ? "Assets are saved when Save Assets is called." : save_error);
            if (!save_error.empty())
                _message->SetText("Asset save failed: " + save_error);
            RefreshModeControls();
            const u64 revision = ReadUnsigned(status, "revision");
            if (_status_revision != revision || _status_revision == 0u)
            {
                _status_revision = revision;
                _status->SetText(std::format("{}{}", state, connected && !supported ? " - manual control is unsupported by this add-on" : ""));
                const auto scene_name = ReadStringMember(status, "scene_name");
                _summary->SetText(std::format("{} | Analysis #{}", scene_name, ReadUnsigned(status, "analysis_revision")));
                _summary->SetTooltip(std::format("Scene: {}\nLegacy tree rows: {} | mesh/prototypes {} | material slots {} | source/planned texture rows {}",
                    scene_name, ReadUnsigned(status, "row_count"), ReadUnsigned(status, "mesh_count"), ReadUnsigned(status, "material_count"),
                    ReadUnsigned(status, "texture_count")));
                const String error = ReadStringMember(status, "error");
                _message->SetText(!_local_error.empty() ? _local_error : !error.empty() ? error : ReadStringMember(status, "message"));
            }
            const u64 analysis_revision = ReadUnsigned(status, "analysis_revision");
            if (!connected || state == "failed" || state == "analyzing" || analysis_revision == 0u)
            {
                if (_snapshot_revision != 0u || _pending != nullptr)
                    ClearAnalysis();
                return;
            }
            if (analysis_revision != _snapshot_revision && analysis_revision != _failed_revision)
            {
                ClearAnalysis();
                const u64 row_count = ReadUnsigned(status, "row_count");
                if (row_count > kMaxRows)
                {
                    _loading_revision = analysis_revision;
                    FailAnalysis("Analysis exceeds the 200000 row limit.");
                    return;
                }
                _expected_rows = static_cast<u32>(row_count);
                _snapshot_revision = analysis_revision;
                _detailed_supported = ReadBoolMember(status, "detailed_analysis_supported")
                    && registry->Contains("blender_link.analysis_summary") && registry->Contains("blender_link.query_materials")
                    && registry->Contains("blender_link.inspect_material") && registry->Contains("blender_link.query_material_references");
                _overview_dirty = _detailed_supported;
                if (_detailed_supported)
                    SelectTab(0);
                else
                {
                    SelectTab(2);
                    _message->SetText("Detailed analysis unavailable for this add-on/plugin. The existing Scene tree remains available.");
                }
                RefreshViewControls();
            }
        }

        void LoadPage()
        {
            if (_pending == nullptr || _tab != 2)
                return;
            const auto *registry = Registry();
            if (registry == nullptr || registry->Revision() != _registry_revision)
            {
                // A reloaded plugin may restart its snapshot revision counter. Never append its page to the old owner model.
                ClearAnalysis();
                PollStatus();
                return;
            }
            AutomationObject arguments;
            arguments.emplace("offset", AutomationValue(_next_offset));
            arguments.emplace("limit", AutomationValue(kPageSize));
            arguments.emplace("analysis_revision", AutomationValue(_loading_revision));
            const auto result = Invoke("blender_link.analysis", arguments, AutomationPermissionSet::ReadOnly());
            if (!result._success || !result._data.IsObject())
            {
                FailAnalysis(result._success ? "Invalid analysis response." : result._error._message);
                return;
            }
            const auto &page = result._data.AsObject();
            const auto rows = page.find("rows");
            const auto more = page.find("has_more");
            if (ReadUnsigned(page, "analysis_revision") != _loading_revision || rows == page.end() || !rows->second.IsArray() ||
                rows->second.AsArray().size() > kPageSize || more == page.end() || !more->second.IsBool())
            {
                FailAnalysis("Analysis revision or page format changed.");
                return;
            }
            for (const auto &row : rows->second.AsArray())
            {
                if (!row.IsObject() || !_pending->Add(row.AsObject()))
                {
                    FailAnalysis("Analysis contains invalid or duplicate tree rows.");
                    return;
                }
            }
            const u64 next = ReadUnsigned(page, "next_offset");
            if (next != _next_offset + rows->second.AsArray().size() || next > _expected_rows ||
                (more->second.AsBool() && next <= _next_offset))
            {
                FailAnalysis("Analysis page offsets are inconsistent.");
                return;
            }
            _next_offset = static_cast<u32>(next);
            _message->SetText(std::format("Loading analysis: {} / {} rows", _next_offset, _expected_rows));
            if (more->second.AsBool())
                return;
            if (_next_offset != _expected_rows || !_pending->Validate())
            {
                FailAnalysis("Analysis is incomplete or has invalid parent relationships.");
                return;
            }
            _tree->SetDataSource(nullptr);
            _tree->ClearExpansionState();
            _tree->ClearSelection(false);
            _model = std::move(_pending);
            _analysis_revision = _loading_revision;
            _loading_revision = 0u;
            _tree->SetDataSource(_model.get());
            _message->SetText(std::format("Analysis ready - {} rows. Planned texture paths do not imply files exist.", _expected_rows));
            ShowSelection();
            ResolveSceneJump();
        }
    };

    BlenderLinkWindow::BlenderLinkWindow() : DockWindow("BlenderLink", {520.0f, 620.0f}), _impl(MakeScope<Impl>())
    {
        _content_root->AddChild(_impl->_root);
        Fill(_impl->_root.get());
    }

    BlenderLinkWindow::~BlenderLinkWindow() = default;

    void BlenderLinkWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (_content_widget != nullptr && _content_widget->_visibility != EVisibility::kVisible)
        {
            _impl->_was_hidden = true;
            return;
        }
        _content_widget->SetTextureCacheStaticImage(_impl->_atlas);
        if (const auto *theme = UIManager::Get() != nullptr ? UIManager::Get()->GetTheme() : nullptr;
            theme != nullptr && theme->Revision() != _impl->_theme_revision)
        {
            _impl->_theme_revision = theme->Revision();
            _impl->_tree->RefreshVisibleRowPresentations();
        }
        _impl->_poll_elapsed += dt;
        if (_impl->_was_hidden || _impl->_poll_elapsed >= 0.5f)
        {
            _impl->_was_hidden = false;
            _impl->_poll_elapsed = 0.0f;
            _impl->PollStatus();
        }
        _impl->LoadPage();
        _impl->UpdateViews(dt);
    }
}
