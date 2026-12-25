#include "Framework/Common/StringUtils.h"
#include "Widgets/SceneSettingsWindow.h"
#include "UI/Style/UITheme.h"

#include "Common/SceneStreamingAuthoring.h"
#include "Common/Selection.h"
#include "Common/Undo.h"
#include "Automation/AutomationCommand.h"
#include "Framework/Common/AssetSystem.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Scene.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Widget.h"
#include "UI/Element/UITableElement.h"
#include "UI/UIFramework.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>
#include <tuple>

namespace Ailu::Editor
{
    using namespace SceneManagement;
    using namespace UI;

    namespace
    {
        inline constexpr f32 kRowHeight = 28.0f;
        inline constexpr f32 kLabelWidth = 150.0f;
        inline constexpr f32 kRefreshInterval = 0.2f;

        void SetFill(UIElement *element, f32 height = 0.0f)
        {
            element->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, height > 0.0f ? ESizePolicy::kFixed : ESizePolicy::kFill);
            if (height > 0.0f)
                element->GetSlotAs<LinearSlot>().Size({0.0f, height});
        }

        const char *PolicyName(EEntityStreamingPolicy policy)
        {
            switch (policy)
            {
                case EEntityStreamingPolicy::kInherit: return "Inherit";
                case EEntityStreamingPolicy::kAlwaysLoaded: return "Always Loaded";
                case EEntityStreamingPolicy::kDistance: return "Distance";
                case EEntityStreamingPolicy::kManual: return "Manual";
                default: return "Invalid";
            }
        }

        i32 PolicyIndex(EEntityStreamingPolicy policy, bool allow_inherit)
        {
            if (policy == EEntityStreamingPolicy::kInherit)
                return allow_inherit ? 0 : 0;
            return static_cast<i32>(policy) + (allow_inherit ? 0 : 1);
        }

        EEntityStreamingPolicy PolicyAt(i32 index, bool allow_inherit)
        {
            static constexpr EEntityStreamingPolicy kInherited[] = {
                EEntityStreamingPolicy::kInherit, EEntityStreamingPolicy::kAlwaysLoaded,
                EEntityStreamingPolicy::kDistance, EEntityStreamingPolicy::kManual};
            static constexpr EEntityStreamingPolicy kDefaultOnly[] = {
                EEntityStreamingPolicy::kAlwaysLoaded, EEntityStreamingPolicy::kDistance, EEntityStreamingPolicy::kManual};
            if (allow_inherit)
                return index >= 0 && index < 4 ? kInherited[index] : EEntityStreamingPolicy::kInherit;
            return index >= 0 && index < 3 ? kDefaultOnly[index] : EEntityStreamingPolicy::kAlwaysLoaded;
        }

        String PolicySourceName(EStreamingPolicySource source)
        {
            switch (source)
            {
                case EStreamingPolicySource::kScene: return "Scene default";
                case EStreamingPolicySource::kConfigurationGroup: return "Configuration group";
                case EStreamingPolicySource::kEntityOverride: return "Entity override";
                case EStreamingPolicySource::kRequiredResident: return "Required resident";
                default: return "Unknown";
            }
        }

        bool ReadFloat(InputBlock *input, f32 &value)
        {
            if (input == nullptr)
                return false;
            const auto parsed = StringUtils::ParseFloat(input->GetContent());
            if (!parsed.has_value() || !std::isfinite(*parsed))
                return false;
            value = *parsed;
            return true;
        }

        bool ReadCount(InputBlock *input, u32 &value)
        {
            if (input == nullptr)
                return false;
            const String content = StringUtils::Trim(input->GetContent());
            u64 parsed = 0u;
            const auto result = std::from_chars(content.data(), content.data() + content.size(), parsed);
            if (result.ec != std::errc{} || result.ptr != content.data() + content.size() || parsed == 0u || parsed > 1000000u)
                return false;
            value = static_cast<u32>(parsed);
            return true;
        }
    }

    struct SceneSettingsWindow::Impl
    {
        struct RootRows final : TableDataSource
        {
            const Vector<SceneStreamingRootView> *_roots = nullptr;
            const Vector<Guid> *_selected = nullptr;

            i32 GetRowCount() const override { return _roots == nullptr ? 0 : static_cast<i32>(_roots->size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (_roots == nullptr || row < 0 || static_cast<size_t>(row) >= _roots->size())
                    return {};
                const auto &root = (*_roots)[static_cast<size_t>(row)];
                switch (column)
                {
                    case 0:
                    {
                        const bool selected = _selected != nullptr &&
                            std::find(_selected->begin(), _selected->end(), root._root_guid) != _selected->end();
                        return String(selected ? "[x] " : "[ ] ") +
                            (root._name.empty() ? root._root_guid.ToString() : root._name);
                    }
                    case 1: return PolicyName(root._effective_policy);
                    case 2: return root._configuration_group_name.empty() ? PolicySourceName(root._policy_source) : root._configuration_group_name;
                    case 3: return std::to_string(root._entity_count);
                    default: return {};
                }
            }
        };

        struct ConfigurationRows final : TableDataSource
        {
            const Vector<SceneStreamingConfigurationGroup> *_groups = nullptr;
            const Guid *_selected = nullptr;

            i32 GetRowCount() const override { return _groups == nullptr ? 0 : static_cast<i32>(_groups->size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (_groups == nullptr || row < 0 || static_cast<size_t>(row) >= _groups->size())
                    return {};
                const auto &group = (*_groups)[static_cast<size_t>(row)];
                switch (column)
                {
                    case 0: return String(_selected != nullptr && *_selected == group._guid ? "• " : "") + group._name;
                    case 1: return PolicyName(group._settings.Policy());
                    case 2: return std::to_string(group._root_guids.size());
                    default: return {};
                }
            }
        };

        Ref<Border> _root = MakeRef<Border>();
        VerticalBox *_layout = nullptr;
        Text *_scene_status = nullptr;
        Text *_status = nullptr;
        Text *_selection_status = nullptr;
        Text *_root_details = nullptr;
        Text *_validation = nullptr;
        UITableElement *_group_rows = nullptr;
        UITableElement *_root_rows = nullptr;
        Vector<Button *> _authoring_buttons;
        RootRows _root_data;
        ConfigurationRows _group_data;
        CheckBox *_enabled = nullptr;
        Dropdown *_default_policy = nullptr;
        InputBlock *_scene_load_distance = nullptr;
        InputBlock *_scene_unload_distance = nullptr;
        InputBlock *_max_concurrent = nullptr;
        InputBlock *_max_create = nullptr;
        InputBlock *_max_destroy = nullptr;
        InputBlock *_budget_ms = nullptr;
        InputBlock *_scan_interval = nullptr;
        InputBlock *_group_name = nullptr;
        Dropdown *_group_policy = nullptr;
        InputBlock *_group_load_distance = nullptr;
        InputBlock *_group_unload_distance = nullptr;
        Dropdown *_override_policy = nullptr;
        InputBlock *_override_load_distance = nullptr;
        InputBlock *_override_unload_distance = nullptr;
        Vector<Guid> _selected_roots;
        Vector<SceneStreamingRootView> _root_views;
        Guid _selected_group_guid;
        SceneStreamingAuthoredState _state;
        std::weak_ptr<SceneLifetimeReference> _scene_lifetime;
        bool _has_scene = false;
        ObjectId _scene_id;
        u64 _authoring_revision = 0u;
        u64 _scene_non_streaming_structure_revision = 0u;
        u64 _scene_edit_revision = 0u;
        f32 _refresh_elapsed = 0.0f;
        String _last_error;
        u32 _history_subscription = 0u;
        u64 _asset_reload_listener = 0u;
        bool _asset_reloaded = false;
        bool _was_hidden = false;
        bool _preserve_root_selection = false;
        bool _group_distances_touched = false;
        bool _override_distances_touched = false;
        SceneSettingsWindow::Metrics _metrics;

        Impl()
        {
            Build();
            _history_subscription = EditorCommandManager::Get().BeforeHistoryChange().Subscribe([this]() { ReleaseFocusedInput(); });
            if (auto *assets = AssetSystem::TryGet())
                _asset_reload_listener = assets->AddAssetReloadedListener([this](const Guid &) { _asset_reloaded = true; });
            Refresh(true);
        }

        ~Impl()
        {
            if (_asset_reload_listener != 0u)
            {
                if (auto *assets = AssetSystem::TryGet())
                    assets->RemoveAssetReloadedListener(_asset_reload_listener);
                _asset_reload_listener = 0u;
            }
            if (_history_subscription != 0u)
            {
                EditorCommandManager::Get().BeforeHistoryChange().Unsubscribe(_history_subscription);
                _history_subscription = 0u;
            }
            if (_root->GetParent() != nullptr)
                _root->GetParent()->RemoveChild(_root.get());
            _group_rows->SetDataSource(nullptr);
            _root_rows->SetDataSource(nullptr);
            _root->ClearChildren();
        }

        void Build()
        {
            _root->Name("SceneSettings.Root");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(8.0f));
            auto *scroll = _root->AddChild<ScrollView>();
            SetFill(scroll);
            _layout = scroll->AddChild<VerticalBox>();
            _layout->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _layout->SetPadding(Padding(4.0f));

            _scene_status = _layout->AddChild<Text>("Scene Settings requires an open Edit Scene.");
            _scene_status->Name("SceneSettings.Scene.Status");
            _scene_status->SetAutoWrap(true);
            _scene_status->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0.0f, 2.0f, 0.0f, 8.0f));

            AddSectionTitle("Scene Streaming");
            _enabled = AddCheckBox("Enable streaming");
            _enabled->Name("SceneSettings.Scene.Enabled");
            _default_policy = AddDropdown("Default policy", {"Always Loaded", "Distance", "Manual"});
            _default_policy->Name("SceneSettings.Scene.DefaultPolicy");
            _scene_load_distance = AddInput("Default load distance");
            _scene_load_distance->Name("SceneSettings.Scene.LoadDistance");
            _scene_unload_distance = AddInput("Default unload distance");
            _scene_unload_distance->Name("SceneSettings.Scene.UnloadDistance");
            _max_concurrent = AddInput("Concurrent groups");
            _max_concurrent->Name("SceneSettings.Scene.MaxConcurrentGroups");
            _max_create = AddInput("Create entities / frame");
            _max_create->Name("SceneSettings.Scene.MaxCreatePerFrame");
            _max_destroy = AddInput("Destroy entities / frame");
            _max_destroy->Name("SceneSettings.Scene.MaxDestroyPerFrame");
            _budget_ms = AddInput("Integration budget ms");
            _budget_ms->Name("SceneSettings.Scene.IntegrationBudget");
            _scan_interval = AddInput("Scan interval s");
            _scan_interval->Name("SceneSettings.Scene.ScanInterval");
            auto *apply_scene = AddButton("Apply Scene Defaults");
            apply_scene->OnMouseClick() += [this](UIEvent &event) { ApplySceneDefaults(); event._is_handled = true; };
            auto *validate = AddButton("Validate Streaming");
            validate->OnMouseClick() += [this](UIEvent &event) { Validate(); event._is_handled = true; };
            auto *rebuild_all = AddButton("Rebuild All Distance Bounds");
            rebuild_all->OnMouseClick() += [this](UIEvent &event) { RebuildAllBounds(); event._is_handled = true; };
            _validation = AddInfo("Validation and bounds diagnostics appear here.");

            AddSectionTitle("Configuration Groups");
            _selection_status = AddInfo("No roots selected.");
            auto *use_scene_selection = AddButton("Use Scene Selection");
            use_scene_selection->OnMouseClick() += [this](UIEvent &event) { UseSceneSelection(); event._is_handled = true; };
            _group_name = AddInput("New group name");
            _group_name->Name("SceneSettings.Groups.Name");
            _group_name->SetPlaceholder("e.g. North district");
            _group_policy = AddDropdown("Group policy", {"Inherit", "Always Loaded", "Distance", "Manual"});
            _group_policy->Name("SceneSettings.Groups.Policy");
            _group_load_distance = AddInput("Group load distance");
            _group_load_distance->Name("SceneSettings.Groups.LoadDistance");
            _group_unload_distance = AddInput("Group unload distance");
            _group_unload_distance->Name("SceneSettings.Groups.UnloadDistance");
            _group_load_distance->SetPlaceholder("blank = inherit Scene distances");
            _group_unload_distance->SetPlaceholder("blank = inherit Scene distances");
            _group_load_distance->_on_content_changed += [this](const String &) { _group_distances_touched = true; };
            _group_unload_distance->_on_content_changed += [this](const String &) { _group_distances_touched = true; };
            auto *create_group = AddButton("Create Group From Selected Roots");
            create_group->OnMouseClick() += [this](UIEvent &event) { CreateGroupFromSelected(); event._is_handled = true; };
            _group_rows = _layout->AddChild<UITableElement>();
            _group_rows->Name("SceneSettings.Groups.Table");
            SetFill(_group_rows, 116.0f);
            _group_rows->GetStyleOverride().SetRowHeight(24.0f);
            _group_rows->GetStyleOverride().SetFontSize(11.5f);
            for (const auto &[name, width, stretch] : Vector<std::tuple<String, f32, bool>>{{"Group", 240.0f, true},
                     {"Policy", 110.0f, false}, {"Roots", 64.0f, false}})
            {
                TableColumn column;
                column._name = name;
                column._width = width;
                column._stretch = stretch;
                _group_rows->AddColumn(column);
            }
            _group_data._groups = &_state._groups;
            _group_data._selected = &_selected_group_guid;
            _group_rows->SetDataSource(&_group_data);
            _group_rows->_on_selection_changed += [this](i32 row) { SelectGroupRow(row); };
            auto *update_group = AddButton("Update Selected Group Settings");
            update_group->OnMouseClick() += [this](UIEvent &event) { UpdateSelectedGroupSettings(); event._is_handled = true; };
            auto *add_roots = AddButton("Add Selected Roots To Group");
            add_roots->OnMouseClick() += [this](UIEvent &event) { ChangeGroupMembership(true); event._is_handled = true; };
            auto *remove_roots = AddButton("Remove Selected Roots From Group");
            remove_roots->OnMouseClick() += [this](UIEvent &event) { ChangeGroupMembership(false); event._is_handled = true; };
            auto *delete_group = AddButton("Delete Selected Group");
            delete_group->OnMouseClick() += [this](UIEvent &event) { DeleteSelectedGroup(); event._is_handled = true; };

            AddSectionTitle("Root Overrides");
            AddInfo("Select a root row or use Scene Selection. Children resolve to their atomic top-level root.");
            _root_rows = _layout->AddChild<UITableElement>();
            _root_rows->Name("SceneSettings.RootOverrides.Table");
            SetFill(_root_rows, 220.0f);
            _root_rows->SetMultiSelectEnabled(true);
            _root_rows->SetHorizontalScrollEnabled(true);
            _root_rows->GetStyleOverride().SetRowHeight(24.0f);
            _root_rows->GetStyleOverride().SetFontSize(11.5f);
            for (const auto &[name, width, stretch] : Vector<std::tuple<String, f32, bool>>{{"Root", 210.0f, true},
                     {"Effective", 105.0f, false}, {"Source / group", 170.0f, true}, {"Members", 66.0f, false}})
            {
                TableColumn column;
                column._name = name;
                column._width = width;
                column._stretch = stretch;
                _root_rows->AddColumn(column);
            }
            _root_data._roots = &_root_views;
            _root_data._selected = &_selected_roots;
            _root_rows->SetDataSource(&_root_data);
            _root_rows->_on_selection_changed += [this](i32) { UpdateRootSelectionFromTable(); };
            _root_details = AddInfo("Select roots to inspect policy source, fallback reason, and baked bounds.");
            _override_policy = AddDropdown("Policy override", {"Inherit", "Always Loaded", "Distance", "Manual"});
            _override_policy->Name("SceneSettings.RootOverrides.Policy");
            _override_load_distance = AddInput("Override load distance");
            _override_load_distance->Name("SceneSettings.RootOverrides.LoadDistance");
            _override_unload_distance = AddInput("Override unload distance");
            _override_unload_distance->Name("SceneSettings.RootOverrides.UnloadDistance");
            _override_load_distance->SetPlaceholder("blank = keep each root's radius");
            _override_unload_distance->SetPlaceholder("blank = keep each root's radius");
            _override_load_distance->_on_content_changed += [this](const String &) { _override_distances_touched = true; };
            _override_unload_distance->_on_content_changed += [this](const String &) { _override_distances_touched = true; };
            auto *apply_override = AddButton("Apply To Selected Roots");
            apply_override->OnMouseClick() += [this](UIEvent &event) { ApplyRootOverride(); event._is_handled = true; };
            auto *clear_override = AddButton("Reset Selected Roots To Inherit");
            clear_override->OnMouseClick() += [this](UIEvent &event) { ResetRootOverrides(); event._is_handled = true; };

            _status = AddInfo("");
            _status->SetFontRole(EUIFontRole::kMonospace);
        }

        void AddSectionTitle(const String &title)
        {
            auto *text = _layout->AddChild<Text>(title);
            text->SetFontRole(EUIFontRole::kMonospace);
            text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0.0f, 10.0f, 0.0f, 3.0f));
        }

        CheckBox *AddCheckBox(const String &label)
        {
            auto *row = _layout->AddChild<HorizontalBox>();
            SetFill(row, kRowHeight);
            row->AddChild<Text>(label)->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *check = row->AddChild<CheckBox>();
            check->SetSwitchAppearance(true);
            check->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kAuto, ESizePolicy::kFixed).Size({0.0f, 24.0f});
            return check;
        }

        Dropdown *AddDropdown(const String &label, Vector<String> options)
        {
            auto *row = _layout->AddChild<HorizontalBox>();
            SetFill(row, kRowHeight);
            row->AddChild<Text>(label)->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill)
                .Size({kLabelWidth, 0.0f});
            auto *dropdown = row->AddChild<Dropdown>(options);
            auto *ui_manager = UIManager::Get();
            const auto *theme = ui_manager != nullptr ? ui_manager->GetTheme() : nullptr;
            dropdown->SetStyleId(theme != nullptr && theme->FindButtonStyle("Editor.PropertyDropdown") != nullptr
                ? "Editor.PropertyDropdown" : "Editor.ToolbarButtonOutlined");
            dropdown->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill).Margin(Padding(4.0f, 2.0f, 0.0f, 2.0f));
            return dropdown;
        }

        InputBlock *AddInput(const String &label)
        {
            auto *row = _layout->AddChild<HorizontalBox>();
            SetFill(row, kRowHeight);
            row->AddChild<Text>(label)->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFill)
                .Size({kLabelWidth, 0.0f});
            auto *input = row->AddChild<InputBlock>();
            input->SetCommitLogEnabled(false);
            ApplyEditorInputStyle(input);
            input->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill).Margin(Padding(4.0f, 2.0f, 0.0f, 2.0f));
            return input;
        }

        Button *AddButton(const String &label)
        {
            auto *button = _layout->AddChild<Button>(label);
            button->SetStyleId("Editor.ToolbarButtonOutlined");
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 26.0f})
                .Margin(Padding(0.0f, 2.0f, 0.0f, 2.0f));
            _authoring_buttons.push_back(button);
            return button;
        }

        Text *AddInfo(const String &text)
        {
            auto *info = _layout->AddChild<Text>(text);
            info->SetAutoWrap(true);
            info->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0.0f, 2.0f, 0.0f, 2.0f));
            return info;
        }

        void SetStatus(const String &message)
        {
            _last_error = message;
            if (_status != nullptr)
                _status->SetText(message, false);
        }

        bool IsEditable(Scene *scene) const
        {
            return scene != nullptr && SceneStreamingAuthoring::IsEditable(*scene);
        }

        Scene *CurrentScene() const
        {
            return SceneMgr::Get().ActiveScene();
        }

        void ReleaseFocusedInput()
        {
            auto *ui = UIManager::Get();
            UIElement *focused = ui == nullptr ? nullptr : ui->GetFocusedElement();
            if (focused == nullptr)
                return;
            for (UIElement *ancestor = focused; ancestor != nullptr; ancestor = ancestor->GetParent())
            {
                if (ancestor == _root.get())
                {
                    ui->ClearFocus(focused);
                    return;
                }
            }
        }

        void UseSceneSelection()
        {
            Scene *scene = CurrentScene();
            if (!IsEditable(scene))
            {
                SetStatus("Open an authored Edit Scene to edit streaming settings.");
                return;
            }
            Vector<Guid> selection;
            selection.reserve(Selection::SelectedEntities().size());
            for (const ECS::Entity entity : Selection::SelectedEntities())
                if (const Guid *guid = scene->FindEntityGuid(entity))
                    selection.push_back(*guid);
            Vector<Guid> roots;
            String error;
            if (!SceneStreamingAuthoring::ResolveSelectionRoots(*scene, selection, roots, &error))
            {
                SetStatus(error);
                return;
            }
            _selected_roots = std::move(roots);
            UpdateSelectionStatus();
            if (_root_views.empty())
                RefreshRootRows();
            else
            {
                _preserve_root_selection = true;
                _root_rows->Refresh();
                _preserve_root_selection = false;
            }
            UpdateRootDetails();
            SetStatus(std::format("Selected {} atomic root(s) from the Scene hierarchy.", _selected_roots.size()));
        }

        void UpdateSelectionStatus()
        {
            if (_selection_status != nullptr)
                _selection_status->SetText(std::format("{} atomic root(s) selected", _selected_roots.size()), false);
        }

        void Refresh(bool force)
        {
            ++_metrics._refresh_count;
            Scene *scene = CurrentScene();
            if (scene == nullptr)
            {
                _has_scene = false;
                _scene_lifetime.reset();
                _scene_id = {};
                _state = {};
                _selected_roots.clear();
                _selected_group_guid = Guid::EmptyGuid();
                _root_views.clear();
                _group_rows->Refresh();
                _root_rows->Refresh();
                _scene_status->SetText("Scene Settings requires an open Edit Scene.", false);
                _validation->SetText("No Scene is open.", false);
                UpdateSelectionStatus();
                UpdateRootDetails();
                SetEditableControls(false);
                _refresh_elapsed = 0.0f;
                return;
            }

            const bool changed_instance = scene->ID() != _scene_id ||
                scene->LifetimeReference().lock() != _scene_lifetime.lock();
            const bool changed_authoring = scene->StreamingAuthoringRevision() != _authoring_revision;
            const bool changed_structure = scene->NonStreamingStructureRevision() != _scene_non_streaming_structure_revision;
            const bool changed_asset = _asset_reloaded;
            _asset_reloaded = false;
            const bool is_editable = IsEditable(scene);
            if (changed_instance || force || changed_authoring)
            {
                ++_metrics._authoring_capture_count;
                if (!SceneStreamingAuthoring::CaptureState(*scene, _state, nullptr))
                    _state = {};
                _has_scene = true;
                _scene_id = scene->ID();
                _scene_lifetime = scene->LifetimeReference();
                _authoring_revision = scene->StreamingAuthoringRevision();
                _scene_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
                _scene_edit_revision = scene->EditRevision();
                if (changed_instance)
                    _selected_roots.clear();
                if (!_selected_group_guid.IsEmpty() && std::none_of(_state._groups.begin(), _state._groups.end(), [this](const auto &group)
                    { return group._guid == _selected_group_guid; }))
                    _selected_group_guid = Guid::EmptyGuid();
                SyncControls();
                RefreshGroupRows();
                RefreshRootRows();
                UpdateRootDetails();
            }
            else if (changed_structure || changed_asset ||
                     (!IsEditingInput() && scene->EditRevision() != _scene_edit_revision))
            {
                _scene_non_streaming_structure_revision = scene->NonStreamingStructureRevision();
                _scene_edit_revision = scene->EditRevision();
                RefreshRootRows();
                UpdateRootDetails();
            }
            _scene_status->SetText(std::format("{} | {} | {}", scene->Name(), scene->AssetGuid().ToString(),
                is_editable ? "Edit Scene" : scene->IsStreamingRuntime() ? "Streaming runtime (read only)" : "Read only"), false);
            SetEditableControls(is_editable);
            _refresh_elapsed = 0.0f;
        }

        bool IsEditingInput() const
        {
            auto *ui = UIManager::Get();
            UIElement *focused = ui == nullptr ? nullptr : ui->GetFocusedElement();
            for (UIElement *ancestor = focused; ancestor != nullptr; ancestor = ancestor->GetParent())
            {
                if (ancestor == _root.get())
                    return dynamic_cast<InputBlock *>(focused) != nullptr;
            }
            return false;
        }

        void SyncControls()
        {
            _group_distances_touched = false;
            _override_distances_touched = false;
            _enabled->SetChecked(_state._enabled, false);
            _default_policy->SetSelectedIndex(static_cast<i32>(_state._budget._default_policy), false);
            _scene_load_distance->SetContent(std::format("{:.2f}", _state._budget._default_load_distance), false);
            _scene_unload_distance->SetContent(std::format("{:.2f}", _state._budget._default_unload_distance), false);
            _max_concurrent->SetContent(std::to_string(_state._budget._max_concurrent_groups), false);
            _max_create->SetContent(std::to_string(_state._budget._max_entity_creations_per_frame), false);
            _max_destroy->SetContent(std::to_string(_state._budget._max_entity_destructions_per_frame), false);
            _budget_ms->SetContent(std::format("{:.3f}", _state._budget._integration_budget_ms), false);
            _scan_interval->SetContent(std::format("{:.3f}", _state._budget._scan_interval_seconds), false);
            SyncSelectedGroupDraft();
        }

        void SyncSelectedGroupDraft()
        {
            _group_distances_touched = false;
            const auto found = std::find_if(_state._groups.begin(), _state._groups.end(), [this](const auto &group)
            { return group._guid == _selected_group_guid; });
            if (found == _state._groups.end())
                return;
            _group_name->SetContent(found->_name, false);
            _group_policy->SetSelectedIndex(PolicyIndex(found->_settings.Policy(), true), false);
            if (found->_settings._use_scene_distances)
            {
                _group_load_distance->SetContent("", false);
                _group_unload_distance->SetContent("", false);
            }
            else
            {
                _group_load_distance->SetContent(std::format("{:.2f}", found->_settings._load_distance), false);
                _group_unload_distance->SetContent(std::format("{:.2f}", found->_settings._unload_distance), false);
            }
            _group_distances_touched = false;
            _override_distances_touched = false;
        }

        void SetEditableControls(bool enabled)
        {
            const bool scene_enabled = enabled && _has_scene;
            _enabled->SetInteractiveEnabled(scene_enabled);
            _default_policy->SetInteractiveEnabled(scene_enabled);
            for (InputBlock *input : {_scene_load_distance, _scene_unload_distance, _max_concurrent, _max_create,
                                      _max_destroy, _budget_ms, _scan_interval, _group_name, _group_load_distance,
                                      _group_unload_distance, _override_load_distance, _override_unload_distance})
                input->SetInteractiveEnabled(scene_enabled);
            _group_policy->SetInteractiveEnabled(scene_enabled);
            _override_policy->SetInteractiveEnabled(scene_enabled);
            _group_rows->SetInteractiveEnabled(scene_enabled);
            _root_rows->SetInteractiveEnabled(scene_enabled);
            for (Button *button : _authoring_buttons)
                button->SetInteractiveEnabled(scene_enabled);
        }

        void RefreshGroupRows()
        {
            _group_rows->Refresh();
            const auto selected = std::find_if(_state._groups.begin(), _state._groups.end(), [this](const auto &group)
            { return group._guid == _selected_group_guid; });
            if (selected != _state._groups.end())
                _group_rows->SetSelectedRow(static_cast<i32>(std::distance(_state._groups.begin(), selected)));
        }

        void SelectGroupRow(i32 row)
        {
            if (row < 0 || static_cast<size_t>(row) >= _state._groups.size())
                return;
            _selected_group_guid = _state._groups[static_cast<size_t>(row)]._guid;
            SyncSelectedGroupDraft();
        }

        void RefreshRootRows()
        {
            Vector<SceneStreamingRootView> roots;
            String error;
            Scene *scene = CurrentScene();
            const auto start_tp = std::chrono::steady_clock::now();
            ++_metrics._describe_roots_count;
            const bool described = scene != nullptr && SceneStreamingAuthoring::DescribeRoots(*scene, {}, roots, &error);
            _metrics._last_describe_roots_ms = std::chrono::duration<f64, std::milli>(
                std::chrono::steady_clock::now() - start_tp).count();
            if (!described)
            {
                _validation->SetText(error.empty() ? "No Scene roots available." : error, false);
                return;
            }
            _root_views = std::move(roots);
            _preserve_root_selection = true;
            _root_rows->Refresh();
            _root_rows->ClearSelection();
            _preserve_root_selection = false;
        }

        void UpdateRootSelectionFromTable()
        {
            if (_preserve_root_selection)
                return;
            _selected_roots.clear();
            for (const i32 row : _root_rows->GetSelectedRows())
                if (row >= 0 && static_cast<size_t>(row) < _root_views.size())
                    _selected_roots.push_back(_root_views[static_cast<size_t>(row)]._root_guid);
            UpdateSelectionStatus();
            UpdateRootDetails();
        }

        void UpdateRootDetails()
        {
            if (_root_details == nullptr)
                return;
            if (_selected_roots.empty())
            {
                _root_details->SetText("Select roots to inspect policy source, fallback reason, and baked bounds.", false);
                return;
            }
            String details;
            constexpr size_t kMaxDetails = 8u;
            const size_t detail_count = std::min(_selected_roots.size(), kMaxDetails);
            for (size_t index = 0u; index < detail_count; ++index)
            {
                const Guid &guid = _selected_roots[index];
                const auto found = std::find_if(_root_views.begin(), _root_views.end(), [&](const auto &root)
                { return root._root_guid == guid; });
                if (found == _root_views.end())
                    continue;
                if (!details.empty())
                    details += "\n";
                details += std::format("{} | {} via {} | {} members | bounds {}", found->_name,
                    PolicyName(found->_effective_policy), found->_configuration_group_name.empty()
                        ? PolicySourceName(found->_policy_source) : found->_configuration_group_name,
                    found->_entity_count, found->_bounds_valid ? "valid" : "missing");
                if (!found->_policy_reason.empty())
                    details += " | " + found->_policy_reason;
            }
            if (_selected_roots.size() > detail_count)
                details += std::format("\n... and {} more selected roots", _selected_roots.size() - detail_count);
            _root_details->SetText(std::move(details), false);
        }

        bool ReadSceneSettings(SceneStreamingAuthoredState &candidate)
        {
            f32 load_distance = 0.0f;
            f32 unload_distance = 0.0f;
            f32 budget_ms = 0.0f;
            f32 scan_interval = 0.0f;
            if (!ReadFloat(_scene_load_distance, load_distance) || !ReadFloat(_scene_unload_distance, unload_distance) ||
                !ReadFloat(_budget_ms, budget_ms) || !ReadFloat(_scan_interval, scan_interval) ||
                !ReadCount(_max_concurrent, candidate._budget._max_concurrent_groups) ||
                !ReadCount(_max_create, candidate._budget._max_entity_creations_per_frame) ||
                !ReadCount(_max_destroy, candidate._budget._max_entity_destructions_per_frame))
            {
                SetStatus("Enter finite distances and positive whole-number budgets.");
                return false;
            }
            candidate._enabled = _enabled->IsChecked();
            candidate._budget._default_policy = static_cast<u8>(PolicyAt(_default_policy->GetSelectedIndex(), false));
            candidate._budget._default_load_distance = load_distance;
            candidate._budget._default_unload_distance = unload_distance;
            candidate._budget._integration_budget_ms = budget_ms;
            candidate._budget._scan_interval_seconds = scan_interval;
            return SceneStreamingSystem::ValidateBudget(candidate._budget, &_last_error) || (SetStatus(_last_error), false);
        }

        bool Commit(SceneStreamingAuthoredState candidate, String success_message)
        {
            Scene *scene = CurrentScene();
            const auto snapshot_lifetime = _scene_lifetime.lock();
            if (scene == nullptr || scene->ID() != _scene_id || snapshot_lifetime == nullptr || snapshot_lifetime->_scene != scene ||
                scene->StreamingAuthoringRevision() != _authoring_revision)
            {
                Refresh(true);
                SetStatus("The active Scene settings changed. Review the refreshed values and apply again.");
                return false;
            }
            String error;
            if (!IsEditable(scene) || !SceneStreamingAuthoring::ValidateConfigurationGroups(
                    *scene, candidate._groups, &error, &candidate._budget))
            {
                SetStatus(error.empty() ? "Open an authored Edit Scene first." : error);
                return false;
            }
            auto command = SceneStreamingAuthoring::MakeNativeStateCommand(*scene, _state, candidate, &error);
            if (!command)
            {
                SetStatus(error.empty() ? "No settings changed." : error);
                return false;
            }
            const EditorCommandResult result = EditorCommandManager::Get().ExecuteCommand(std::move(command));
            if (!result._success)
            {
                SetStatus(result._message.empty() ? "Editor Undo rejected the streaming settings change." : result._message);
                return false;
            }
            Refresh(true);
            if (candidate._enabled && !scene->IsEditorStreaming())
                success_message += " Reopen this Scene to apply Editor residency; current roots stay loaded for Undo safety.";
            else if (!candidate._enabled && scene->IsEditorStreaming())
                success_message += " The Editor is loading all roots before returning to eager editing.";
            SetStatus(success_message);
            return true;
        }

        void ApplySceneDefaults()
        {
            SceneStreamingAuthoredState candidate = _state;
            if (!ReadSceneSettings(candidate))
                return;
            Commit(std::move(candidate), "Scene streaming defaults applied.");
        }

        void CreateGroupFromSelected()
        {
            if (_selected_roots.empty())
            {
                SetStatus("Select one or more top-level roots first.");
                return;
            }
            SceneStreamingAuthoredState candidate = _state;
            SceneStreamingConfigurationGroup group;
            group._guid = Guid::Generate();
            group._name = StringUtils::Trim(_group_name->GetContent());
            group._settings._policy = static_cast<u8>(PolicyAt(_group_policy->GetSelectedIndex(), true));
            if (group._settings.Policy() == EEntityStreamingPolicy::kDistance && _group_distances_touched &&
                     !ReadOptionalDistances(_group_load_distance, _group_unload_distance, group._settings))
                return;
            group._root_guids = _selected_roots;
            for (auto &existing_group : candidate._groups)
                std::erase_if(existing_group._root_guids, [this](const Guid &root_guid)
                { return std::find(_selected_roots.begin(), _selected_roots.end(), root_guid) != _selected_roots.end(); });
            candidate._groups.push_back(group);
            if (!Commit(std::move(candidate), std::format("Created configuration group '{}'.", group._name)))
                return;
            _selected_group_guid = group._guid;
            SyncSelectedGroupDraft();
            RefreshGroupRows();
        }

        bool ReadOptionalDistances(InputBlock *load_input, InputBlock *unload_input, EntityStreamingSettings &settings)
        {
            const String load_text = StringUtils::Trim(load_input->GetContent());
            const String unload_text = StringUtils::Trim(unload_input->GetContent());
            if (load_text.empty() && unload_text.empty())
            {
                settings._use_scene_distances = true;
                return true;
            }
            if (load_text.empty() || unload_text.empty())
            {
                SetStatus("Enter both load and unload distances, or leave both blank to inherit Scene distances.");
                return false;
            }
            f32 load = 0.0f;
            f32 unload = 0.0f;
            if (!ReadFloat(load_input, load) || !ReadFloat(unload_input, unload))
            {
                SetStatus("Enter finite load and unload distances.");
                return false;
            }
            settings._load_distance = load;
            settings._unload_distance = unload;
            settings._use_scene_distances = false;
            return true;
        }

        bool ReadRootDistancePair(f32 &load, f32 &unload, bool &has_values)
        {
            const String load_text = StringUtils::Trim(_override_load_distance->GetContent());
            const String unload_text = StringUtils::Trim(_override_unload_distance->GetContent());
            if (load_text.empty() && unload_text.empty())
            {
                has_values = false;
                return true;
            }
            if (load_text.empty() || unload_text.empty())
            {
                SetStatus("Enter both override distances, or leave both blank to preserve each root's radius.");
                return false;
            }
            const auto parsed_load = StringUtils::ParseFloat(load_text);
            const auto parsed_unload = StringUtils::ParseFloat(unload_text);
            if (!parsed_load || !parsed_unload || !std::isfinite(*parsed_load) || !std::isfinite(*parsed_unload))
            {
                SetStatus("Override distances must be finite numbers.");
                return false;
            }
            load = *parsed_load;
            unload = *parsed_unload;
            has_values = true;
            return true;
        }

        void UpdateSelectedGroupSettings()
        {
            auto candidate = _state;
            auto group = std::find_if(candidate._groups.begin(), candidate._groups.end(), [this](const auto &value)
            { return value._guid == _selected_group_guid; });
            if (group == candidate._groups.end())
            {
                SetStatus("Select a configuration group first.");
                return;
            }
            group->_name = StringUtils::Trim(_group_name->GetContent());
            group->_settings._policy = static_cast<u8>(PolicyAt(_group_policy->GetSelectedIndex(), true));
            if (group->_settings.Policy() == EEntityStreamingPolicy::kInherit)
                group->_settings._use_scene_distances = true;
            else if (group->_settings.Policy() == EEntityStreamingPolicy::kDistance && _group_distances_touched &&
                     !ReadOptionalDistances(_group_load_distance, _group_unload_distance, group->_settings))
                return;
            Commit(std::move(candidate), "Configuration group settings applied.");
        }

        void ChangeGroupMembership(bool add)
        {
            if (_selected_roots.empty())
            {
                SetStatus("Select one or more roots first.");
                return;
            }
            auto candidate = _state;
            auto group = std::find_if(candidate._groups.begin(), candidate._groups.end(), [this](const auto &value)
            { return value._guid == _selected_group_guid; });
            if (group == candidate._groups.end())
            {
                SetStatus("Select a configuration group first.");
                return;
            }
            if (add)
            {
                for (auto &other_group : candidate._groups)
                {
                    if (other_group._guid == _selected_group_guid)
                        continue;
                    std::erase_if(other_group._root_guids, [this](const Guid &root_guid)
                    { return std::find(_selected_roots.begin(), _selected_roots.end(), root_guid) != _selected_roots.end(); });
                }
                for (const Guid &root_guid : _selected_roots)
                    if (std::find(group->_root_guids.begin(), group->_root_guids.end(), root_guid) == group->_root_guids.end())
                        group->_root_guids.push_back(root_guid);
            }
            else
            {
                for (const Guid &root_guid : _selected_roots)
                {
                    const auto member = std::find(group->_root_guids.begin(), group->_root_guids.end(), root_guid);
                    if (member != group->_root_guids.end())
                        group->_root_guids.erase(member);
                }
            }
            Commit(std::move(candidate), add ? "Roots added to the configuration group." : "Roots removed from the configuration group.");
        }

        void DeleteSelectedGroup()
        {
            auto candidate = _state;
            const auto found = std::find_if(candidate._groups.begin(), candidate._groups.end(), [this](const auto &group)
            { return group._guid == _selected_group_guid; });
            if (found == candidate._groups.end())
            {
                SetStatus("Select a configuration group first.");
                return;
            }
            const String name = found->_name;
            candidate._groups.erase(found);
            if (!Commit(std::move(candidate), std::format("Deleted configuration group '{}'; its roots now follow their remaining overrides or Scene defaults.", name)))
                return;
            _selected_group_guid = Guid::EmptyGuid();
            RefreshGroupRows();
        }

        void ApplyRootOverride()
        {
            if (_selected_roots.empty())
            {
                SetStatus("Select one or more roots first.");
                return;
            }
            SceneStreamingAuthoredState candidate = _state;
            const EEntityStreamingPolicy policy = PolicyAt(_override_policy->GetSelectedIndex(), true);
            if (policy == EEntityStreamingPolicy::kInherit)
            {
                for (const Guid &root_guid : _selected_roots)
                {
                    auto existing = candidate._root_overrides.find(root_guid);
                    if (existing != candidate._root_overrides.end())
                    {
                        existing->second._policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
                        existing->second._use_scene_distances = true;
                        if (!existing->second._bounds_valid)
                            candidate._root_overrides.erase(existing);
                    }
                }
            }
            else
            {
                f32 load_distance = 0.0f;
                f32 unload_distance = 0.0f;
                bool has_distances = false;
                if (policy == EEntityStreamingPolicy::kDistance && _override_distances_touched &&
                    !ReadRootDistancePair(load_distance, unload_distance, has_distances))
                    return;
                for (const Guid &root_guid : _selected_roots)
                {
                    auto existing = candidate._root_overrides.find(root_guid);
                    EntityStreamingSettings settings = existing == candidate._root_overrides.end()
                        ? EntityStreamingSettings{} : existing->second;
                    settings._policy = static_cast<u8>(policy);
                    if (policy == EEntityStreamingPolicy::kDistance && _override_distances_touched && has_distances)
                    {
                        settings._load_distance = load_distance;
                        settings._unload_distance = unload_distance;
                        settings._use_scene_distances = false;
                    }
                    candidate._root_overrides.insert_or_assign(root_guid, settings);
                }
            }
            Commit(std::move(candidate), "Policy applied to selected roots.");
        }

        void ResetRootOverrides()
        {
            if (_selected_roots.empty())
            {
                SetStatus("Select one or more roots first.");
                return;
            }
            SceneStreamingAuthoredState candidate = _state;
            for (const Guid &root_guid : _selected_roots)
            {
                auto existing = candidate._root_overrides.find(root_guid);
                if (existing != candidate._root_overrides.end())
                {
                    existing->second._policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
                    existing->second._use_scene_distances = true;
                    if (!existing->second._bounds_valid)
                        candidate._root_overrides.erase(existing);
                }
            }
            Commit(std::move(candidate), "Selected roots now inherit their configuration group or Scene defaults.");
        }

        void Validate()
        {
            Scene *scene = CurrentScene();
            String error;
            const bool valid = scene != nullptr && SceneStreamingAuthoring::Validate(*scene, &error);
            _validation->SetText(valid ? "Streaming configuration is valid." : error, false);
        }

        void RebuildAllBounds()
        {
            Scene *scene = CurrentScene();
            String error;
            if (scene == nullptr || !IsEditable(scene))
            {
                SetStatus("Open an authored Edit Scene first.");
                return;
            }
            HashMap<Guid, EntityStreamingSettings, GuidHasher> baked;
            if (!SceneStreamingAuthoring::BuildBounds(*scene, Guid::EmptyGuid(), baked, &error))
            {
                SetStatus(error.empty() ? "No eligible Distance roots need baked bounds." : error);
                return;
            }
            SceneStreamingAuthoredState candidate = _state;
            for (const auto &[root_guid, settings] : baked)
            {
                auto existing = candidate._root_overrides.find(root_guid);
                EntityStreamingSettings root_settings = existing == candidate._root_overrides.end()
                    ? EntityStreamingSettings{} : existing->second;
                root_settings._world_bounds_min = settings._world_bounds_min;
                root_settings._world_bounds_max = settings._world_bounds_max;
                root_settings._bounds_valid = settings._bounds_valid;
                candidate._root_overrides.insert_or_assign(root_guid, root_settings);
            }
            Commit(std::move(candidate), "Distance bounds rebuilt for eligible roots.");
        }
    };

    SceneSettingsWindow::SceneSettingsWindow() : DockWindow("Scene Settings", {760.0f, 760.0f}), _impl(MakeScope<Impl>())
    {
        _content_root->AddChild(_impl->_root);
    }

    SceneSettingsWindow::~SceneSettingsWindow() = default;

    void SceneSettingsWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (_content_widget != nullptr && _content_widget->_visibility != EVisibility::kVisible)
        {
            _impl->_was_hidden = true;
            ++_impl->_metrics._hidden_skip_count;
            return;
        }
        if (_impl->_was_hidden)
        {
            _impl->_was_hidden = false;
            _impl->Refresh(false);
            return;
        }
        _impl->_refresh_elapsed += dt;
        if (_impl->_refresh_elapsed >= kRefreshInterval)
            _impl->Refresh(false);
    }

    const SceneSettingsWindow::Metrics &SceneSettingsWindow::GetMetrics() const
    {
        return _impl->_metrics;
    }
}
