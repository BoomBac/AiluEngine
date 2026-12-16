#include "Widgets/SceneStreamingWindow.h"

#include "Framework/Common/AssetSystem.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"
#include "UI/Widget.h"

#include <algorithm>
#include <format>
#include <unordered_map>

namespace Ailu::Editor
{
    using namespace UI;
    using namespace SceneManagement;

    namespace
    {
        void Fill(UIElement *element, f32 height = -1.0f)
        {
            auto &slot = element->GetSlotAs<LinearSlot>();
            slot.SizePolicy(ESizePolicy::kFill, height < 0.0f ? ESizePolicy::kFill : ESizePolicy::kFixed);
            if (height >= 0.0f)
                slot.Size({0.0f, height});
        }

        const char *PolicyName(EEntityStreamingPolicy policy)
        {
            switch (policy)
            {
                case EEntityStreamingPolicy::kAlwaysLoaded: return "AlwaysLoaded";
                case EEntityStreamingPolicy::kDistance: return "Distance";
                case EEntityStreamingPolicy::kManual: return "Manual";
                default: return "Unknown";
            }
        }

        const char *PolicySourceName(EStreamingPolicySource source)
        {
            switch (source)
            {
                case EStreamingPolicySource::kScene: return "Scene";
                case EStreamingPolicySource::kConfigurationGroup: return "Group";
                case EStreamingPolicySource::kEntityOverride: return "Entity Override";
                case EStreamingPolicySource::kRequiredResident: return "Required Resident";
                default: return "Unknown";
            }
        }

        const char *StateName(EEntityStreamingState state)
        {
            switch (state)
            {
                case EEntityStreamingState::kUnloaded: return "Unloaded";
                case EEntityStreamingState::kQueued: return "Queued";
                case EEntityStreamingState::kLoading: return "Loading";
                case EEntityStreamingState::kReady: return "Ready";
                case EEntityStreamingState::kLoaded: return "Loaded";
                case EEntityStreamingState::kUnloading: return "Unloading";
                case EEntityStreamingState::kFailed: return "Failed";
                default: return "Unknown";
            }
        }

        String BytesText(u64 bytes)
        {
            if (bytes >= 1073741824u)
                return std::format("{:.2f} GiB", bytes / 1073741824.0);
            if (bytes >= 1048576u)
                return std::format("{:.2f} MiB", bytes / 1048576.0);
            if (bytes >= 1024u)
                return std::format("{:.2f} KiB", bytes / 1024.0);
            return std::format("{} B", bytes);
        }
    }

    struct SceneStreamingWindow::Impl
    {
        struct RequestEntry
        {
            Guid _group_guid = Guid::EmptyGuid();
            StreamingRequest _request;
        };

        struct GroupRowEntry
        {
            Guid _guid = Guid::EmptyGuid();
            Ref<HorizontalBox> _row;
            Button *_select = nullptr;
            Button *_action = nullptr;
            Button *_retry = nullptr;
            String _select_text;
            bool _show_action = false;
            bool _owns_request = false;
            bool _show_retry = false;
        };

        Ref<Border> _root = MakeRef<Border>();
        VerticalBox *_layout = nullptr;
        ScrollView *_groups_scroll = nullptr;
        VerticalBox *_groups_root = nullptr;
        Text *_header = nullptr;
        Text *_stats = nullptr;
        Text *_assets = nullptr;
        Text *_details = nullptr;
        Text *_status = nullptr;
        Button *_inspect_dependency = nullptr;
        Button *_freeze_button = nullptr;
        Vector<StreamingGroupSnapshot> _groups;
        Vector<RequestEntry> _requests;
        std::unordered_map<Guid, GroupRowEntry, GuidHasher> _row_entries;
        Vector<Guid> _row_order;
        Guid _selected_guid = Guid::EmptyGuid();
        ObjectId _scene_id;
        u64 _coordinator_generation = 0u;
        u64 _freeze_revision = 0u;
        u64 _freeze_coordinator_generation = 0u;
        std::weak_ptr<SceneLifetimeReference> _freeze_scene_lifetime;
        f32 _elapsed = 0.0f;
        f32 _diagnostics_elapsed = 0.0f;
        bool _freeze_source = false;
        bool _was_hidden = false;
        bool _has_cached_asset_stats = false;
        AssetSystemStats _cached_asset_stats{};
        u32 _last_loaded_count = 0u;
        u32 _last_unloading_count = 0u;
        u32 _last_loaded_dependency_count = 0u;
        String _last_header_text;
        String _last_stats_text;
        String _last_assets_text;
        String _last_details_text;
        bool _last_inspect_visible = false;
        SceneStreamingWindow::Metrics _metrics;

        Impl()
        {
            Build();
            Refresh(true);
        }

        ~Impl()
        {
            ReleaseOwnedOverride();
            ReleaseRequests();
            _row_entries.clear();
            _row_order.clear();
            if (_root->GetParent())
                _root->GetParent()->RemoveChild(_root.get());
            _root->ClearChildren();
        }

        void Build()
        {
            _root->Name("SceneStreaming.Root");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(6.0f));
            _layout = _root->AddChild<VerticalBox>();
            Fill(_layout);

            auto *toolbar = _layout->AddChild<HorizontalBox>();
            Fill(toolbar, 30.0f);
            auto *refresh = toolbar->AddChild<Button>("Refresh");
            refresh->SetStyleId("Editor.ToolbarButtonOutlined");
            refresh->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({76.0f, 26.0f});
            refresh->OnMouseClick() += [this](UIEvent &event) { Refresh(true); event._is_handled = true; };
            _freeze_button = toolbar->AddChild<Button>("Freeze source");
            _freeze_button->Name("SceneStreaming.FreezeSource");
            _freeze_button->SetStyleId("Editor.ToolbarButtonOutlined");
            _freeze_button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({118.0f, 26.0f}).Margin(Padding(6, 0, 0, 0));
            _freeze_button->OnMouseClick() += [this](UIEvent &event)
            {
                ToggleFreeze();
                event._is_handled = true;
            };

            _header = _layout->AddChild<Text>("No streaming runtime scene");
            _header->Name("SceneStreaming.Header");
            _header->SetAutoWrap(true);
            _header->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0, 4, 0, 4));
            _stats = _layout->AddChild<Text>("");
            _stats->Name("SceneStreaming.Stats");
            _stats->SetAutoWrap(true);
            _stats->SetFontRole(EUIFontRole::kMonospace);
            _stats->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0, 0, 0, 4));
            _assets = _layout->AddChild<Text>("");
            _assets->Name("SceneStreaming.AssetSummary");
            _assets->SetAutoWrap(true);
            _assets->SetFontRole(EUIFontRole::kMonospace);
            _assets->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0, 0, 0, 4));

            _groups_scroll = _layout->AddChild<ScrollView>();
            Fill(_groups_scroll);
            _groups_root = _groups_scroll->AddChild<VerticalBox>();
            Fill(_groups_root);
            _details = _layout->AddChild<Text>("Select a group to inspect its dependencies.");
            _details->Name("SceneStreaming.GroupDetails");
            _details->SetAutoWrap(true);
            _details->SetSelectable(true);
            _details->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).Margin(Padding(0, 4, 0, 4));
            _inspect_dependency = _layout->AddChild<Button>("Inspect first dependency");
            _inspect_dependency->Name("SceneStreaming.InspectDependency");
            _inspect_dependency->SetStyleId("Editor.ToolbarButtonOutlined");
            _inspect_dependency->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({184, 26});
            _inspect_dependency->SetVisible(false);
            _inspect_dependency->OnMouseClick() += [this](UIEvent &event)
            {
                InspectDependency();
                event._is_handled = true;
            };
            _status = _layout->AddChild<Text>("Streaming data is a value snapshot; asset totals are global diagnostics.");
            _status->Name("SceneStreaming.Status");
            _status->SetAutoWrap(true);
            _status->SetFontRole(EUIFontRole::kMonospace);
            _status->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
        }

        void ReleaseRequests()
        {
            auto *streaming = SceneMgr::Get().Streaming();
            if (streaming)
                for (const auto &entry : _requests)
                    streaming->ReleaseRequest(entry._request);
            _requests.clear();
        }

        void ReleaseOwnedOverride()
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            auto *streaming = SceneMgr::Get().Streaming();
            const auto owner_lifetime = _freeze_scene_lifetime.lock();
            if (_freeze_source && scene && streaming && scene->ID() == _scene_id &&
                (scene->IsStreamingRuntime() || scene->IsEditorStreaming()) && owner_lifetime &&
                scene->LifetimeReference().lock() == owner_lifetime && streaming->HasSourceOverride() &&
                SceneMgr::Get().StreamingCoordinatorGeneration() == _freeze_coordinator_generation &&
                streaming->SourceOverrideRevision() == _freeze_revision)
                streaming->ClearSourceOverride();
            _freeze_source = false;
            _freeze_scene_lifetime.reset();
        }

        void BindScene(Scene *scene)
        {
            const u64 coordinator_generation = SceneMgr::Get().StreamingCoordinatorGeneration();
            const ObjectId scene_id = scene ? scene->ID() : ObjectId{};
            if (scene == nullptr || scene_id != _scene_id || coordinator_generation != _coordinator_generation)
            {
                const bool scene_changed = scene_id != _scene_id;
                ReleaseOwnedOverride();
                ReleaseRequests();
                _scene_id = scene_id;
                _coordinator_generation = coordinator_generation;
                if (scene_changed)
                    _selected_guid = Guid::EmptyGuid();
                _has_cached_asset_stats = false;
                _diagnostics_elapsed = 0.0f;
                _freeze_source = false;
                _freeze_revision = 0u;
                _freeze_coordinator_generation = 0u;
                if (_freeze_button)
                    _freeze_button->SetText("Freeze source");
            }
        }

        void ToggleFreeze()
        {
            auto *streaming = SceneMgr::Get().Streaming();
            if (!streaming || !streaming->HasSource())
            {
                if (_status)
                    _status->SetText("No distance source is available to freeze.");
                return;
            }
            if (_freeze_source)
            {
                ReleaseOwnedOverride();
            }
            else
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                if (!scene || (!scene->IsStreamingRuntime() && !scene->IsEditorStreaming()))
                {
                    _status->SetText("Source overrides require an active streaming Scene.");
                    return;
                }
                streaming->SetSourceOverride(streaming->SourcePosition());
                _freeze_source = true;
                _freeze_revision = streaming->SourceOverrideRevision();
                _freeze_coordinator_generation = SceneMgr::Get().StreamingCoordinatorGeneration();
                _freeze_scene_lifetime = scene->LifetimeReference();
            }
            _freeze_button->SetText(_freeze_source ? "Unfreeze source" : "Freeze source");
            Refresh(true);
        }

        void SetTextIfChanged(Text *widget, String &cache, const String &next)
        {
            if (widget != nullptr && cache != next)
            {
                cache = next;
                widget->SetText(cache);
            }
        }

        void ClearGroupRows()
        {
            if (!_row_entries.empty())
            {
                _metrics._row_destroyed_count += _row_entries.size();
                _groups_root->ClearChildren();
                _row_entries.clear();
                _row_order.clear();
            }
        }

        void Refresh(bool manual = false)
        {
            ++_metrics._refresh_count;
            auto *scene = SceneMgr::Get().ActiveScene();
            BindScene(scene);
            auto *streaming = SceneMgr::Get().Streaming();
            if (scene == nullptr || streaming == nullptr || (!scene->IsStreamingRuntime() && !scene->IsEditorStreaming()))
            {
                _groups.clear();
                SetTextIfChanged(_header, _last_header_text,
                    "No active streaming Scene. Open an enabled Scene or enter Play to inspect streamed groups.");
                SetTextIfChanged(_stats, _last_stats_text, "");
                SetTextIfChanged(_assets, _last_assets_text, "Asset diagnostics are available from Memory Insights.");
                ClearGroupRows();
                SetTextIfChanged(_details, _last_details_text, "No group selected.");
                if (_last_inspect_visible)
                {
                    _inspect_dependency->SetVisible(false);
                    _last_inspect_visible = false;
                }
                return;
            }

            _groups = streaming->GetGroups();
            if (_freeze_source && (SceneMgr::Get().StreamingCoordinatorGeneration() != _freeze_coordinator_generation ||
                streaming->SourceOverrideRevision() != _freeze_revision))
            {
                _freeze_source = false;
                _freeze_scene_lifetime.reset();
                _freeze_button->SetText("Freeze source");
            }
            const auto stats = streaming->GetStats();
            const auto budget = streaming->GetBudget();
            SetTextIfChanged(_header, _last_header_text, std::format("{} Scene {} | source {}{}",
                scene->IsEditorStreaming() ? "Edit" : "Runtime", scene->Name(),
                streaming->HasSource() ? std::format("({:.2f}, {:.2f}, {:.2f})", streaming->SourcePosition().x,
                    streaming->SourcePosition().y, streaming->SourcePosition().z) : "unavailable",
                streaming->HasSourceOverride() ? " | frozen" : ""));
            SetTextIfChanged(_stats, _last_stats_text, std::format(
                "Groups {} | loaded {} | loading {} | ready {} | unloading {} | failed {}\n"
                "Document entities {} | active ECS {} | queued {} | requests {}\n"
                "Integration create/destroy {:.3f}/{:.3f} ms / {:.3f} ms budget | overruns {} | oversized load/unload {}/{} | deferred {:.3f} ms",
                stats._group_count, stats._loaded_count, stats._loading_count, stats._ready_count, stats._unloading_count, stats._failed_count,
                stats._document_entity_count, stats._active_entity_count, stats._queued_count, stats._active_requests,
                stats._last_creation_ms, stats._last_destruction_ms, budget._integration_budget_ms, stats._integration_overruns,
                stats._oversized_load_groups, stats._oversized_unload_groups, stats._last_deferred_updates_ms));

            const bool stats_changed_residency = !_has_cached_asset_stats ||
                stats._loaded_count != _last_loaded_count ||
                stats._unloading_count != _last_unloading_count ||
                stats._loaded_dependency_count != _last_loaded_dependency_count;
            if (manual || stats_changed_residency || _diagnostics_elapsed >= 2.0f)
            {
                _cached_asset_stats = AssetSystem::Get().GetAssetDiagnostics(false)._stats;
                _has_cached_asset_stats = true;
                _diagnostics_elapsed = 0.0f;
                _last_loaded_count = stats._loaded_count;
                _last_unloading_count = stats._unloading_count;
                _last_loaded_dependency_count = stats._loaded_dependency_count;
                ++_metrics._asset_diagnostic_query_count;
            }
            const auto &assets = _cached_asset_stats;
            SetTextIfChanged(_assets, _last_assets_text, std::format(
                "Loaded group dependencies {} (scene-local) | Resident assets {} | Evictable {} | CPU/GPU bytes {}/{} | pending retirement {}",
                stats._loaded_dependency_count, assets._resident_count, assets._evictable_count,
                assets._payload_measurement_available ? BytesText(assets._cpu_live_payload_bytes) : "Untracked",
                assets._gpu_payload_available ? BytesText(assets._gpu_live_payload_bytes) : "Untracked",
                assets._pending_retire_available ? BytesText(assets._pending_retire_bytes) : "Untracked"));
            SyncRows();
        }

        GroupRowEntry CreateGroupRow(const StreamingGroupSnapshot &group)
        {
            GroupRowEntry entry;
            entry._guid = group._root_guid;
            entry._row = MakeRef<HorizontalBox>();
            _groups_root->AddChild(entry._row);
            Fill(entry._row.get(), 28.0f);

            const Guid guid = group._root_guid;
            entry._select_text = std::format("{} | {} | {} | {} entities | demand {}",
                group._name.empty() ? guid.ToString() : group._name, PolicyName(group._policy), StateName(group._state),
                group._entity_count, group._manual_request_count);
            entry._select = entry._row->AddChild<Button>(entry._select_text);
            entry._select->SetStyleId("Editor.ToolbarButtonOutlined");
            entry._select->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 26});
            entry._select->OnMouseClick() += [this, guid](UIEvent &event) { Select(guid); event._is_handled = true; };

            entry._show_action = group._policy != EEntityStreamingPolicy::kAlwaysLoaded;
            entry._owns_request = std::any_of(_requests.begin(), _requests.end(), [&](const RequestEntry &req)
            { return req._group_guid == guid; });
            entry._action = entry._row->AddChild<Button>(entry._owns_request ? "Release" : "Load");
            entry._action->SetStyleId("Editor.ToolbarButtonOutlined");
            entry._action->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({66, 26}).Margin(Padding(4, 0, 0, 0));
            entry._action->SetVisibility(entry._show_action ? EVisibility::kVisible : EVisibility::kCollapsed);
            entry._action->OnMouseClick() += [this, guid](UIEvent &event) { ToggleRequest(guid); event._is_handled = true; };

            entry._show_retry = group._state == EEntityStreamingState::kFailed;
            entry._retry = entry._row->AddChild<Button>("Retry");
            entry._retry->SetStyleId("Editor.ToolbarButtonOutlined");
            entry._retry->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({58, 26}).Margin(Padding(4, 0, 0, 0));
            entry._retry->SetVisibility(entry._show_retry ? EVisibility::kVisible : EVisibility::kCollapsed);
            entry._retry->OnMouseClick() += [guid](UIEvent &event)
            {
                if (auto *scheduler = SceneMgr::Get().Streaming())
                    scheduler->Retry(guid);
                event._is_handled = true;
            };
            ++_metrics._row_created_count;
            return entry;
        }

        void UpdateGroupRow(GroupRowEntry &entry, const StreamingGroupSnapshot &group)
        {
            const Guid guid = group._root_guid;
            const String next_select = std::format("{} | {} | {} | {} entities | demand {}",
                group._name.empty() ? guid.ToString() : group._name, PolicyName(group._policy), StateName(group._state),
                group._entity_count, group._manual_request_count);
            if (entry._select_text != next_select)
            {
                entry._select_text = next_select;
                entry._select->SetText(next_select);
            }

            const bool next_show_action = group._policy != EEntityStreamingPolicy::kAlwaysLoaded;
            const bool next_owns_request = next_show_action && std::any_of(_requests.begin(), _requests.end(),
                [&](const RequestEntry &req) { return req._group_guid == guid; });
            if (entry._show_action != next_show_action)
            {
                entry._show_action = next_show_action;
                entry._action->SetVisibility(next_show_action ? EVisibility::kVisible : EVisibility::kCollapsed);
            }
            if (entry._owns_request != next_owns_request)
            {
                entry._owns_request = next_owns_request;
                entry._action->SetText(next_owns_request ? "Release" : "Load");
            }

            const bool next_show_retry = group._state == EEntityStreamingState::kFailed;
            if (entry._show_retry != next_show_retry)
            {
                entry._show_retry = next_show_retry;
                entry._retry->SetVisibility(next_show_retry ? EVisibility::kVisible : EVisibility::kCollapsed);
            }
        }

        void SyncRows()
        {
            bool order_matches = _row_order.size() == _groups.size();
            if (order_matches)
            {
                for (size_t i = 0u; i < _groups.size(); ++i)
                {
                    if (_row_order[i] != _groups[i]._root_guid ||
                        _row_entries.find(_groups[i]._root_guid) == _row_entries.end())
                    {
                        order_matches = false;
                        break;
                    }
                }
            }

            if (!order_matches)
            {
                ClearGroupRows();
                _row_order.reserve(_groups.size());
                for (const auto &group : _groups)
                {
                    _row_order.push_back(group._root_guid);
                    _row_entries.emplace(group._root_guid, CreateGroupRow(group));
                }
            }
            else
            {
                for (const auto &group : _groups)
                {
                    auto it = _row_entries.find(group._root_guid);
                    if (it != _row_entries.end())
                        UpdateGroupRow(it->second, group);
                }
            }
            Select(_selected_guid);
        }

        void ToggleRequest(const Guid &guid)
        {
            auto *streaming = SceneMgr::Get().Streaming();
            if (!streaming)
                return;
            const auto found = std::find_if(_requests.begin(), _requests.end(), [&](const RequestEntry &entry) { return entry._group_guid == guid; });
            if (found != _requests.end())
            {
                streaming->ReleaseRequest(found->_request);
                _requests.erase(found);
            }
            else
            {
                const auto request = streaming->RequestLoad(guid);
                if (request)
                    _requests.push_back({guid, request});
            }
            Refresh(true);
        }

        void Select(const Guid &guid)
        {
            _selected_guid = guid;
            const auto found = std::find_if(_groups.begin(), _groups.end(), [&](const StreamingGroupSnapshot &group)
            { return group._root_guid == guid; });
            if (found == _groups.end())
            {
                SetTextIfChanged(_details, _last_details_text, "Select a group to inspect its dependencies.");
                if (_last_inspect_visible)
                {
                    _inspect_dependency->SetVisible(false);
                    _last_inspect_visible = false;
                }
                return;
            }
            String detail = std::format("Group {} | {}\nPolicy {} | state {} | distance {} | load/unload {:.2f}/{:.2f}\n"
                "Source {} | configuration group {}\nBounds {}: ({:.2f}, {:.2f}, {:.2f}) to ({:.2f}, {:.2f}, {:.2f})\n"
                "Members {} | required dependencies {}",
                found->_root_guid.ToString(), found->_name, PolicyName(found->_policy), StateName(found->_state),
                found->_distance >= 0.0f ? std::format("{:.2f}", found->_distance) : "N/A",
                found->_load_distance, found->_unload_distance,
                PolicySourceName(found->_policy_source), found->_configuration_group_name.empty() ? "None" : found->_configuration_group_name,
                found->_bounds_valid ? "valid" : "missing",
                found->_world_bounds._min.x, found->_world_bounds._min.y, found->_world_bounds._min.z,
                found->_world_bounds._max.x, found->_world_bounds._max.y, found->_world_bounds._max.z,
                found->_entity_count, found->_required_dependencies.size());
            if (!found->_policy_reason.empty())
                detail += "\nPolicy reason: " + found->_policy_reason;
            for (const auto &dependency : found->_required_dependencies)
                detail += "\n" + dependency.ToString();
            if (!found->_error.empty())
                detail += "\nError: " + found->_error;
            SetTextIfChanged(_details, _last_details_text, detail);
            const bool inspect_visible = !found->_required_dependencies.empty();
            if (_last_inspect_visible != inspect_visible)
            {
                _inspect_dependency->SetVisible(inspect_visible);
                _last_inspect_visible = inspect_visible;
            }
        }

        void InspectDependency()
        {
            const auto selected = std::find_if(_groups.begin(), _groups.end(), [&](const StreamingGroupSnapshot &group)
            { return group._root_guid == _selected_guid; });
            if (selected == _groups.end() || selected->_required_dependencies.empty())
                return;
            const Guid guid = selected->_required_dependencies.front();
            const auto snapshot = AssetSystem::Get().GetAssetDiagnostics(false);
            const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &entry)
            { return entry._guid == guid || entry._owner_guid == guid; });
            if (found == snapshot._assets.end())
            {
                _status->SetText(std::format("Dependency {} is absent from the current metadata snapshot.", guid.ToString()));
                return;
            }
            _status->SetText(std::format("Dependency {} | {} | {} | state {} | resident {} | pins {}. Metadata query does not load or pin.",
                guid.ToString(), found->_name, found->_type, static_cast<u32>(found->_state), found->_resident ? "yes" : "no",
                found->_residency._pin_count));
        }
    };

    SceneStreamingWindow::SceneStreamingWindow() : DockWindow("Scene Streaming", {820.0f, 640.0f}), _impl(MakeScope<Impl>())
    {
        _content_root->AddChild(_impl->_root);
    }

    SceneStreamingWindow::~SceneStreamingWindow() = default;

    void SceneStreamingWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (_content_widget != nullptr && _content_widget->_visibility != EVisibility::kVisible)
        {
            _impl->_was_hidden = true;
            ++_impl->_metrics._hidden_skip_count;
            return;
        }
        _impl->_diagnostics_elapsed += dt;
        if (_impl->_was_hidden)
        {
            _impl->_was_hidden = false;
            _impl->_elapsed = 0.0f;
            _impl->Refresh(true);
            return;
        }
        _impl->_elapsed += dt;
        if (_impl->_elapsed >= 0.5f)
        {
            _impl->_elapsed = 0.0f;
            _impl->Refresh(false);
        }
    }

    const SceneStreamingWindow::Metrics &SceneStreamingWindow::GetMetrics() const
    {
        return _impl->_metrics;
    }
}
