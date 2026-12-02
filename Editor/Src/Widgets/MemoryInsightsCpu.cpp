#include "Widgets/MemoryInsightsCpu.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Input.h"
#include "Framework/Common/MemoryDebugService.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/UIRenderer.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <format>
#include <functional>
#include <limits>
#include <numeric>

namespace Ailu::Editor
{
    using namespace UI;
    namespace
    {
        String CpuBytes(u64 value)
        {
            if (value >= 1048576u) return std::format("{:.2f} MiB", static_cast<f64>(value) / 1048576.0);
            if (value >= 1024u) return std::format("{:.2f} KiB", static_cast<f64>(value) / 1024.0);
            return std::format("{} B", value);
        }

        String CpuBytes(std::optional<u64> value)
        { return value ? CpuBytes(*value) : "Unavailable"; }

        String CoverageText(const MemoryDomainCoverage &coverage)
        {
            return std::format("{} | {} / {} included | {} truncated | {}", MemoryCoverageStatusToCString(coverage._status),
                               coverage._included_count, coverage._source_count, coverage._truncated_count,
                               coverage._note.empty() ? "No coverage note" : coverage._note);
        }

        template<typename T>
        void ReleaseVectorStorage(Vector<T> &values)
        {
            Vector<T> empty;
            values.swap(empty);
        }

        String Lower(String text)
        {
            std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return text;
        }

        const char *CpuBlockName(EAllocatorBlockState state)
        {
            switch (state)
            {
                case EAllocatorBlockState::kUsed:
                    return "Used";
                case EAllocatorBlockState::kPendingRemoteFree:
                    return "Pending remote free";
                case EAllocatorBlockState::kCorrupted:
                    return "Corruption";
                default:
                    return "Free";
            }
        }

        const char *CpuEventName(EMemoryEventType type)
        {
            const char *names[] = {"Alloc", "Free", "Remote free", "Page create", "Page release", "Invalid free", "Double free", "Guard corruption", "Leak"};
            const auto index = static_cast<size_t>(type);
            return index < std::size(names) ? names[index] : "Unknown";
        }

        Text *CpuText(UIElement *parent, const String &text, f32 height = 24.0f)
        {
            auto *label = parent->AddChild<Text>(text);
            label->FontSize(11.5f);
            label->SetFontRole(EUIFontRole::kMonospace);
            label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, height});
            label->SetSelectable(true);
            return label;
        }

        class CpuPageGrid final : public UIElement
        {
        public:
            CpuPageGrid() : UIElement("MemoryInsights.Cpu.PageGrid")
            {
                SetWantsMouseEvents(true);
                SetInteractiveEnabled(true);
                OnMouseDown() += [this](UIEvent &event)
                {
                    if (event._key_code != EKey::kLBUTTON) return;
                    const auto rect = GetContentRect();
                    const auto local = event._mouse_position - rect.xy;
                    if (local.x < 0 || local.y < 0 || local.x >= rect.z) return;
                    const u32 index = static_cast<u32>(local.y / kCellStep) * kColumns + static_cast<u32>(local.x / kCellStep);
                    if (index >= _page._block_count || static_cast<u32>(local.x / kCellStep) >= kColumns) return;
                    if (_on_block)
                        _on_block(std::format("Block {} | 0x{:X} | {} | {} B", index, _page._block_begin + static_cast<u64>(index) * _page._block_size,
                                              _map_available ? CpuBlockName(_page._block_states[index]) : "Unavailable (incomplete producer bitmap)",
                                              _page._block_size));
                    event._is_handled = true;
                };
            }
            void SetPage(const AllocatorPageSnapshot &page)
            {
                _page = page;
                const auto occupied = std::count_if(page._block_states.begin(), page._block_states.end(),
                                                    [](EAllocatorBlockState state) { return state != EAllocatorBlockState::kFree; });
                _map_available = page._block_states.size() == page._block_count && occupied == page._used_count &&
                                 static_cast<u64>(page._used_count) + page._free_count == page._block_count;
                SetTooltip(_map_available ? "Captured block occupancy" : "Unavailable: producer bitmap does not match page occupancy counts.");
                InvalidateLayout();
                InvalidatePaint();
            }
            bool IsMapAvailable() const { return _map_available; }
            Vector2f MeasureDesiredSize() override
            { return {kColumns * kCellStep, _map_available ? std::max(28.0f, ((_page._block_count + kColumns - 1u) / kColumns) * kCellStep) : 28.0f}; }
            std::function<void(const String &)> _on_block;

        protected:
            void RenderImpl(UIRenderer &renderer) override
            {
                const auto rect = GetContentRect();
                const UIColorTokens fallback;
                const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
                if (!_map_available)
                {
                    renderer.DrawText("Block map: Unavailable (producer coverage mismatch)", rect.xy, 11.5f, colors._text_disabled);
                    return;
                }
                for (u32 index = 0; index < _page._block_count; ++index)
                {
                    Color color = colors._border;
                    if (index < _page._block_states.size())
                    {
                        const auto state = _page._block_states[index];
                        if (state == EAllocatorBlockState::kUsed) color = colors._accent;
                        else if (state == EAllocatorBlockState::kPendingRemoteFree)
                            color = Colors::kOrange;
                        else if (state == EAllocatorBlockState::kCorrupted)
                            color = Colors::kRed;
                    }
                    UIBrush brush;
                    brush._type = EUIBrushType::kColor;
                    brush._tint = color;
                    renderer.DrawQuad({rect.x + (index % kColumns) * kCellStep, rect.y + (index / kColumns) * kCellStep, kCellStep - 3.0f, kCellStep - 3.0f},
                                      brush);
                }
            }

        private:
            static constexpr u32 kColumns = 32u;
            static constexpr f32 kCellStep = 14.0f;
            AllocatorPageSnapshot _page;
            bool _map_available = true;
        };
    }// namespace

    class MemoryInsightsCpuPanel::Impl
    {
    public:
        class Source final : public TableDataSource
        {
        public:
            Impl *_owner = nullptr;
            i32 _kind = 0;
            i32 _sort_column = -1;
            bool _ascending = true;
            Vector<size_t> _rows;
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                if (row < 0 || row >= GetRowCount()) return {};
                return _owner->Cell(_kind, _rows[row], column);
            }
            bool OnCellClicked(i32 row, i32) override
            {
                if (row < 0 || row >= GetRowCount()) return false;
                if (_kind == 1)
                {
                    _owner->SelectArena(_rows[row]);
                    return true;
                }
                if (_kind == 2)
                {
                    if (const auto *bin = _owner->SelectedBin()) _owner->CapturePage(bin->_page_addresses[_rows[row]]);
                    return true;
                }
                return false;
            }
            bool OnCellDoubleClicked(i32 row, i32) override
            {
                if (_kind != 5 || row < 0 || row >= GetRowCount()) return false;
                _owner->SelectOwnerRow(_rows[row], true);
                return true;
            }
            void Sort(i32 column, bool ascending) override
            {
                _sort_column = column;
                _ascending = ascending;
                std::stable_sort(_rows.begin(), _rows.end(),
                                 [this, column, ascending](size_t a, size_t b)
                                 {
                                     const auto left = _owner->Number(_kind, a, column), right = _owner->Number(_kind, b, column);
                                     const bool less = left && right ? *left < *right : _owner->Cell(_kind, a, column) < _owner->Cell(_kind, b, column);
                                     const bool equal = left && right ? *left == *right : _owner->Cell(_kind, a, column) == _owner->Cell(_kind, b, column);
                                     return !equal && (ascending ? less : !less);
                                 });
            }
        };

        Ref<Border> _root = MakeRef<Border>();
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        AllocatorSnapshot _snapshot;
        EngineMemoryInventorySnapshot _owner_inventory;
        Vector<AllocatorAllocationSnapshot> _manual_owner_allocations;
        Vector<MemoryDebugEvent> _events;
        struct OwnerRowRef { size_t _object = 0u, _tag = 0u; };
        Vector<OwnerRowRef> _owner_rows;
        std::array<Source, 6> _sources;
        std::array<UITableElement *, 6> _tables{};
        std::array<VerticalBox *, 5> _views{};
        std::array<Button *, 5> _tabs{};
        Text *_summary = nullptr, *_errors = nullptr, *_coverage = nullptr, *_page_status = nullptr, *_block_status = nullptr;
        Text *_owner_status = nullptr, *_owner_inspector = nullptr;
        String _owner_status_summary;
        CpuPageGrid *_grid = nullptr;
        Dropdown *_bin_picker = nullptr;
        InputBlock *_thread_input = nullptr;
        InputBlock *_search_input = nullptr;
        Button *_owner_clear = nullptr;
        CheckBox *_track = nullptr;
        Vector<u32> _bin_ids;
        String _search;
        u64 _thread = 0u, _min_bytes = 0u, _max_bytes = ~u64(0), _epoch = 0u, _page_epoch = 0u, _page_address = 0u;
        ObjectId _owner_filter = kInvalidObjectId;
        f64 _owner_capture_time = 0.0;
        u32 _selected_bin = kInvalidAllocatorIndex;
        AllocatorPageSnapshot _page;
        bool _show_empty = true, _show_system = true, _synchronizing = false, _allocations_truncated = false, _has_manual_owner_capture = false;
        bool _manual_owner_rows_truncated = false, _owner_rows_truncated = false;

        Impl()
        {
            _root->Name("MemoryInsights.Cpu.Root");
            auto *outer = _root->AddChild<VerticalBox>();
            outer->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            outer->SetPadding(Padding(8.0f));
            auto *control_scroll = outer->AddChild<ScrollView>();
            control_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 34});
            auto *controls = control_scroll->AddChild<HorizontalBox>();
            const Weak<u8> lifetime = _lifetime;
            _track = Toggle(controls, "Track live", "MemoryInsights.Cpu.Track", MemoryDebugService::Get().IsTrackLeaksEnabled(),
                            [this](bool value)
                            {
                                MemoryDebugService::Get().SetTrackLeaks(value);
                                _has_manual_owner_capture = false;
                                _manual_owner_allocations.clear();
                                Refresh();
                            });
            Toggle(controls, "Show empty", "MemoryInsights.Cpu.ShowEmpty", true,
                   [this](bool value)
                   {
                       _show_empty = value;
                       Rebuild();
                   });
            Toggle(controls, "Show system", "MemoryInsights.Cpu.ShowSystem", true,
                   [this](bool value)
                   {
                       _show_system = value;
                       Rebuild();
                   });
            auto *clear = controls->AddChild<Button>("Clear events");
            clear->Name("MemoryInsights.Cpu.ClearEvents");
            clear->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({100, 26});
            clear->OnMouseClick() += [this, lifetime](UIEvent &)
            {
                if (!lifetime.expired())
                {
                    MemoryDebugService::Get().ClearEvents();
                    Refresh();
                }
            };
            _owner_clear = controls->AddChild<Button>("Owner filter: All");
            _owner_clear->Name("MemoryInsights.Cpu.ClearOwnerFilter");
            _owner_clear->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({188, 26});
            _owner_clear->SetInteractiveEnabled(false);
            _owner_clear->OnMouseClick() += [this, lifetime](UIEvent &)
            {
                if (!lifetime.expired()) ClearOwnerFilter();
            };
            auto *filters_scroll = outer->AddChild<ScrollView>();
            filters_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 34});
            auto *filters = filters_scroll->AddChild<HorizontalBox>();
            _search_input = Input(filters, "File / function / tag / Owner", "MemoryInsights.Cpu.Search", "", 210);
            _search_input->SetTooltip("Allocations and Events: file/function/tag. Owners: name/type/ObjectId/Tag.");
            _search_input->_on_content_changed += [this, lifetime](const String &text)
            {
                if (!lifetime.expired())
                {
                    _search = Lower(text);
                    Rebuild();
                }
            };
            _thread_input = NumberFilter(filters, "Thread (0 = all)", "MemoryInsights.Cpu.Thread", _thread, 125);
            NumberFilter(filters, "Min bytes", "MemoryInsights.Cpu.MinBytes", _min_bytes, 105);
            NumberFilter(filters, "Max bytes", "MemoryInsights.Cpu.MaxBytes", _max_bytes, 150);
            _summary = CpuText(outer, "CPU allocator: awaiting detailed refresh");
            _summary->Name("MemoryInsights.Cpu.Summary");
            _errors = CpuText(outer, "Diagnostics: awaiting refresh");
            _errors->Name("MemoryInsights.Cpu.Errors");
            _coverage = CpuText(outer, "CPU reserved / requested is overhead; Scratch aggregate: Unavailable.");
            _coverage->Name("MemoryInsights.Cpu.Coverage");
            auto *tabs = outer->AddChild<HorizontalBox>();
            tabs->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 32});
            const char *names[] = {"Allocators", "Pages", "Owners", "Allocations", "Events"};
            for (i32 i = 0; i < 5; ++i)
            {
                auto *tab = tabs->AddChild<Button>(names[i]);
                _tabs[i] = tab;
                tab->Name(std::format("MemoryInsights.Cpu.{}", names[i]));
                tab->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({110, 26}).Margin(Padding(0, 0, 6, 0));
                tab->OnMouseClick() += [this, lifetime, i](UIEvent &)
                {
                    if (!lifetime.expired()) Show(i);
                };
            }
            auto *host = outer->AddChild<VerticalBox>();
            host->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            for (i32 i = 0; i < 5; ++i)
            {
                _views[i] = host->AddChild<VerticalBox>();
                _views[i]->Name(std::format("MemoryInsights.Cpu.View{}", i));
                _views[i]->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            }
            CpuText(_views[0], "BINS - select a row to inspect pages");
            Table(_views[0], 0, "MemoryInsights.Cpu.Bins",
                  {"Size", "Partial", "Full", "Empty", "Active", "Free", "Requested", "Capacity", "Reserved", "Overhead", "Remote free", "Pending"}, 180);
            CpuText(_views[0], "ARENAS / THREADS - select to filter; select again to clear");
            Table(_views[0], 1, "MemoryInsights.Cpu.Arenas", {"Arena", "Thread", "Allocations", "Frees", "Pages", "Requested", "Reserved", "Peak"});
            _tables[0]->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || _synchronizing || row < 0 || row >= _sources[0].GetRowCount()) return;
                _selected_bin = _snapshot._bins[_sources[0]._rows[row]]._bin_index;
                _page_address = 0u;
                RebuildPages();
                Show(1);
            };
            _tables[1]->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || _synchronizing || row < 0 || row >= _sources[1].GetRowCount()) return;
                SelectArena(_sources[1]._rows[row]);
            };
            _bin_picker = _views[1]->AddChild<Dropdown>();
            _bin_picker->Name("MemoryInsights.Cpu.BinPicker");
            _bin_picker->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 26});
            _bin_picker->_on_selected_changed += [this, lifetime](i32 index)
            {
                if (lifetime.expired() || _synchronizing || index < 0 || index >= static_cast<i32>(_bin_ids.size())) return;
                _selected_bin = _bin_ids[index];
                _page_address = 0u;
                RebuildPages();
            };
            auto *page_split = _views[1]->AddChild<SplitView>();
            page_split->SetRatio(0.27f);
            page_split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *page_list = page_split->AddChild<VerticalBox>();
            Table(page_list, 2, "MemoryInsights.Cpu.PagesTable", {"Page address"});
            auto *inspector = page_split->AddChild<VerticalBox>();
            inspector->SetPadding(Padding(8));
            _page_status = CpuText(inspector, "Select a page to capture occupancy. Address generation: Unavailable.", 46);
            _page_status->Name("MemoryInsights.Cpu.PageStatus");
            _block_status = CpuText(inspector, "Click a block to inspect its address and state.", 28);
            _block_status->Name("MemoryInsights.Cpu.BlockStatus");
            CpuText(inspector, "Used = accent | Free = border | Page remote/corruption state: Unavailable");
            auto *grid_scroll = inspector->AddChild<ScrollView>();
            grid_scroll->Name("MemoryInsights.Cpu.GridScroll");
            grid_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _grid = grid_scroll->AddChild<CpuPageGrid>();
            _grid->_on_block = [this, lifetime](const String &text)
            {
                if (!lifetime.expired()) _block_status->SetText(text);
            };
            _tables[2]->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || _synchronizing || row < 0 || row >= _sources[2].GetRowCount()) return;
                const auto *bin = SelectedBin();
                if (!bin) return;
                CapturePage(bin->_page_addresses[_sources[2]._rows[row]]);
            };
            auto *owner_tools = _views[2]->AddChild<HorizontalBox>();
            owner_tools->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 30});
            auto *capture_owners = owner_tools->AddChild<Button>("Capture Owner details");
            capture_owners->Name("MemoryInsights.Cpu.CaptureOwners");
            capture_owners->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({168, 26});
            capture_owners->OnMouseClick() += [this, lifetime](UIEvent &)
            {
                if (!lifetime.expired()) CaptureOwners();
            };
            _owner_status = CpuText(_views[2], "Detailed Object/Owner capture has not been requested.", 58);
            _owner_status->Name("MemoryInsights.Cpu.OwnerCoverage");
            auto *owner_split = _views[2]->AddChild<SplitView>();
            owner_split->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            owner_split->SetRatio(0.64f);
            auto *owner_list = owner_split->AddChild<VerticalBox>();
            CpuText(owner_list, "Each row is an ObjectId / Tag view; Payload and Allocation remain separate domains.", 24);
            Table(owner_list, 5, "MemoryInsights.Cpu.OwnerTable",
                  {"ObjectId", "Name", "Type", "Tag", "Payload Used", "Payload Capacity", "CPU Requested", "Allocator Charge", "Count"});
            _tables[5]->_on_selection_changed += [this, lifetime](i32 row)
            {
                if (lifetime.expired() || _synchronizing || row < 0 || row >= _sources[5].GetRowCount()) return;
                SelectOwnerRow(_sources[5]._rows[row], false);
            };
            auto *owner_details = owner_split->AddChild<VerticalBox>();
            CpuText(owner_details, "OBJECT MEMORY INSPECTOR", 22)->SetFontRole(EUIFontRole::kMonospace);
            auto *owner_detail_scroll = owner_details->AddChild<ScrollView>();
            owner_detail_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _owner_inspector = owner_detail_scroll->AddChild<Text>("Select an Owner row to inspect all four accounting domains.");
            _owner_inspector->Name("MemoryInsights.Cpu.OwnerInspector");
            _owner_inspector->SetFontRole(EUIFontRole::kMonospace);
            _owner_inspector->SetAutoWrap(true);
            _owner_inspector->FontSize(11.5f);
            _owner_inspector->SetSelectable(true);
            _owner_inspector->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);

            CpuText(_views[3],
                    "Track live populates periodic details. Owner selection captures once on demand; per-owner rows may be Unavailable. Rows cap at 8192.");
            Table(_views[3], 3, "MemoryInsights.Cpu.LiveTable",
                  {"Address", "Thread", "Arena", "Size", "Alignment", "File", "Line", "Tag", "Function", "Owner ID"});
            Table(_views[4], 4, "MemoryInsights.Cpu.EventsTable",
                  {"Sequence", "Type", "Thread", "Arena", "Size", "Alignment", "Address", "File", "Line", "Tag", "Function", "Owner ID"});
            Show(0);
        }

        ~Impl()
        {
            _lifetime.reset();
            for (auto *table: _tables)
                if (table) table->SetDataSource(nullptr);
            _root->ClearChildren();
        }

        CheckBox *Toggle(HorizontalBox *parent, const char *caption, const char *name, bool value, std::function<void(bool)> callback)
        {
            auto *toggle = parent->AddChild<CheckBox>();
            toggle->Name(name);
            toggle->SetChecked(value, false);
            toggle->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({24, 26});
            auto *label = parent->AddChild<Text>(caption);
            label->FontSize(11.5f);
            label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({96, 26});
            const Weak<u8> lifetime = _lifetime;
            toggle->_on_click += [lifetime, callback = std::move(callback)](bool checked)
            {
                if (!lifetime.expired()) callback(checked);
            };
            return toggle;
        }
        InputBlock *Input(HorizontalBox *parent, const char *caption, const char *name, const String &value, f32 width)
        {
            auto *input = parent->AddChild<InputBlock>(value);
            input->Name(name);
            input->SetPlaceholder(caption);
            input->SetTooltip(caption);
            input->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 26}).Margin(Padding(0, 0, 8, 0));
            return input;
        }
        InputBlock *NumberFilter(HorizontalBox *parent, const char *caption, const char *name, u64 &value, f32 width)
        {
            auto *input = Input(parent, caption, name, std::to_string(value), width);
            const Weak<u8> lifetime = _lifetime;
            input->_on_content_changed += [this, lifetime, target = &value](const String &text)
            {
                if (lifetime.expired()) return;
                u64 parsed = 0u;
                const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
                if (result.ec == std::errc{} && result.ptr == text.data() + text.size())
                {
                    *target = parsed;
                    Rebuild();
                }
            };
            return input;
        }
        void Table(VerticalBox *parent, i32 kind, const char *name, std::initializer_list<const char *> names, f32 height = 0)
        {
            auto *table = parent->AddChild<UITableElement>();
            _tables[kind] = table;
            table->Name(name);
            table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, height ? ESizePolicy::kFixed : ESizePolicy::kFill).Size({0, height});
            size_t column_index = 0u;
            const f32 owner_widths[] = {175.0f, 150.0f, 135.0f, 80.0f, 125.0f, 135.0f, 130.0f, 135.0f, 80.0f};
            for (auto column_name: names)
            {
                TableColumn column;
                column._name = column_name;
                column._width = kind == 5 ? owner_widths[column_index] : 90.0f;
                column._sortable = true;
                column._stretch = StringView(column_name) == "File" || StringView(column_name) == "Page address";
                table->AddColumn(column);
                ++column_index;
            }
            table->GetStyleOverride().SetRowHeight(24);
            table->GetStyleOverride().SetFontRole(EUIFontRole::kMonospace);
            table->GetStyleOverride().SetFontSize(11.5f);
            _sources[kind]._owner = this;
            _sources[kind]._kind = kind;
            table->SetDataSource(&_sources[kind]);
        }
        void Show(i32 view)
        {
            for (i32 i = 0; i < 5; ++i)
            {
                _views[i]->SetVisibility(i == view ? EVisibility::kVisible : EVisibility::kCollapsed);
                _tabs[i]->SetStyleId(i == view ? "Primary" : "Default");
            }
        }

        void CaptureOwners()
        {
            _owner_inventory = MemoryDebugService::Get().CaptureEngineInventory(
                kMemoryInventoryMaxExportLimit, 0u, true, 0u, true, kMemoryInventoryMaxExportLimit);
            _owner_filter = kInvalidObjectId;
            _has_manual_owner_capture = false;
            _manual_owner_allocations.clear();
            _manual_owner_rows_truncated = false;
            _allocations_truncated = false;
            _owner_capture_time = _owner_inventory._stats._time_sec;
            _owner_rows.clear();
            _sources[5]._rows.clear();
            _owner_rows_truncated = false;
            for (size_t object_index = 0u; object_index < _owner_inventory._objects.size(); ++object_index)
            {
                const auto &object = _owner_inventory._objects[object_index];
                if (object._object_id == kInvalidObjectId) continue;
                if (object._cpu_tags.empty())
                {
                    if (_owner_rows.size() == kMemoryInventoryMaxExportLimit) { _owner_rows_truncated = true; break; }
                    _owner_rows.push_back({object_index, std::numeric_limits<size_t>::max()});
                }
                else
                    for (size_t tag_index = 0u; tag_index < object._cpu_tags.size(); ++tag_index)
                    {
                        if (_owner_rows.size() == kMemoryInventoryMaxExportLimit) { _owner_rows_truncated = true; break; }
                        _owner_rows.push_back({object_index, tag_index});
                    }
                if (_owner_rows_truncated) break;
            }
            const auto &coverage = _owner_inventory._object_coverage;
            _owner_status_summary = std::format(
                "Session {} | Objects {}/{} captured{}\n"
                "Payload {} | CPU Owner {} | GPU Logical {} | GPU Physical {}\n"
                "Unowned CPU requested {} | GPU physical {}",
                _owner_inventory._session_id, coverage._captured_object_count, coverage._object_count,
                coverage._partial ? std::format(" | PARTIAL: {} truncated", coverage._truncated_object_count) : "",
                MemoryCoverageStatusToCString(coverage._cpu_payload._status),
                MemoryCoverageStatusToCString(coverage._cpu_allocation._status),
                MemoryCoverageStatusToCString(coverage._gpu_logical._status),
                MemoryCoverageStatusToCString(coverage._gpu_physical._status),
                CpuBytes(coverage._unowned_cpu_requested_bytes), CpuBytes(coverage._unowned_gpu_physical_bytes));
            if (_owner_rows_truncated)
                _owner_status_summary += std::format(" | PARTIAL: Owner/Tag display rows capped at {}", kMemoryInventoryMaxExportLimit);
            _owner_status->SetText(_owner_status_summary + std::format(
                "\nObject snapshot {:.2f}s; click to inspect, double-click to open active allocations.", _owner_capture_time));
            _owner_status->SetTooltip(coverage._coverage_note);
            ReleaseVectorStorage(_owner_inventory._gpu_resources);
            ReleaseVectorStorage(_owner_inventory._stats._gpu_memory._heaps);
            ReleaseVectorStorage(_owner_inventory._stats._gpu_memory._allocations);
            ReleaseVectorStorage(_owner_inventory._stats._gpu_memory._fallbacks);
            ReleaseVectorStorage(_owner_inventory._stats._cpu_assets._objects);
            ReleaseVectorStorage(_owner_inventory._stats._cpu_assets._types);
            ReleaseVectorStorage(_owner_inventory._stats._pools);
            ReleaseVectorStorage(_owner_inventory._stats._recent_markers);
            _tables[5]->Refresh();
            _synchronizing = true;
            _tables[5]->ClearSelection();
            _synchronizing = false;
            _owner_clear->SetText("Owner filter: All");
            _owner_clear->SetTooltip("No Owner filter. Double-click an Owner row to filter Allocations and Events.");
            _owner_clear->SetInteractiveEnabled(_owner_filter != kInvalidObjectId);
            _owner_inspector->SetText(
                "Select an Object row to inspect all four domains. Missing domains remain Unavailable; Partial means bounded or incomplete source coverage.");
            Rebuild();
        }

        const Vector<AllocatorAllocationSnapshot> &AllocationRows() const
        { return _has_manual_owner_capture ? _manual_owner_allocations : _snapshot._allocations; }

        void ClearOwnerFilter()
        {
            _owner_filter = kInvalidObjectId;
            _has_manual_owner_capture = false;
            _manual_owner_allocations.clear();
            _manual_owner_rows_truncated = false;
            _allocations_truncated = false;
            _owner_clear->SetText("Owner filter: All");
            _owner_clear->SetTooltip("No Owner filter. Double-click an Owner row to filter Allocations and Events.");
            _owner_clear->SetInteractiveEnabled(false);
            Rebuild();
        }

        void SelectOwnerRow(size_t row, bool open_allocations)
        {
            if (row >= _owner_rows.size()) return;
            const auto &reference = _owner_rows[row];
            if (reference._object >= _owner_inventory._objects.size()) return;
            const auto &object = _owner_inventory._objects[reference._object];
            _owner_inspector->SetText(InspectObject(object));
            if (!open_allocations) return;
            _search.clear();
            _search_input->SetContent({}, false);
            _owner_filter = object._object_id;
            CaptureOwnerAllocationRows(_owner_filter);
            _owner_clear->SetText(std::format("Clear Owner {}", _owner_filter));
            _owner_clear->SetTooltip(std::format("Allocations and Events are filtered to Owner {}. Click to clear.", _owner_filter));
            _owner_clear->SetInteractiveEnabled(_owner_filter != kInvalidObjectId);
            if (_manual_owner_rows_truncated)
                _owner_inspector->SetText(_owner_inspector->GetText() +
                    "\n\nCPU allocation records: PARTIAL (8192 row limit). Owner aggregate values above come from the full bounded owner capture.");
            Show(3);
            Rebuild();
            const auto selected = std::find(_sources[5]._rows.begin(), _sources[5]._rows.end(), row);
            _synchronizing = true;
            _tables[5]->SetSelectedRow(selected == _sources[5]._rows.end() ? -1 : static_cast<i32>(std::distance(_sources[5]._rows.begin(), selected)));
            _synchronizing = false;
        }

        void CaptureOwnerAllocationRows(ObjectId owner_id)
        {
            if (_owner_inventory._object_coverage._cpu_allocation._status == EMemoryCoverageStatus::kUnavailable)
            {
                _manual_owner_allocations.clear();
                _manual_owner_rows_truncated = false;
                _has_manual_owner_capture = true;
                _owner_capture_time = _owner_inventory._stats._time_sec;
                _allocations_truncated = false;
                _owner_status->SetText(_owner_status_summary +
                    "\nActive Owner allocation records: Unavailable for this capture; missing values are not zero.");
                return;
            }
            MemoryDebugService::Get().RefreshAllocatorSnapshot();
            _snapshot = MemoryDebugService::Get().CurrentSnapshot();
            Vector<AllocatorAllocationSnapshot> active;
            Allocator::Get().CaptureActiveAllocations(active);
            _manual_owner_allocations.clear();
            _manual_owner_rows_truncated = false;
            for (const auto &allocation : active)
                if (allocation._owner_id == owner_id)
                {
                    if (_manual_owner_allocations.size() == kMemoryInventoryMaxExportLimit)
                    {
                        _manual_owner_rows_truncated = true;
                        break;
                    }
                    _manual_owner_allocations.push_back(allocation);
                }
            _has_manual_owner_capture = true;
            _owner_capture_time = _snapshot._time_sec;
            _allocations_truncated = _manual_owner_rows_truncated;
            _owner_status->SetText(_owner_status_summary + std::format(
                "\nOwner {} active allocation capture {:.2f}s: {} records{}{}", owner_id, _owner_capture_time,
                _manual_owner_allocations.size(), _manual_owner_rows_truncated ? " PARTIAL (allocation row limit)" : "",
                _owner_rows_truncated ? " | PARTIAL (Owner tag row limit)" : ""));
        }

        String InspectObject(const ObjectMemorySnapshot &object) const
        {
            String text = std::format("Object Memory Inspector\n\nObjectId: {}\nName: {}\nType: {}\nAsset GUID: {}\nSession: {}{}\n",
                object._object_id, object._name.empty() ? "Unavailable" : object._name,
                object._type.empty() ? "Unavailable" : object._type,
                object._asset_guid ? *object._asset_guid : "Unavailable", _owner_inventory._session_id,
                object._partial ? "\nStatus: PARTIAL" : "");
            text += std::format("\nCPU PAYLOAD\nUsed: {}\nCapacity: {}\nCoverage: {}\n",
                CpuBytes(object._cpu_payload_used_bytes), CpuBytes(object._cpu_payload_capacity_bytes), CoverageText(object._cpu_payload_coverage));
            text += std::format("\nCPU ALLOCATION\nRequested: {}\nAllocator charge: {}\nAllocation count: {}\nCoverage: {}\n",
                CpuBytes(object._cpu_allocation_requested_bytes), CpuBytes(object._cpu_allocator_charge_bytes),
                object._cpu_allocation_count ? std::to_string(*object._cpu_allocation_count) : "Unavailable",
                CoverageText(object._cpu_allocation_coverage));
            text += "CPU tag breakdown:";
            if (object._cpu_tags.empty()) text += "\nUnavailable / no captured Owner allocation rows";
            for (const auto &tag : object._cpu_tags)
                text += std::format("\n{} | {} requested | {} charge | {} allocations", MemoryTagToString(tag._tag),
                                    CpuBytes(tag._requested_bytes), CpuBytes(tag._allocator_charge_bytes), tag._allocation_count);
            text += std::format("\n\nGPU LOGICAL\nBytes: {}\nResource count: {}\nCoverage: {}\n",
                CpuBytes(object._gpu_logical_bytes), object._gpu_resource_count ? std::to_string(*object._gpu_resource_count) : "Unavailable",
                CoverageText(object._gpu_logical_coverage));
            text += std::format("\nGPU PHYSICAL\nManaged total: {}\nLive: {}\nRetiring: {}\nPlaced: {}\nCommitted: {}\n"
                                "Allocation count: {}\nRetiring allocations: {}\nCoverage: {}\n",
                CpuBytes(object._gpu_physical_bytes), CpuBytes(object._gpu_live_bytes), CpuBytes(object._gpu_retiring_bytes),
                CpuBytes(object._gpu_placed_bytes), CpuBytes(object._gpu_committed_bytes),
                object._gpu_allocation_count ? std::to_string(*object._gpu_allocation_count) : "Unavailable",
                object._gpu_retiring_allocation_count ? std::to_string(*object._gpu_retiring_allocation_count) : "Unavailable",
                CoverageText(object._gpu_physical_coverage));
            text += "\nPayload and CPU allocation are independent domains. GPU logical and physical are independent domains. Values are never summed.";
            return text;
        }
        const AllocatorBinSnapshot *SelectedBin() const
        {
            const auto found =
                    std::find_if(_snapshot._bins.begin(), _snapshot._bins.end(), [this](const auto &bin) { return bin._bin_index == _selected_bin; });
            return found == _snapshot._bins.end() ? nullptr : &*found;
        }
        void SelectArena(size_t row)
        {
            const u64 thread = _snapshot._arenas[row]._thread_id;
            _thread = _thread == thread ? 0u : thread;
            _thread_input->SetContent(std::to_string(_thread), false);
            Rebuild();
        }
        void CapturePage(u64 address)
        {
            AllocatorPageSnapshot page;
            if (MemoryDebugService::Get().CaptureAllocatorPage(address, page) && page._bin_index == _selected_bin && (!_thread || page._thread_id == _thread))
            {
                _page = std::move(page);
                _page_address = address;
                _page_epoch = _epoch;
                _block_status->SetText("Click a block in this captured page to inspect it.");
            }
            else
                _page_address = 0u;
            PageStatus();
            _synchronizing = true;
            i32 selected = -1;
            if (const auto *bin = SelectedBin())
                for (i32 i = 0; i < _sources[2].GetRowCount(); ++i)
                    if (bin->_page_addresses[_sources[2]._rows[i]] == _page_address)
                    {
                        selected = i;
                        break;
                    }
            _tables[2]->SetSelectedRow(selected);
            _synchronizing = false;
        }
        void Refresh()
        {
            auto &service = MemoryDebugService::Get();
            service.RefreshAllocatorSnapshot();
            _snapshot = service.CurrentSnapshot();
            _events = service.RecentEvents();
            ++_epoch;
            if (_has_manual_owner_capture)
            {
                _allocations_truncated = _manual_owner_rows_truncated;
            }
            else
            {
                _allocations_truncated = _snapshot._allocations.size() > kMemoryInventoryMaxExportLimit;
                if (_allocations_truncated) _snapshot._allocations.resize(kMemoryInventoryMaxExportLimit);
            }
            _track->SetChecked(service.IsTrackLeaksEnabled(), false);
            const auto &g = _snapshot._global;
            _summary->SetText(std::format("Requested {} | Reserved {} | Peak {} / {} | {} active | {} pages ({} cached) | {} system",
                                          CpuBytes(g._requested_bytes), CpuBytes(g._reserved_bytes), CpuBytes(g._peak_requested_bytes),
                                          CpuBytes(g._peak_reserved_bytes), g._active_allocation_count, g._page_count, g._cached_empty_page_count,
                                          g._system_allocation_count));
            _errors->SetText(std::format("Invalid Free {} | Double Free {} | Guard Corruption {} | Dropped Events {}", g._invalid_free_count,
                                         g._double_free_count, g._guard_corruption_count, g._dropped_event_count));
            _coverage->SetText(std::format("Sample {:.2f}s | epoch {} | Overhead {} | Scratch aggregate: Unavailable{}",
                _snapshot._time_sec, _epoch,
                g._requested_bytes ? std::format("{:.2f}x", static_cast<f64>(g._reserved_bytes) / g._requested_bytes) : "N/A",
                _allocations_truncated ? (_has_manual_owner_capture ? " | Owner allocation rows truncated (8192)" : " | Live rows truncated (8192)") : ""));
            Rebuild();
        }
        bool MatchesOwner(size_t row) const
        {
            if (_search.empty() || row >= _owner_rows.size()) return true;
            const auto &reference = _owner_rows[row];
            if (reference._object >= _owner_inventory._objects.size()) return false;
            const auto &object = _owner_inventory._objects[reference._object];
            const String tag_name = reference._tag < object._cpu_tags.size()
                ? String(MemoryTagToString(object._cpu_tags[reference._tag]._tag)) : "Unavailable";
            const String searchable = Lower(std::format("{} {} {} {}", object._name, object._type, object._object_id, tag_name));
            return searchable.find(_search) != String::npos;
        }

        bool Matches(const char *file, const char *function, const char *tag, u64 thread, u64 size, u32 bin, ObjectId owner_id) const
        {
            if (_owner_filter != kInvalidObjectId && owner_id != _owner_filter) return false;
            if ((_thread && thread != _thread) || size < _min_bytes || size > _max_bytes || (!_show_system && bin == kInvalidAllocatorIndex)) return false;
            return _search.empty() || Lower(std::format("{} {} {}", file ? file : "", function ? function : "", tag ? tag : "")).find(_search) != String::npos;
        }
        void Rebuild()
        {
            _synchronizing = true;
            for (auto &source: _sources) source._rows.clear();
            for (size_t i = 0; i < _snapshot._bins.size(); ++i)
                if (_show_empty || _snapshot._bins[i]._active_block_count) _sources[0]._rows.push_back(i);
            for (size_t i = 0; i < _snapshot._arenas.size(); ++i) _sources[1]._rows.push_back(i);
            const auto &allocation_rows = AllocationRows();
            for (size_t i = 0; i < allocation_rows.size(); ++i)
            {
                const auto &v = allocation_rows[i];
                if (Matches(v._file, v._function, v._tag, v._thread_id, v._requested_size, v._bin_index, v._owner_id))
                    _sources[3]._rows.push_back(i);
            }
            for (size_t i = _events.size(); i > 0; --i)
            {
                const auto &v = _events[i - 1u];
                if (Matches(v._file, v._function, v._tag, v._thread_id, v._requested_size, v._bin_index, v._owner_id))
                    _sources[4]._rows.push_back(i - 1u);
            }
            for (size_t row = 0u; row < _owner_rows.size() && _sources[5]._rows.size() < kMemoryInventoryMaxExportLimit; ++row)
                if (MatchesOwner(row)) _sources[5]._rows.push_back(row);
            Vector<String> labels;
            _bin_ids.clear();
            for (const auto &bin: _snapshot._bins)
                if (_show_empty || bin._active_block_count)
                {
                    labels.push_back(std::format("Bin {} B / {} pages", bin._block_size, bin._page_addresses.size()));
                    _bin_ids.push_back(bin._bin_index);
                }
            _bin_picker->SetItems(labels);
            const auto found = std::find(_bin_ids.begin(), _bin_ids.end(), _selected_bin);
            if (found != _bin_ids.end()) _bin_picker->SetSelectedIndex(static_cast<i32>(std::distance(_bin_ids.begin(), found)), false);
            else if (!_bin_ids.empty())
            {
                _selected_bin = _bin_ids.front();
                _bin_picker->SetSelectedIndex(0, false);
                _page_address = 0u;
            }
            RebuildPages();
            for (auto &source: _sources)
                if (source._sort_column >= 0) source.Sort(source._sort_column, source._ascending);
            for (i32 kind = 0; kind < 3; ++kind)
            {
                i32 selected = -1;
                for (i32 row = 0; row < _sources[kind].GetRowCount(); ++row)
                {
                    const size_t index = _sources[kind]._rows[row];
                    if ((kind == 0 && _snapshot._bins[index]._bin_index == _selected_bin) ||
                        (kind == 1 && _thread && _snapshot._arenas[index]._thread_id == _thread) ||
                        (kind == 2 && SelectedBin() && SelectedBin()->_page_addresses[index] == _page_address))
                    {
                        selected = row;
                        break;
                    }
                }
                _tables[kind]->SetSelectedRow(selected);
            }
            for (auto *table: _tables) table->Refresh();
            _owner_clear->SetInteractiveEnabled(_owner_filter != kInvalidObjectId);
            _synchronizing = false;
        }
        void RebuildPages()
        {
            _sources[2]._rows.clear();
            const auto *bin = SelectedBin();
            if (bin)
            {
                _sources[2]._rows.resize(bin->_page_addresses.size());
                std::iota(_sources[2]._rows.begin(), _sources[2]._rows.end(), size_t(0));
                if (std::find(bin->_page_addresses.begin(), bin->_page_addresses.end(), _page_address) == bin->_page_addresses.end()) _page_address = 0u;
            }
            else
                _page_address = 0u;
            _tables[2]->Refresh();
            PageStatus();
        }
        void PageStatus()
        {
            if (_page_address && _thread && _page._thread_id != _thread) _page_address = 0u;
            if (!_page_address)
            {
                _block_status->SetText("Select a page, then click a block to inspect it.");
                _page_status->SetTooltip({});
                _grid->SetPage({});
                _page_status->SetText("Select a page. Released / thread-mismatched pages are unavailable. Address generation: Unavailable.");
                return;
            }
            _grid->SetPage(_page);
            if (!_grid->IsMapAvailable()) _block_status->SetText("Block states: Unavailable. Producer bitmap does not match the page used/free counts.");
            _page_status->SetTooltip(std::format("Address range [0x{:X}, 0x{:X}); {} blocks. Snapshot values are never dereferenced after capture.",
                                                 _page._block_begin, _page._block_end, _page._block_count));
            _page_status->SetText(std::format(
                    "0x{:X} | Arena {} / Thread {} | {} B blocks | {} used / {} free\nEpoch {}{} | address generation: Unavailable; reselect to capture.",
                    _page_address, _page._arena_id, _page._thread_id, _page._block_size, _page._used_count, _page._free_count, _page_epoch,
                    _page_epoch == _epoch ? "" : " (stale)"));
        }

        std::optional<u64> Number(i32 kind, size_t row, i32 column) const
        {
            if (kind == 0)
            {
                const auto &v = _snapshot._bins[row];
                const u64 values[] = {v._block_size,        v._partial_page_count,       v._full_page_count, v._empty_page_count, v._active_block_count,
                                      v._free_block_count,  v._requested_bytes,          v._capacity_bytes,  v._reserved_bytes,   0u,
                                      v._remote_free_count, v._pending_remote_free_count};
                if (column != 9 && column >= 0 && column < 12) return values[column];
            }
            else if (kind == 1)
            {
                const auto &v = _snapshot._arenas[row];
                const u64 values[] = {v._arena_id,   v._thread_id,       v._allocation_count, v._free_count,
                                      v._page_count, v._requested_bytes, v._reserved_bytes,   v._peak_requested_bytes};
                if (column >= 0 && column < 8) return values[column];
            }
            else if (kind == 2)
            {
                const auto *bin = SelectedBin();
                if (bin && row < bin->_page_addresses.size()) return bin->_page_addresses[row];
            }
            else if (kind == 3)
            {
                const auto &v = AllocationRows()[row];
                const u64 values[] = {v._address, v._thread_id, v._arena_id, v._requested_size, v._alignment, 0u, v._line, 0u, 0u, v._owner_id};
                if (column >= 0 && column < 10 && column != 5 && column != 7 && column != 8) return values[column];
            }
            else if (kind == 4)
            {
                const auto &v = _events[row];
                const u64 values[] = {v._sequence, 0u, v._thread_id, v._arena_id, v._requested_size, v._alignment, v._address, 0u, v._line,
                                      0u, 0u, v._owner_id};
                if (column >= 0 && column < 12 && column != 1 && column != 7 && column != 9 && column != 10) return values[column];
            }
            else if (kind == 5)
            {
                const auto reference = _owner_rows[row];
                const auto &object = _owner_inventory._objects[reference._object];
                if (column == 0) return object._object_id;
                if (column == 4) return object._cpu_payload_used_bytes;
                if (column == 5) return object._cpu_payload_capacity_bytes;
                if (reference._tag < object._cpu_tags.size())
                {
                    const auto &tag = object._cpu_tags[reference._tag];
                    if (column == 6) return tag._requested_bytes;
                    if (column == 7) return tag._allocator_charge_bytes;
                    if (column == 8) return tag._allocation_count;
                }
                if (column == 6) return object._cpu_allocation_requested_bytes;
                if (column == 7) return object._cpu_allocator_charge_bytes;
                if (column == 8) return object._cpu_allocation_count;
            }
            return {};
        }
        String Cell(i32 kind, size_t row, i32 column) const
        {
            if (kind == 0)
            {
                const auto &v = _snapshot._bins[row];
                if (column >= 6 && column <= 8) return CpuBytes(*Number(kind, row, column));
                if (column == 9) return v._requested_bytes ? std::format("{:.2f}x", static_cast<f64>(v._reserved_bytes) / v._requested_bytes) : "N/A";
            }
            else if (kind == 1 && column >= 5)
                return CpuBytes(*Number(kind, row, column));
            else if (kind == 2)
            {
                const auto number = Number(kind, row, column);
                return number ? std::format("0x{:X}", *number) : "Unavailable";
            }
            else if (kind == 3)
            {
                const auto &v = AllocationRows()[row];
                if (column == 0) return std::format("0x{:X}", v._address);
                if (column == 3) return CpuBytes(v._requested_size);
                if (column == 5) return v._file ? v._file : "";
                if (column == 7) return v._tag ? v._tag : "";
                if (column == 8) return v._function ? v._function : "";
                if (column == 9) return v._owner_id == kInvalidObjectId ? "Unowned" : std::to_string(v._owner_id);
            }
            else if (kind == 4)
            {
                const auto &v = _events[row];
                if (column == 1) return CpuEventName(v._type);
                if (column == 4) return CpuBytes(v._requested_size);
                if (column == 6) return std::format("0x{:X}", v._address);
                if (column == 7) return v._file ? v._file : "";
                if (column == 9) return v._tag ? v._tag : "";
                if (column == 10) return v._function ? v._function : "";
                if (column == 11) return v._owner_id == kInvalidObjectId ? "Unowned" : std::to_string(v._owner_id);
            }
            else if (kind == 5)
            {
                const auto reference = _owner_rows[row];
                const auto &object = _owner_inventory._objects[reference._object];
                if (column == 0) return std::to_string(object._object_id);
                if (column == 1)
                    return object._name.empty() ? "Unavailable" : object._partial ? object._name + " [PARTIAL]" : object._name;
                if (column == 2) return object._type.empty() ? "Unavailable" : object._type;
                if (column == 3)
                    return reference._tag < object._cpu_tags.size() ? String(MemoryTagToString(object._cpu_tags[reference._tag]._tag))
                        : object._cpu_allocation_coverage._status == EMemoryCoverageStatus::kUnavailable ? "Unavailable" : "No captured tag row";
                if (column == 4) return CpuBytes(object._cpu_payload_used_bytes);
                if (column == 5) return CpuBytes(object._cpu_payload_capacity_bytes);
                if (column == 6 && reference._tag < object._cpu_tags.size()) return CpuBytes(object._cpu_tags[reference._tag]._requested_bytes);
                if (column == 7 && reference._tag < object._cpu_tags.size()) return CpuBytes(object._cpu_tags[reference._tag]._allocator_charge_bytes);
                if (column == 8 && reference._tag < object._cpu_tags.size()) return std::to_string(object._cpu_tags[reference._tag]._allocation_count);
                if (column == 6) return CpuBytes(object._cpu_allocation_requested_bytes);
                if (column == 7) return CpuBytes(object._cpu_allocator_charge_bytes);
                if (column == 8) return object._cpu_allocation_count ? std::to_string(*object._cpu_allocation_count) : "Unavailable";
            }
            const auto number = Number(kind, row, column);
            return number ? std::to_string(*number) : String();
        }
    };

    MemoryInsightsCpuPanel::MemoryInsightsCpuPanel() : _impl(MakeScope<Impl>()) {}
    MemoryInsightsCpuPanel::~MemoryInsightsCpuPanel() = default;
    Ref<UI::Border> MemoryInsightsCpuPanel::Root() const { return _impl->_root; }
    void MemoryInsightsCpuPanel::Refresh() { _impl->Refresh(); }
}// namespace Ailu::Editor
