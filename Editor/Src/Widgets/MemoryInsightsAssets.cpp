#include "Widgets/MemoryInsightsAssets.h"
#include "EditorApp.h"

#include "Assets/AssetDatabase.h"
#include "Assets/AssetLoader.h"
#include "Framework/Common/AssetSystem.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/Table/TableDataSource.h"
#include "UI/UISlot.h"

#include <algorithm>
#include <cctype>
#include <format>
#include <functional>

namespace Ailu::Editor
{
    using namespace UI;
    namespace
    {
        String AssetState(EAssetLoadState state)
        {
            switch (state)
            {
            case EAssetLoadState::kUnloaded: return "Unloaded";
            case EAssetLoadState::kQueued: return "Queued";
            case EAssetLoadState::kLoading: return "Loading";
            case EAssetLoadState::kReady: return "Ready";
            case EAssetLoadState::kReloading: return "Reloading";
            case EAssetLoadState::kFailed: return "Failed";
            }
            return "Unknown";
        }

        String AssetDomain(EAssetDomain domain)
        {
            switch (domain)
            {
            case EAssetDomain::kEngine: return "Engine";
            case EAssetDomain::kEditor: return "Editor";
            case EAssetDomain::kProject: return "Project";
            case EAssetDomain::kRuntime: return "Runtime";
            }
            return "Unknown";
        }

        String Bytes(std::optional<u64> value)
        {
            if (!value)
                return "Untracked";
            if (*value >= 1024u * 1024u)
                return std::format("{:.2f} MiB", static_cast<f64>(*value) / (1024.0 * 1024.0));
            if (*value >= 1024u)
                return std::format("{:.2f} KiB", static_cast<f64>(*value) / 1024.0);
            return std::format("{} B", *value);
        }

        bool Contains(StringView value, StringView search)
        {
            return search.empty() || std::search(value.begin(), value.end(), search.begin(), search.end(),
                [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); }) != value.end();
        }

        String AssetUpdateReason(EAssetUpdateReason reason)
        {
            switch (reason)
            {
            case EAssetUpdateReason::kInitialLoad: return "Initial load";
            case EAssetUpdateReason::kSourceChanged: return "Source changed";
            case EAssetUpdateReason::kImportSettingChanged: return "Import settings changed";
            case EAssetUpdateReason::kDependencyChanged: return "Dependency changed";
            case EAssetUpdateReason::kManualReimport: return "Manual reimport";
            case EAssetUpdateReason::kArtifactChanged: return "Artifact changed";
            case EAssetUpdateReason::kEvicted: return "Reload after eviction";
            }
            return "Unknown";
        }

        void Fill(UIElement *element, f32 height = -1.0f)
        {
            auto &slot = element->GetSlotAs<LinearSlot>();
            slot.SizePolicy(ESizePolicy::kFill, height < 0.0f ? ESizePolicy::kFill : ESizePolicy::kFixed);
            if (height >= 0.0f)
                slot.Size({0.0f, height});
        }

        Text *Label(UIElement *parent, const String &text, f32 height = 24.0f)
        {
            auto *label = parent->AddChild<Text>(text);
            Fill(label, height);
            return label;
        }

        Button *Action(UIElement *parent, const String &name, const String &text, f32 width, std::function<void()> callback)
        {
            auto *button = parent->AddChild<Button>(text);
            button->Name(name);
            button->SetStyleId("Editor.ToolbarButton");
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 28.0f});
            button->OnMouseClick() += [callback = std::move(callback)](UIEvent &) { callback(); };
            return button;
        }

        class AssetRows final : public TableDataSource
        {
        public:
            Vector<size_t> _indices;
            const Vector<AssetDiagnosticEntry> *_assets = nullptr;

            String CellText(const AssetDiagnosticEntry &entry, i32 column) const
            {
                switch (column)
                {
                case 0: return entry._name.empty() ? entry._uri : entry._name;
                case 1: return AssetState(entry._state);
                case 2: return std::to_string(entry._residency._pin_count);
                case 3: return Bytes(entry._cpu_payload_bytes) + " / " + Bytes(entry._gpu_payload_bytes);
                case 4: return std::to_string(entry._revision);
                case 5: return entry._last_error;
                default: return {};
                }
            }

            i32 GetRowCount() const override { return static_cast<i32>(_indices.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (!_assets || row < 0 || static_cast<size_t>(row) >= _indices.size())
                {
                    return {};
                }
                return CellText((*_assets)[_indices[row]], column);
            }
            void Sort(i32 column, bool ascending) override
            {
                if (!_assets || column < 0 || column >= 6)
                {
                    return;
                }
                std::stable_sort(_indices.begin(), _indices.end(), [this, column, ascending](size_t left_index, size_t right_index)
                {
                    const auto &left = (*_assets)[left_index];
                    const auto &right = (*_assets)[right_index];
                    int order = 0;
                    if (column == 2)
                    {
                        order = left._residency._pin_count < right._residency._pin_count ? -1 :
                            left._residency._pin_count > right._residency._pin_count ? 1 : 0;
                    }
                    else if (column == 4)
                    {
                        order = left._revision < right._revision ? -1 : left._revision > right._revision ? 1 : 0;
                    }
                    else
                    {
                        const String left_text = CellText(left, column);
                        const String right_text = CellText(right, column);
                        order = left_text.compare(right_text);
                    }
                    if (order == 0)
                    {
                        return left._guid < right._guid;
                    }
                    return ascending ? order < 0 : order > 0;
                });
            }
        };
    }

    struct MemoryInsightsAssetsPanel::Impl
    {
        Ref<Border> _root = MakeRef<Border>();
        AssetDiagnosticSnapshot _snapshot;
        AssetRows _rows;
        UITableElement *_table = nullptr;
        InputBlock *_search = nullptr;
        Dropdown *_domain = nullptr, *_state = nullptr;
        Text *_summary = nullptr, *_details = nullptr, *_status = nullptr;
        Button *_trim_button = nullptr;
        Guid _selected_guid = Guid::EmptyGuid();
        Vector<AssetLoadTicket> _load_tickets;
        bool _confirm_trim = false;

        Impl() { Build(); }
        ~Impl()
        {
            if (auto *resources = AssetSystem::TryGet())
            {
                for (const auto ticket : _load_tickets)
                {
                    resources->CancelLoad(ticket);
                    resources->ReleaseLoad(ticket);
                }
            }
            if (_table)
            {
                _table->SetDataSource(nullptr);
            }
            if (_root->GetParent())
                _root->GetParent()->RemoveChild(_root.get());
            _root->ClearChildren();
        }

        void Build()
        {
            _root->Name("MemoryInsights.Assets");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(6.0f));
            auto *layout = _root->AddChild<VerticalBox>();
            Fill(layout);

            auto *filters = layout->AddChild<HorizontalBox>();
            Fill(filters, 34.0f);
            _search = filters->AddChild<InputBlock>("");
            _search->Name("MemoryInsights.Assets.Search");
            _search->SetPlaceholder("Search GUID / URI / type");
            _search->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0.0f, 28.0f}).Margin(Padding(0, 0, 6, 0));
            _search->_on_content_changed += [this](const String &) { RebuildRows(); };
            _domain = filters->AddChild<Dropdown>(Vector<String>{"All domains", "Engine", "Editor", "Project", "Runtime"});
            _domain->Name("MemoryInsights.Assets.Domain");
            _domain->SetSelectedIndex(0, false);
            _domain->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({124.0f, 28.0f}).Margin(Padding(0, 0, 6, 0));
            _domain->_on_selected_changed += [this](i32) { RebuildRows(); };
            _state = filters->AddChild<Dropdown>(Vector<String>{"All states", "Unloaded", "Queued", "Loading", "Ready", "Reloading", "Failed"});
            _state->Name("MemoryInsights.Assets.State");
            _state->SetSelectedIndex(0, false);
            _state->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({124.0f, 28.0f}).Margin(Padding(0, 0, 6, 0));
            _state->_on_selected_changed += [this](i32) { RebuildRows(); };
            Action(filters, "MemoryInsights.Assets.Refresh", "Refresh", 76.0f, [this] { Refresh(); });

            _summary = Label(layout, "Registered 0 | Resident 0 | In-flight 0 | Failed 0 | Evictable 0", 66.0f);
            _summary->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            _summary->SetFontRole(EUIFontRole::kMonospace);
            _summary->SetAutoWrap(true);
            _table = layout->AddChild<UITableElement>();
            _table->Name("MemoryInsights.Assets.Table");
            Fill(_table);
            const String columns[] = {"Asset", "State", "Pins", "CPU / GPU", "Rev", "Last error"};
            const f32 widths[] = {220.0f, 82.0f, 54.0f, 130.0f, 56.0f, 240.0f};
            for (size_t index = 0; index < std::size(columns); ++index)
            {
                TableColumn column;
                column._name = columns[index];
                column._width = widths[index];
                column._stretch = index == 0u || index == 5u;
                column._sortable = true;
                column._resizable = true;
                _table->AddColumn(column);
            }
            _table->SetHorizontalScrollEnabled(true);
            _table->GetStyleOverride().SetRowHeight(25.0f);
            _table->GetStyleOverride().SetFontSize(11.5f);
            _rows._assets = &_snapshot._assets;
            _table->SetDataSource(&_rows);
            _table->_on_selection_changed += [this](i32 row) { SelectRow(row); };
            _table->_on_sort_changed += [this](i32, bool) { SelectGuid(_selected_guid); };

            auto *actions = layout->AddChild<HorizontalBox>();
            Fill(actions, 34.0f);
            _trim_button = Action(actions, "MemoryInsights.Assets.TrimUnused", "Trim unused", 104.0f, [this] { Trim(); });
            Action(actions, "MemoryInsights.Assets.Retry", "Retry failed", 104.0f, [this] { Retry(); });
            _status = Label(actions, "Select an asset to inspect metadata and residency.", 28.0f);
            _status->SetFontRole(EUIFontRole::kMonospace);
            auto *details_scroll = layout->AddChild<ScrollView>();
            Fill(details_scroll);
            _details = details_scroll->AddChild<Text>("Asset details are metadata-only. Selection does not load or pin assets.");
            _details->Name("MemoryInsights.Assets.Details");
            _details->SetSelectable(true);
            _details->SetAutoWrap(true);
            _details->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
        }

        void Refresh()
        {
            const bool completed = PollTickets();
            CaptureSnapshot();
            if (!completed && _status)
                _status->SetText("Diagnostics refreshed from current Catalog / Registry state.");
        }

        bool Update()
        {
            if (!PollTickets())
                return false;
            CaptureSnapshot();
            return true;
        }

        bool PollTickets()
        {
            bool completed = false;
            auto &resources = AssetSystem::Get();
            for (size_t index = 0; index < _load_tickets.size();)
            {
                const auto status = resources.QueryLoad(_load_tickets[index]);
                if (!status.IsTerminal())
                {
                    ++index;
                    continue;
                }
                const String state = status._state == EAssetRequestState::kReady ? "ready" :
                    status._state == EAssetRequestState::kFailed ? "failed" : "cancelled";
                if (_status)
                    _status->SetText(std::format("Retry finished: {} ({})", _load_tickets[index]._guid.ToString(), state));
                resources.ReleaseLoad(_load_tickets[index]);
                _load_tickets.erase(_load_tickets.begin() + index);
                completed = true;
            }
            return completed;
        }

        void CaptureSnapshot()
        {
            const Guid previous = _selected_guid;
            _snapshot = AssetSystem::Get().GetAssetDiagnostics(true);
            _selected_guid = previous;
            RebuildRows();
        }

        void RebuildRows()
        {
            _rows._indices.clear();
            const String search = _search ? _search->GetContent() : String{};
            const i32 domain = _domain ? _domain->GetSelectedIndex() : 0;
            const i32 state = _state ? _state->GetSelectedIndex() : 0;
            for (size_t index = 0; index < _snapshot._assets.size(); ++index)
            {
                const auto &entry = _snapshot._assets[index];
                const String guid = entry._guid.ToString();
                if (!Contains(guid, search) && !Contains(entry._uri, search) && !Contains(entry._type, search) && !Contains(entry._name, search))
                    continue;
                if (domain > 0 && AssetDomain(entry._domain) != _domain->GetSelectedText())
                    continue;
                if (state > 0 && AssetState(entry._state) != _state->GetSelectedText())
                    continue;
                _rows._indices.push_back(index);
            }
            if (_summary)
            {
                const auto &stats = _snapshot._stats;
                _summary->SetText(std::format("Registered identities {} | Resident groups {} | In-flight {} | Failed {} | Evictable groups {}\n"
                    "Tracked CPU {} | GPU {} | Evictable payload {}\nRetired tracked CPU/GPU {} / {} | Pending retire {} ({} resources)\n"
                    "Untracked payloads: CPU {} | GPU {}",
                    stats._registered_count, stats._resident_count, stats._in_flight_count, stats._failed_count, stats._evictable_count,
                    stats._payload_measurement_available ? Bytes(stats._cpu_live_payload_bytes) : "Untracked",
                    stats._gpu_payload_available ? Bytes(stats._gpu_live_payload_bytes) : "Untracked",
                    stats._payload_measurement_available ? Bytes(stats._evictable_payload_bytes) : "Untracked",
                    stats._payload_measurement_available ? Bytes(stats._retired_cpu_payload_bytes) : "Untracked",
                    stats._payload_measurement_available ? Bytes(stats._retired_gpu_payload_bytes) : "Untracked",
                    stats._pending_retire_available ? Bytes(stats._pending_retire_bytes) : "Untracked",
                    stats._pending_retire_available ? std::to_string(stats._pending_retire_count) : "Untracked",
                    stats._untracked_cpu_payload_count, stats._untracked_gpu_payload_count));
            }
            if (_table)
            {
                if (_table->GetSortColumn() >= 0)
                    _rows.Sort(_table->GetSortColumn(), _table->IsSortAscending());
                _table->Refresh();
            }
            SelectGuid(_selected_guid);
        }

        void SelectGuid(const Guid &guid)
        {
            _selected_guid = guid;
            i32 row = -1;
            for (size_t index = 0; index < _rows._indices.size(); ++index)
            {
                if (_snapshot._assets[_rows._indices[index]]._guid == guid)
                {
                    row = static_cast<i32>(index);
                    break;
                }
            }
            if (_table && _table->GetSelectedRow() != row)
            {
                _table->SetSelectedRow(row);
            }
            UpdateDetails();
        }

        void SelectRow(i32 row)
        {
            if (row < 0 || static_cast<size_t>(row) >= _rows._indices.size())
            {
                SelectGuid(Guid::EmptyGuid());
                return;
            }
            SelectGuid(_snapshot._assets[_rows._indices[row]]._guid);
        }

        void UpdateDetails()
        {
            if (!_details)
                return;
            const auto found = std::find_if(_snapshot._assets.begin(), _snapshot._assets.end(),
                [this](const auto &entry) { return entry._guid == _selected_guid; });
            if (found == _snapshot._assets.end())
            {
                _details->SetText("Asset details are metadata-only. Selection does not load or pin assets.");
                return;
            }
            const auto &pins = found->_residency._counts;
            String detail = std::format("{}\nGUID: {}\nURI: {}\nType: {}\nDomain: {}\nState: {} | Revision: {} | Requested: {}\nOwner: {}\n"
                "Resident: {} | Evictable: {}\nCPU payload: {} | GPU payload: {}\n"
                "Owner load reason: {} | Attempt duration (queue, dependencies, integration): {}\n"
                "Asset DDC hits: {} | misses: {}\n"
                "Pins: total {} | consumer {} | dependency {} | in-flight {} | editor dirty {} | edit session {} | explicit keep {}\n"
                "Eviction blocked: {}\nLast error: {}",
                found->_name.empty() ? found->_uri : found->_name, found->_guid.ToString(), found->_uri, found->_type,
                AssetDomain(found->_domain), AssetState(found->_state), found->_revision, found->_requested_revision,
                found->_owner_guid.ToString(), found->_resident ? "yes" : "no", found->_evictable ? "yes" : "no",
                Bytes(found->_cpu_payload_bytes), Bytes(found->_gpu_payload_bytes),
                found->_last_load_reason ? AssetUpdateReason(*found->_last_load_reason) : "Untracked",
                found->_last_load_duration_ms ? std::format("{:.2f} ms", *found->_last_load_duration_ms) : "Untracked",
                found->_artifact_hit_count ? std::to_string(*found->_artifact_hit_count) : "Untracked",
                found->_artifact_miss_count ? std::to_string(*found->_artifact_miss_count) : "Untracked", found->_residency._pin_count,
                pins[static_cast<size_t>(EAssetPinReason::kConsumer)], pins[static_cast<size_t>(EAssetPinReason::kDependency)],
                pins[static_cast<size_t>(EAssetPinReason::kInFlight)], pins[static_cast<size_t>(EAssetPinReason::kEditorDirty)],
                pins[static_cast<size_t>(EAssetPinReason::kEditSession)], pins[static_cast<size_t>(EAssetPinReason::kExplicitKeep)],
                found->_eviction_block_reason.empty() ? "None" : found->_eviction_block_reason,
                found->_last_error.empty() ? "None" : found->_last_error);
            const auto dependencies = AssetSystem::Get().Database().GetDependencies(found->_guid);
            const String dependency_state = dependencies._state == EAssetDependencyState::kComplete ? "Complete" :
                dependencies._state == EAssetDependencyState::kError ? "Error" : "Unknown";
            detail += std::format("\nDirect dependencies: {} ({})", dependencies._dependencies.size(), dependency_state);
            if (!dependencies._error.empty())
                detail += std::format("\nDependency error: {}", dependencies._error);
            for (const auto &dependency : dependencies._dependencies)
            {
                const auto record = AssetSystem::Get().Database().Find(dependency._guid);
                detail += std::format("\n  {} [{}] {}", dependency._guid.ToString(), static_cast<u32>(dependency._type),
                    record ? record->_uri : "unregistered");
            }
            if (!dependencies._origins.empty())
            {
                detail += "\nDependency reference sources:";
                for (const auto &origin : dependencies._origins)
                {
                    const auto target = !origin._guid.IsEmpty() ? AssetSystem::Get().Database().Find(origin._guid) :
                        AssetSystem::Get().Database().Find(origin._uri);
                    detail += std::format("\n  {} [{}] {} -> {}", origin._field.empty() ? "unknown" : origin._field,
                        static_cast<u32>(origin._type), !origin._guid.IsEmpty() ? origin._guid.ToString() : origin._uri,
                        target ? target->_uri : "unresolved");
                }
            }
            _details->SetText(detail);
        }

        void Trim()
        {
            if (!_confirm_trim)
            {
                _confirm_trim = true;
                _trim_button->SetText("Confirm trim");
                _trim_button->SetStyleId("Primary");
                _status->SetText("Confirm trimming unused assets. Pinned and dirty assets remain protected.");
                return;
            }
            _confirm_trim = false;
            _trim_button->SetText("Trim unused");
            _trim_button->SetStyleId("Editor.ToolbarButton");
            const u64 evicted = AssetSystem::Get().EvictUnused();
            Refresh();
            _status->SetText(std::format("Trim completed: {} asset groups evicted; pinned and dirty groups were protected.", evicted));
        }

        void Retry()
        {
            const auto found = std::find_if(_snapshot._assets.begin(), _snapshot._assets.end(),
                [this](const auto &entry) { return entry._guid == _selected_guid; });
            if (found == _snapshot._assets.end() || (found->_state != EAssetLoadState::kFailed &&
                (found->_state != EAssetLoadState::kReady || found->_last_error.empty())))
            {
                _status->SetText("Select a failed asset before retrying.");
                return;
            }
            constexpr size_t kMaxPanelLoadTickets = 16u;
            if (_load_tickets.size() >= kMaxPanelLoadTickets)
            {
                _status->SetText("Retry queue full. Wait for an existing request to finish.");
                return;
            }
            const Guid retry_guid = found->_guid;
            const AssetLoadTicket ticket = AssetSystem::Get().RequestReload(retry_guid, false);
            if (!ticket)
            {
                _status->SetText("Retry request was rejected.");
                return;
            }
            _load_tickets.push_back(ticket);
            EditorApp::GetEditor()->GetProgressService().TrackAssetLoad(ticket, "Retry asset load");
            CaptureSnapshot();
            _status->SetText(std::format("Retry queued for {}.", retry_guid.ToString()));
        }
    };

    MemoryInsightsAssetsPanel::MemoryInsightsAssetsPanel() : _impl(MakeScope<Impl>()) {}
    MemoryInsightsAssetsPanel::~MemoryInsightsAssetsPanel() = default;
    Ref<UI::Border> MemoryInsightsAssetsPanel::Root() const { return _impl->_root; }
    void MemoryInsightsAssetsPanel::Refresh() { _impl->Refresh(); }
    void MemoryInsightsAssetsPanel::Update() { _impl->Update(); }
}
