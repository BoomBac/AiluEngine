#include "Widgets/MemoryInsightsGpu.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include "UI/UISlot.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <limits>

namespace Ailu::Editor
{
    using namespace UI;
    namespace
    {
        constexpr size_t kNoSelection = std::numeric_limits<size_t>::max();
        String Bytes(u64 bytes)
        {
            if (bytes >= 1024u * 1024u) return std::format("{:.2f} MiB", static_cast<double>(bytes) / (1024.0 * 1024.0));
            if (bytes >= 1024u) return std::format("{:.2f} KiB", static_cast<double>(bytes) / 1024.0);
            return std::format("{} B", bytes);
        }
        bool Contains(const String &text, const String &search)
        {
            return search.empty() || std::search(text.begin(), text.end(), search.begin(), search.end(),
                                                 [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) != text.end();
        }
        void Fill(UIElement *element, f32 height = -1.0f)
        {
            auto &slot = element->GetSlotAs<LinearSlot>();
            slot.SizePolicy(ESizePolicy::kFill, height < 0.0f ? ESizePolicy::kFill : ESizePolicy::kFixed);
            if (height >= 0.0f) slot.Size({0.0f, height});
        }
        Text *Label(UIElement *parent, const String &text, f32 height = 24.0f)
        {
            auto *label = parent->AddChild<Text>(text);
            Fill(label, height);
            return label;
        }
        Button *Action(UIElement *parent, const String &text, f32 width, std::function<void()> callback)
        {
            auto *button = parent->AddChild<Button>(text);
            button->SetStyleId("Editor.ToolbarButton");
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 28.0f});
            button->OnMouseClick() += [callback = std::move(callback)](UIEvent &) { callback(); };
            return button;
        }
        struct TableRow
        {
            size_t _key = 0u;
            Vector<String> _cells;
            Vector<std::optional<u64>> _numbers;
        };
        class ValueTable final : public TableDataSource
        {
        public:
            Vector<TableRow> _rows;
            std::function<void()> _on_sorted;
            i32 _sort_column = -1;
            bool _ascending = false;
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            {
                return row >= 0 && static_cast<size_t>(row) < _rows.size() && column >= 0 && static_cast<size_t>(column) < _rows[row]._cells.size()
                               ? _rows[row]._cells[column]
                               : String();
            }
            void Sort(i32 column, bool ascending) override
            {
                _sort_column = column;
                _ascending = ascending;
                std::stable_sort(_rows.begin(), _rows.end(),
                                 [column, ascending](const TableRow &a, const TableRow &b)
                                 {
                                     if (column < 0 || static_cast<size_t>(column) >= a._cells.size() || static_cast<size_t>(column) >= b._cells.size())
                                         return a._key < b._key;
                                     int order = 0;
                                     if (static_cast<size_t>(column) < a._numbers.size() && static_cast<size_t>(column) < b._numbers.size() &&
                                         a._numbers[column] && b._numbers[column])
                                         order = *a._numbers[column] < *b._numbers[column] ? -1 : *a._numbers[column] > *b._numbers[column] ? 1 : 0;
                                     else
                                         order = a._cells[column].compare(b._cells[column]);
                                     return order == 0 ? a._key < b._key : ascending ? order < 0 : order > 0;
                                 });
                if (_on_sorted) _on_sorted();
            }
            void Resort()
            {
                if (_sort_column >= 0) Sort(_sort_column, _ascending);
            }
        };
        UITableElement *Table(UIElement *parent, ValueTable &source, const String &name, const Vector<String> &columns, bool stretch_first = true)
        {
            auto *table = parent->AddChild<UITableElement>();
            table->Name(name);
            Fill(table);
            for (size_t index = 0u; index < columns.size(); ++index)
            {
                TableColumn column;
                column._name = columns[index];
                column._width = columns[index] == "Resource / owner ID" ? 260.0f : index == 0u ? 190.0f : 105.0f;
                column._stretch = index == 0u && stretch_first;
                column._sortable = true;
                table->AddColumn(column);
            }
            table->GetStyleOverride().SetRowHeight(25.0f);
            table->GetStyleOverride().SetFontSize(11.5f);
            table->SetDataSource(&source);
            return table;
        }
        struct HeapRange
        {
            u64 _offset = 0u, _size = 0u, _allocation_id = 0u;
            size_t _allocation_index = kNoSelection;
            bool _free = false, _retiring = false, _valid = true;
        };
        const char *State(const HeapRange &range)
        { return !range._valid ? "Invalid interval" : range._free ? "Free" : range._retiring ? "Pending fence" : "Live / held"; }
        bool ValidRange(u64 offset, u64 size, u64 capacity) { return size > 0u && offset <= capacity && size <= capacity - offset; }
        class HeapCanvas final : public UIElement
        {
        public:
            HeapCanvas() : UIElement("MemoryInsights.Gpu.HeapCanvas")
            {
                SetWantsMouseEvents(true);
                SetInteractiveEnabled(true);
                OnMouseMove() += [this](UIEvent &event)
                {
                    const size_t row = HitRange(event._mouse_position);
                    if (row < _ranges.size())
                    {
                        const auto &range = _ranges[row];
                        SetTooltip(std::format("{} | [{}, {}) bytes\n{} | Allocation {}", State(range), range._offset, range._offset + range._size,
                                               Bytes(range._size), range._allocation_id));
                    }
                    else
                        SetTooltip("Unclassified / creating bytes; no range identity supplied by telemetry.");
                };
                OnMouseExit() += [this](UIEvent &) { SetTooltip(""); };
                OnMouseClick() += [this](UIEvent &event)
                {
                    const size_t row = HitRange(event._mouse_position);
                    if (row < _ranges.size() && _on_selected)
                    {
                        _on_selected(row);
                        event._is_handled = true;
                    }
                };
            }
            void SetRanges(u64 capacity, Vector<HeapRange> ranges)
            {
                _capacity = capacity;
                _ranges = std::move(ranges);
                _selected = kNoSelection;
                SetTooltip("");
                InvalidatePaint();
            }
            void Select(size_t row)
            {
                _selected = row;
                InvalidatePaint();
            }
            std::function<void(size_t)> _on_selected;

        private:
            Vector4f Bar() const
            {
                auto rect = GetContentRect();
                rect.y += 6.0f;
                rect.w = std::max(0.0f, rect.w - 25.0f);
                return rect;
            }
            size_t HitRange(Vector2f point) const
            {
                const auto rect = Bar();
                if (!_capacity || rect.z <= 0.0f || point.x < rect.x || point.x >= rect.x + rect.z || point.y < rect.y || point.y >= rect.y + rect.w)
                    return kNoSelection;
                const double offset = static_cast<double>(point.x - rect.x) / rect.z * static_cast<double>(_capacity);
                for (size_t row = 0; row < _ranges.size(); ++row)
                    if (_ranges[row]._valid && offset >= static_cast<double>(_ranges[row]._offset) &&
                        offset < static_cast<double>(_ranges[row]._offset + _ranges[row]._size))
                        return row;
                return kNoSelection;
            }
            void RenderImpl(UIRenderer &renderer) override
            {
                const UIColorTokens fallback;
                const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
                const auto rect = Bar();
                auto brush = [](Color color)
                {
                    UIBrush value;
                    value._type = EUIBrushType::kColor;
                    value._tint = color;
                    return value;
                };
                renderer.PushScissor(GetContentRect());
                renderer.DrawQuad(rect, brush(colors._surface_pressed));
                renderer.PushScissor(rect);
                for (f32 x = rect.x - rect.w; x < rect.x + rect.z; x += 10.0f)
                    renderer.DrawLine({x, rect.y + rect.w}, {x + rect.w, rect.y}, 1.0f, colors._border);
                if (_capacity)
                    for (size_t row = 0; row < _ranges.size(); ++row)
                    {
                        const auto &range = _ranges[row];
                        if (!range._valid || !ValidRange(range._offset, range._size, _capacity)) continue;
                        const f32 left = static_cast<f32>(static_cast<double>(range._offset) / _capacity * rect.z);
                        const f32 right = static_cast<f32>(static_cast<double>(range._offset + range._size) / _capacity * rect.z);
                        const Vector4f segment(rect.x + left, rect.y, right - left, rect.w);
                        const bool light = colors._surface.r > 0.4f;
                        const Color live = Color::FromSrgb(light ? Color(0.24f, 0.48f, 0.70f, 1.0f) : Color(0.32f, 0.57f, 0.80f, 1.0f));
                        const Color pending = Color::FromSrgb(light ? Color(0.68f, 0.43f, 0.13f, 1.0f) : Color(0.85f, 0.63f, 0.26f, 1.0f));
                        renderer.DrawQuad(segment, brush(range._free ? colors._surface_hovered : range._retiring ? pending : live));
                        if (row == _selected) renderer.DrawBox(segment.xy, segment.zw, 2.0f, colors._text_primary);
                    }
                renderer.PopScissor();
                renderer.DrawBox(rect.xy, rect.zw, 1.0f, colors._border);
                renderer.DrawText(std::format("0 bytes  <--- exact byte offsets --->  {} bytes", _capacity), {rect.x, rect.y + rect.w + 3.0f}, 11.0f,
                                  colors._text_disabled);
                renderer.PopScissor();
            }
            u64 _capacity = 0u;
            size_t _selected = kNoSelection;
            Vector<HeapRange> _ranges;
        };
    }// namespace
    struct MemoryInsightsGpuPanel::Impl
    {
        Ref<Border> _root = MakeRef<Border>();
        EngineMemoryInventorySnapshot _inventory;
        ValueTable _resource_source, _heap_source, _range_source, _pool_source, _related_source;
        Vector<HeapRange> _ranges;
        Vector<VerticalBox *> _pages;
        Vector<Button *> _tabs;
        UITableElement *_resources = nullptr, *_heaps = nullptr, *_range_table = nullptr, *_pools = nullptr, *_related = nullptr;
        Text *_coverage = nullptr, *_resource_details = nullptr, *_heap_summary = nullptr, *_range_details = nullptr, *_pool_details = nullptr;
        InputBlock *_search = nullptr;
        Dropdown *_kind = nullptr, *_ownership = nullptr, *_lifecycle = nullptr;
        Button *_locate = nullptr;
        HeapCanvas *_canvas = nullptr;
        u64 _heap_id = 0u, _allocation_id = 0u, _free_offset = 0u;
        u32 _resource_index = 0u, _resource_generation = 0u;
        u64 _resource_version = 0u, _resource_native_id = 0u;
        size_t _selected_resource = kNoSelection, _selected_pool = kNoSelection;
        bool _has_resource = false, _synchronizing = false, _range_free = false;

        Impl() { Build(); }
        ~Impl()
        {
            for (auto *table: {_resources, _heaps, _range_table, _pools, _related})
                if (table) table->SetDataSource(nullptr);
            if (_root->GetParent()) _root->GetParent()->RemoveChild(_root.get());
            _root->ClearChildren();
        }
        Dropdown *Filter(UIElement *parent, const String &name, const Vector<String> &items, f32 width)
        {
            auto *dropdown = parent->AddChild<Dropdown>(items);
            dropdown->Name(name);
            dropdown->SetSelectedIndex(0, false);
            dropdown->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 28.0f});
            dropdown->_on_selected_changed += [this](i32) { RebuildResources(); };
            return dropdown;
        }
        Text *Details(UIElement *parent)
        {
            auto *scroll = parent->AddChild<ScrollView>();
            Fill(scroll);
            auto *text = scroll->AddChild<Text>("Select an item");
            text->SetSelectable(true);
            text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            return text;
        }
        void Build()
        {
            _root->Name("MemoryInsights.Gpu");
            _root->Thickness(0.0f);
            _root->SetPadding(Padding(6.0f));
            auto *layout = _root->AddChild<VerticalBox>();
            Fill(layout);
            auto *tabs = layout->AddChild<HorizontalBox>();
            Fill(tabs, 32.0f);
            const char *names[] = {"Resources", "Heaps", "Pools"};
            for (u32 index = 0; index < 3u; ++index)
            {
                auto *button = Action(tabs, names[index], 100.0f, [this, index] { Activate(index); });
                button->Name(String("MemoryInsights.Gpu.Tab.") + names[index]);
                _tabs.push_back(button);
            }
            _coverage = Label(layout, "GPU inventory: Unavailable / awaiting capture", 42.0f);
            for (u32 index = 0; index < 3u; ++index)
            {
                auto *page = layout->AddChild<VerticalBox>();
                Fill(page);
                _pages.push_back(page);
            }
            BuildResources();
            BuildHeaps();
            BuildPools();
            Activate(0u);
            _resource_source._sort_column = 3;
            _resource_source._ascending = false;
        }
        void Activate(u32 tab)
        {
            for (u32 index = 0; index < _pages.size(); ++index)
            {
                _pages[index]->SetVisibility(index == tab ? EVisibility::kVisible : EVisibility::kCollapsed);
                _tabs[index]->SetStyleId(index == tab ? "Primary" : "Editor.ToolbarButton");
            }
        }
        void BuildResources()
        {
            auto *filter_scroll = _pages[0]->AddChild<ScrollView>();
            Fill(filter_scroll, 34.0f);
            auto *filters = filter_scroll->AddChild<HorizontalBox>();
            filters->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kAuto, ESizePolicy::kFill);
            _search = filters->AddChild<InputBlock>(String{});
            _search->Name("MemoryInsights.Gpu.Search");
            _search->SetPlaceholder("Search name or owner");
            _search->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({240.0f, 28.0f});
            _search->_on_content_changed += [this](String) { RebuildResources(); };
            _kind = Filter(filters, "MemoryInsights.Gpu.Type",
                           {"All types", "Unknown", "Buffer", "Texture", "Upload buffer", "Shader", "Acceleration structure"}, 160);
            _ownership = Filter(filters, "MemoryInsights.Gpu.Ownership",
                                {"All backing", "Dedicated", "Placed", "Shared", "Aliased", "External", "Imported", "Swapchain", "None"}, 145);
            _lifecycle = Filter(filters, "MemoryInsights.Gpu.Lifecycle", {"All lifecycle", "Alive", "Pending add", "Retiring"}, 145);
            auto *split = _pages[0]->AddChild<SplitView>();
            Fill(split);
            split->SetRatio(0.70f);
            auto *left = split->AddChild<VerticalBox>();
            _resources = Table(left, _resource_source, "MemoryInsights.Gpu.Resources",
                               {"Name", "Type", "Owner", "Resource / owner ID", "Logical", "Allocation", "Heap/backing", "Ownership", "Lifecycle"});
            auto *right = split->AddChild<VerticalBox>();
            Label(right, "RESOURCE INSPECTOR");
            _locate = Action(right, "Locate in heap", 150.0f, [this] { LocateHeap(); });
            _locate->Name("MemoryInsights.Gpu.LocateHeap");
            _resource_details = Details(right);
            _resources->_on_selection_changed += [this](i32 row)
            {
                if (!_synchronizing && row >= 0 && row < _resource_source.GetRowCount()) SelectResource(_resource_source._rows[row]._key);
            };
            _resource_source._on_sorted = [this] { SyncResourceSelection(); };
        }
        void BuildHeaps()
        {
            auto *split = _pages[1]->AddChild<SplitView>();
            Fill(split);
            split->SetRatio(0.24f);
            auto *left = split->AddChild<VerticalBox>();
            _heaps = Table(left, _heap_source, "MemoryInsights.Gpu.Heaps", {"Heap / class", "Capacity", "Live", "Pending", "Free"}, false);
            auto *right = split->AddChild<VerticalBox>();
            _heap_summary = Label(right, "Unavailable / Awaiting GPU allocator ledger", 90.0f);
            _canvas = right->AddChild<HeapCanvas>();
            Fill(_canvas, 88.0f);
            Label(right, "Live: blue | Pending fence: amber | Free: neutral | Unclassified: hatched", 22.0f);
            _range_table = Table(right, _range_source, "MemoryInsights.Gpu.Ranges", {"Allocation ID", "Offset bytes", "End exclusive", "Size", "State"});
            Fill(_range_table, 170.0f);
            _range_details = Label(right, "Select an exact range", 70.0f);
            _related = Table(right, _related_source, "MemoryInsights.Gpu.RelatedResources",
                             {"Associated resource (click to inspect)", "Resource ObjectId", "Owner ObjectId", "Lifecycle"});
            _heaps->_on_selection_changed += [this](i32 row)
            {
                if (!_synchronizing && row >= 0 && row < _heap_source.GetRowCount())
                {
                    _heap_id = _heap_source._rows[row]._key;
                    _allocation_id = 0u;
                    RebuildRanges();
                }
            };
            _range_table->_on_selection_changed += [this](i32 row)
            {
                if (!_synchronizing && row >= 0 && row < _range_source.GetRowCount()) SelectRange(_range_source._rows[row]._key);
            };
            _canvas->_on_selected = [this](size_t index) { SelectRange(index); };
            _heap_source._on_sorted = [this] { QuietSelect(_heaps, _heap_source, static_cast<size_t>(_heap_id)); };
            _range_source._on_sorted = [this] { SyncRangeSelection(); };
            _related->_on_selection_changed += [this](i32 row)
            {
                if (!_synchronizing && row >= 0 && row < _related_source.GetRowCount())
                {
                    SelectResource(_related_source._rows[row]._key);
                    Activate(0u);
                    SyncResourceSelection();
                }
            };
        }
        void BuildPools()
        {
            Label(_pages[2], "Logical views; pool capacity may share heap backing. Descriptor values are counts. Never sum these domains.", 40.0f);
            auto *split = _pages[2]->AddChild<SplitView>();
            Fill(split);
            split->SetRatio(0.70f);
            auto *left = split->AddChild<VerticalBox>();
            _pools = Table(left, _pool_source, "MemoryInsights.Gpu.Pools",
                           {"Pool / slot", "Domain", "Used", "Capacity", "Cached count", "Pending count", "Backing"});
            auto *right = split->AddChild<VerticalBox>();
            Label(right, "POOL INSPECTOR");
            _pool_details = Details(right);
            _pools->_on_selection_changed += [this](i32 row)
            {
                if (!_synchronizing && row >= 0 && row < _pool_source.GetRowCount())
                {
                    _selected_pool = _pool_source._rows[row]._key;
                    RefreshPoolDetails();
                }
            };
            _pool_source._on_sorted = [this] { QuietSelect(_pools, _pool_source, _selected_pool); };
        }
        void SetInventory(EngineMemoryInventorySnapshot inventory)
        {
            const bool had_pool = _selected_pool < _inventory._stats._pools.size();
            const MemoryPoolStats selected_pool = had_pool ? _inventory._stats._pools[_selected_pool] : MemoryPoolStats{};
            _inventory = std::move(inventory);
            _selected_pool = kNoSelection;
            if (had_pool)
                for (size_t index = 0; index < _inventory._stats._pools.size(); ++index)
                {
                    const auto &pool = _inventory._stats._pools[index];
                    if (pool._name == selected_pool._name && pool._slot_index == selected_pool._slot_index && pool._domain == selected_pool._domain)
                    {
                        _selected_pool = index;
                        break;
                    }
                }
            const auto &summary = _inventory._stats._gpu_summary;
            _coverage->SetText(std::format("GPU inventory: {} / {} returned{} | Capture {:.3f}s, frame {}\n"
                                           "Logical resources, occupied ranges, heap capacity and DXGI usage are separate domains.",
                                           summary._returned_count, summary._total_count,
                                           summary._truncated ? " (TRUNCATED; filters apply to captured subset)" : "", _inventory._stats._time_sec,
                                           _inventory._stats._frame));
            if (!summary._available) _coverage->SetText("GPU inventory: Unavailable / " + summary._unavailable_reason);
            _selected_resource = kNoSelection;
            if (_has_resource)
                for (size_t index = 0; index < _inventory._gpu_resources.size(); ++index)
                {
                    const auto &entry = _inventory._gpu_resources[index];
                    if (_resource_index == entry._handle_index && _resource_generation == entry._handle_generation &&
                        _resource_version == entry._native_version && _resource_native_id == entry._native_resource_id)
                    {
                        _selected_resource = index;
                        break;
                    }
                }
            RebuildResources();
            RebuildHeaps();
            RebuildPools();
            RefreshResourceDetails();
        }
        void SyncResourceSelection() { QuietSelect(_resources, _resource_source, _selected_resource); }
        void QuietSelect(UITableElement *table, const ValueTable &source, size_t key)
        {
            const bool was_synchronizing = _synchronizing;
            _synchronizing = true;
            table->ClearSelection();
            for (size_t row = 0; row < source._rows.size(); ++row)
                if (source._rows[row]._key == key)
                {
                    table->SetSelectedRow(static_cast<i32>(row));
                    break;
                }
            _synchronizing = was_synchronizing;
        }
        void SyncRangeSelection()
        {
            size_t selected = kNoSelection;
            for (size_t index = 0; index < _ranges.size(); ++index)
                if ((_range_free && _ranges[index]._free && _ranges[index]._offset == _free_offset) ||
                    (!_range_free && !_ranges[index]._free && _ranges[index]._allocation_id == _allocation_id))
                {
                    selected = index;
                    break;
                }
            QuietSelect(_range_table, _range_source, selected);
        }
        void RebuildResources()
        {
            _resource_source._rows.clear();
            if (!_kind || !_ownership || !_lifecycle) return;
            const auto &search = _search->GetContent();
            for (size_t index = 0; index < _inventory._gpu_resources.size() && _resource_source._rows.size() < kMemoryInventoryMaxExportLimit; ++index)
            {
                const auto &entry = _inventory._gpu_resources[index];
                if (_kind->GetSelectedIndex() > 0 && static_cast<int>(entry._kind) != _kind->GetSelectedIndex() - 1) continue;
                if (_ownership->GetSelectedIndex() > 0 && static_cast<int>(entry._ownership) != _ownership->GetSelectedIndex() - 1) continue;
                if (_lifecycle->GetSelectedIndex() > 0 && static_cast<int>(entry._state) != _lifecycle->GetSelectedIndex() - 1) continue;
                const String ids = std::format("{} {}", entry._object_id, entry._allocation_owner_id);
                if (!Contains(entry._name, search) && !Contains(entry._owner_tag, search) && !Contains(ids, search)) continue;
                _resource_source._rows.push_back(
                        {index,
                         {entry._name.empty() ? "Unnamed" : entry._name, GpuInventoryKindToCString(entry._kind),
                          entry._owner_tag.empty() ? "Unknown" : entry._owner_tag,
                          entry._object_id ? std::format("{} / {}", entry._object_id, entry._allocation_owner_id) : "Unavailable",
                          Bytes(entry._logical_bytes),
                          entry._native_allocation_bytes ? Bytes(*entry._native_allocation_bytes) : "Unavailable",
                          entry._allocation._placed  ? std::format("Heap {}", entry._allocation._heap_id)
                          : entry._shared_backing_id ? std::format("Backing {}", entry._shared_backing_id)
                                                     : "N/A",
                          GpuBackingOwnershipToCString(entry._ownership), GpuResourceLifecycleStateToCString(entry._state)},
                         {std::nullopt, std::nullopt, std::nullopt, entry._object_id, entry._logical_bytes,
                          entry._native_allocation_bytes, entry._allocation._heap_id}});
            }
            _resource_source.Resort();
            _resources->Refresh();
            SyncResourceSelection();
        }
        void SelectResource(size_t index)
        {
            if (index >= _inventory._gpu_resources.size()) return;
            _selected_resource = index;
            const auto &entry = _inventory._gpu_resources[index];
            _resource_index = entry._handle_index;
            _resource_generation = entry._handle_generation;
            _resource_version = entry._native_version;
            _resource_native_id = entry._native_resource_id;
            _has_resource = true;
            RefreshResourceDetails();
        }
        void RefreshResourceDetails()
        {
            _locate->SetInteractiveEnabled(false);
            if (_selected_resource >= _inventory._gpu_resources.size())
            {
                _resource_details->SetText(_has_resource ? "Selection expired or absent from this capture." : "Select a resource.");
                return;
            }
            const auto &e = _inventory._gpu_resources[_selected_resource];
            String text = std::format(
                                      "{}\n\nType: {}\nOwner: {}\nResource ObjectId: {}\nAllocation OwnerId: {}\n"
                                      "Handle: {} : {}\nNative ID: {}\nNative version: {}\nBacking ID: {}\n"
                                      "Lifecycle: {}\nOwnership: {}\nLogical: {}\nUsed: {}\nAllocation: {}\nAllocation ID: {}\n"
                                      "Created frame: {}\nLast used frame: {}\nRetire fence: {}\n\n",
                                      e._name, GpuInventoryKindToCString(e._kind), e._owner_tag.empty() ? "Unknown" : e._owner_tag,
                                      e._object_id ? std::to_string(e._object_id) : "Unavailable",
                                      e._allocation_owner_id ? std::to_string(e._allocation_owner_id) : "Unowned (0)",
                                      e._handle_index, e._handle_generation, e._native_resource_id, e._native_version, e._shared_backing_id,
                                      GpuResourceLifecycleStateToCString(e._state), GpuBackingOwnershipToCString(e._ownership), Bytes(e._logical_bytes),
                                      Bytes(e._used_bytes), e._native_allocation_bytes ? Bytes(*e._native_allocation_bytes) : "Unavailable",
                                      e._allocation._allocation_id, e._create_frame, e._last_used_frame,
                                      e._state == EGpuResourceLifecycleState::kRetiring ? std::to_string(e._retire_fence) : "N/A");
            if (e._kind == EGpuInventoryKind::kTexture)
                text += std::format("{} x {} x {}\nMips: {} / layers: {}\nSamples: {}\nDimension: {}\nFormat: {}\n", e._width, e._height, e._depth,
                                    e._mip_levels, e._array_size, e._sample_count, e._dimension, e._format);
            else
                text += std::format("Buffer: {}\nElements: {}\nStride: {} B\n", Bytes(e._buffer_size), e._buffer_element_count, e._buffer_element_stride);
            text += std::format("Usage: {}\nGPU access state: Unavailable\nAllocation reason: {}\n{}", e._usage_flags, e._allocation._fallback_reason,
                                e._native_allocation_unavailable_reason);
            const auto &heaps = _inventory._stats._gpu_memory._heaps;
            const bool linked = e._allocation._placed && e._allocation._heap_id &&
                                std::any_of(heaps.begin(), heaps.end(), [&](const auto &heap) { return heap._heap_id == e._allocation._heap_id; });
            _locate->SetInteractiveEnabled(linked);
            _locate->SetTooltip(linked ? "Locate the actual allocation and heap IDs"
                                       : "Unavailable: committed/external or no heap association in this capture.");
            _resource_details->SetText(text);
        }
        void LocateHeap()
        {
            if (_selected_resource >= _inventory._gpu_resources.size()) return;
            const auto &allocation = _inventory._gpu_resources[_selected_resource]._allocation;
            if (!allocation._placed || !allocation._heap_id) return;
            _heap_id = allocation._heap_id;
            _allocation_id = allocation._allocation_id;
            _range_free = false;
            Activate(1u);
            RebuildRanges();
            _synchronizing = true;
            for (size_t row = 0; row < _heap_source._rows.size(); ++row)
                if (_heap_source._rows[row]._key == _heap_id) _heaps->SetSelectedRow(static_cast<i32>(row));
            _synchronizing = false;
        }
        void RebuildHeaps()
        {
            _heap_source._rows.clear();
            for (const auto &heap: _inventory._stats._gpu_memory._heaps)
                _heap_source._rows.push_back(
                        {static_cast<size_t>(heap._heap_id),
                         {std::format("{} / {}{}", heap._heap_id, heap._heap_class, !heap._live_bytes && !heap._retiring_bytes ? " (cached empty)" : ""),
                          Bytes(heap._capacity), Bytes(heap._live_bytes), Bytes(heap._retiring_bytes), Bytes(heap._free_bytes)},
                         {heap._heap_id, heap._capacity, heap._live_bytes, heap._retiring_bytes, heap._free_bytes}});
            _heap_source.Resort();
            _heaps->Refresh();
            if (!_heap_id && !_heap_source._rows.empty()) _heap_id = _heap_source._rows.front()._key;
            QuietSelect(_heaps, _heap_source, static_cast<size_t>(_heap_id));
            RebuildRanges();
        }
        void RebuildRanges()
        {
            _ranges.clear();
            _range_source._rows.clear();
            _related_source._rows.clear();
            const auto &ledger = _inventory._stats._gpu_memory;
            const auto selected = std::find_if(ledger._heaps.begin(), ledger._heaps.end(), [&](const auto &heap) { return heap._heap_id == _heap_id; });
            if (!ledger._available || !ledger._details_included || selected == ledger._heaps.end())
            {
                _heap_summary->SetText(!ledger._available          ? "Unavailable / Awaiting GPU allocator ledger"
                                       : !ledger._details_included ? "Detailed capture required; refresh GPU inventory."
                                       : ledger._heaps.empty()     ? "No placed heaps in this capture; committed allocations have no placed offsets."
                                                                   : "Selected heap expired or absent.");
                _canvas->SetRanges(0u, {});
                QuietSelect(_range_table, _range_source, kNoSelection);
                _range_table->Refresh();
                _related->Refresh();
                _range_details->SetText("No range selected");
                return;
            }
            const auto &heap = *selected;
            bool partial = false;
            for (size_t index = 0; index < ledger._allocations.size(); ++index)
            {
                const auto &allocation = ledger._allocations[index];
                if (!allocation._placed || allocation._heap_id != heap._heap_id) continue;
                if (_ranges.size() >= kMemoryInventoryMaxExportLimit)
                {
                    partial = true;
                    continue;
                }
                _ranges.push_back({allocation._heap_offset, allocation._allocation_size, allocation._allocation_id, index, false, allocation._retiring});
            }
            for (const auto &range: heap._free_ranges)
            {
                if (_ranges.size() >= kMemoryInventoryMaxExportLimit)
                {
                    partial = true;
                    break;
                }
                _ranges.push_back({range._offset, range._size, 0u, kNoSelection, true, false});
            }
            std::sort(_ranges.begin(), _ranges.end(), [](const auto &a, const auto &b) { return a._offset < b._offset; });
            u64 previous_end = 0u;
            bool valid = true;
            for (size_t row = 0; row < _ranges.size(); ++row)
            {
                auto &range = _ranges[row];
                range._valid = ValidRange(range._offset, range._size, heap._capacity) && range._offset >= previous_end;
                valid &= range._valid;
                if (range._valid) previous_end = range._offset + range._size;
                _range_source._rows.push_back(
                        {row,
                         {range._free ? "Free" : std::to_string(range._allocation_id), std::to_string(range._offset),
                          range._valid ? std::to_string(range._offset + range._size) : "Invalid", Bytes(range._size), State(range)},
                         {range._allocation_id, range._offset, range._valid ? std::optional<u64>(range._offset + range._size) : std::nullopt, range._size}});
            }
            const String fragmentation = heap._free_bytes && heap._largest_free_range <= heap._free_bytes
                                                 ? std::format("{:.1f}%", 100.0 * (1.0 - static_cast<double>(heap._largest_free_range) / heap._free_bytes))
                                                 : "N/A";
            _heap_summary->SetText(std::format("Heap {} / {} | {} capacity\n{} live/held | {} pending | {} free | {} creating (inside live)\n"
                                               "Largest free {} | {} ranges | External fragmentation {}{}{}",
                                               heap._heap_id, heap._heap_class, Bytes(heap._capacity), Bytes(heap._live_bytes), Bytes(heap._retiring_bytes),
                                               Bytes(heap._free_bytes), Bytes(heap._creating_bytes), Bytes(heap._largest_free_range), heap._free_range_count,
                                               fragmentation, partial ? " | PARTIAL: at most 8192 ranges" : "", valid ? "" : " | Invalid intervals omitted"));
            _heap_summary->SetTooltip(ledger._coverage_note +
                                      "\nFragmentation is per heap; alignment can reduce usable capacity. Hatched gaps are unclassified.");
            _canvas->SetRanges(heap._capacity, _ranges);
            _range_source.Resort();
            _range_table->Refresh();
            _related->Refresh();
            SyncRangeSelection();
            _range_details->SetText("Select a range; unknown resource associations are not inferred.");
            for (size_t row = 0; row < _ranges.size(); ++row)
                if ((_range_free && _ranges[row]._free && _ranges[row]._offset == _free_offset) ||
                    (!_range_free && !_ranges[row]._free && _ranges[row]._allocation_id == _allocation_id))
                {
                    SelectRange(row);
                    break;
                }
        }
        void SelectRange(size_t index)
        {
            if (index >= _ranges.size()) return;
            const auto &range = _ranges[index];
            _allocation_id = range._allocation_id;
            _free_offset = range._offset;
            _range_free = range._free;
            _canvas->Select(index);
            _related_source._rows.clear();
            _synchronizing = true;
            for (size_t row = 0; row < _range_source._rows.size(); ++row)
                if (_range_source._rows[row]._key == index) _range_table->SetSelectedRow(static_cast<i32>(row));
            _synchronizing = false;
            String detail = std::format("{} | Allocation {} | Offset {} | Size {}", State(range), range._allocation_id, range._offset, Bytes(range._size));
            if (!range._free && range._allocation_index < _inventory._stats._gpu_memory._allocations.size())
            {
                const auto &allocation = _inventory._stats._gpu_memory._allocations[range._allocation_index];
                detail += std::format("\nAlignment {} | Retire fence {} | {}", Bytes(allocation._alignment),
                                      allocation._retire_fence ? std::to_string(*allocation._retire_fence)
                                      : allocation._retiring   ? "Unavailable / awaiting collection"
                                                               : "N/A",
                                      allocation._activated ? "Activated" : "Not yet activated");
                detail += std::format("\nResource ObjectId: {} | Owner ObjectId: {} | Retiring: {}",
                    allocation._resource_object_id ? std::to_string(allocation._resource_object_id) : "Unowned (0)",
                    allocation._owner_object_id ? std::to_string(allocation._owner_object_id) : "Unowned (0)",
                    allocation._retiring ? "Yes" : "No");
                for (size_t row = 0; row < _inventory._gpu_resources.size(); ++row)
                {
                    const auto &resource = _inventory._gpu_resources[row];
                    if (resource._object_id == allocation._resource_object_id)
                        _related_source._rows.push_back({row,
                            {resource._name, resource._object_id ? std::to_string(resource._object_id) : "Unavailable",
                             resource._allocation_owner_id ? std::to_string(resource._allocation_owner_id) : "Unowned (0)",
                             GpuResourceLifecycleStateToCString(resource._state)},
                            {resource._object_id, resource._allocation_owner_id}});
                }
                if (_related_source._rows.empty()) detail += "\nResource association: Unavailable (retained/internal native or bounded inventory).";
            }
            else
                detail += "\nFree interval has no resource or retire fence.";
            _range_details->SetText(detail);
            _related->Refresh();
        }
        void RebuildPools()
        {
            _pool_source._rows.clear();
            for (size_t index = 0; index < _inventory._stats._pools.size(); ++index)
            {
                const auto &pool = _inventory._stats._pools[index];
                if (pool._domain == EMemoryPoolDomain::kCpuFrameAllocator) continue;
                const bool descriptor = pool._domain == EMemoryPoolDomain::kGpuDescriptor;
                _pool_source._rows.push_back(
                        {index,
                         {std::format("{} / {}", pool._name, pool._slot_index), MemoryPoolDomainToCString(pool._domain),
                          descriptor ? std::format("{} descriptors", pool._in_use_count) : Bytes(pool._used_bytes),
                          descriptor ? std::format("{} descriptors", pool._total_count) : Bytes(pool._capacity_bytes), std::to_string(pool._cached_count),
                          std::to_string(pool._pending_fence_count), pool._shares_backing ? pool._backing_group : "Independent view"},
                         {std::nullopt, std::nullopt, descriptor ? pool._in_use_count : pool._used_bytes, descriptor ? pool._total_count : pool._capacity_bytes,
                          pool._cached_count, pool._pending_fence_count}});
            }
            _pool_source.Resort();
            QuietSelect(_pools, _pool_source, _selected_pool);
            _pools->Refresh();
            RefreshPoolDetails();
        }
        void RefreshPoolDetails()
        {
            if (_selected_pool >= _inventory._stats._pools.size())
            {
                _pool_details->SetText(_pool_source._rows.empty() ? "Unavailable: no GPU pools in this capture." : "Select a pool.");
                return;
            }
            const auto &p = _inventory._stats._pools[_selected_pool];
            _pool_details->SetText(std::format(
                    "{}\n\nDomain: {}\nSlot: {}\nIn use: {}\nCached: {}\nPending count: {}\nTotal count: {}\n"
                    "Pending bytes: {}\nCompleted fence: {}\nPending fence: {}\nFence status: {}\nBacking: {}\nShared: {}\n\n{}\n\nPool members: Unavailable",
                    p._name, MemoryPoolDomainToCString(p._domain), p._slot_index, p._in_use_count, p._cached_count, p._pending_fence_count, p._total_count,
                    p._domain == EMemoryPoolDomain::kGpuDescriptor ? "N/A (descriptor domain)" : Bytes(p._retired_bytes), p._completed_fence_value,
                    p._pending_fence_value, p._fence_pending ? "Pending" : "No pending fence reported",
                    p._backing_group.empty() ? "Unavailable" : p._backing_group, p._shares_backing ? "Yes" : "No", p._notes));
        }
    };
    MemoryInsightsGpuPanel::MemoryInsightsGpuPanel() : _impl(MakeScope<Impl>()) {}
    MemoryInsightsGpuPanel::~MemoryInsightsGpuPanel() = default;
    Ref<Border> MemoryInsightsGpuPanel::Root() const { return _impl->_root; }
    void MemoryInsightsGpuPanel::SetInventory(EngineMemoryInventorySnapshot inventory) { _impl->SetInventory(std::move(inventory)); }
}// namespace Ailu::Editor
