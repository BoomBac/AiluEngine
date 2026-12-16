#include "Widgets/MemoryInsightsWindow.h"
#include "Framework/Common/MemoryDebugService.h"
#include "UI/Basic.h"
#include "UI/Container.h"
#include "UI/Element/UITableElement.h"
#include "UI/TextRenderer.h"
#include "UI/UIRenderer.h"
#include "UI/Widget.h"
#include "Widgets/MemoryInsightsCpu.h"
#include "Widgets/MemoryInsightsGpu.h"
#include "Widgets/MemoryInsightsAssets.h"
#include "Widgets/MemoryInsightsSnapshots.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <functional>
#include <optional>

namespace Ailu::Editor
{
    using namespace UI;
    namespace
    {
        String MemoryBytes(std::optional<u64> bytes)
        {
            if (!bytes) return "Unavailable";
            if (*bytes >= 1073741824u) return std::format("{:.2f} GiB", *bytes / 1073741824.0);
            if (*bytes >= 1048576u) return std::format("{:.2f} MiB", *bytes / 1048576.0);
            if (*bytes >= 1024u) return std::format("{:.2f} KiB", *bytes / 1024.0);
            return std::format("{} B", *bytes);
        }

        u64 HeapCapacity(const GpuMemorySnapshot &gpu)
        {
            u64 total = 0u;
            for (const auto &entry: gpu._classes) total += entry._reserved_bytes;
            return total;
        }

        struct InsightsSample
        {
            f64 _time = 0.0;
            u64 _frame = 0u;
            std::array<std::optional<u64>, 5> _values;
            std::optional<u64> _alloc_count, _free_count;
            std::optional<f64> _alloc_rate, _free_rate;
        };

        class InsightsTimeline final : public UIElement
        {
        public:
            std::array<InsightsSample, 600> _samples;
            size_t _head = 0u, _count = 0u;
            std::array<bool, 5> _series{true, true, true, true, true};
            Vector<MemoryLifecycleMarker> _markers;
            f64 _range = 120.0;

            InsightsTimeline() : UIElement("MemoryInsights.Timeline")
            {
                SetWantsMouseEvents(true);
                OnMouseMove() += [this](UIEvent &event) { UpdateTooltip(event._mouse_position); };
            }
            Vector2f MeasureDesiredSize() override { return {600.0f, 200.0f}; }
            void Push(const EngineMemoryStatsSnapshot &stats)
            {
                InsightsSample sample;
                sample._time = stats._time_sec;
                sample._frame = stats._frame;
                sample._values = {stats._process._private_usage_bytes, stats._allocator._requested_bytes, stats._allocator._reserved_bytes,
                                  stats._dxgi._available ? std::optional<u64>(stats._dxgi._local_current_usage_bytes) : std::nullopt,
                                  stats._gpu_memory._available ? std::optional<u64>(HeapCapacity(stats._gpu_memory)) : std::nullopt};
                sample._alloc_count = stats._allocator._total_allocation_count;
                sample._free_count = stats._allocator._total_free_count;
                if (_count)
                {
                    const auto &previous = At(_count - 1u);
                    const f64 dt = sample._time - previous._time;
                    if (dt <= 0.0) return;
                    if (sample._alloc_count && previous._alloc_count && *sample._alloc_count >= *previous._alloc_count)
                        sample._alloc_rate = (*sample._alloc_count - *previous._alloc_count) / dt;
                    if (sample._free_count && previous._free_count && *sample._free_count >= *previous._free_count)
                        sample._free_rate = (*sample._free_count - *previous._free_count) / dt;
                }
                _samples[_head] = std::move(sample);
                _head = (_head + 1u) % _samples.size();
                _count = std::min(_count + 1u, _samples.size());
                for (const auto &marker: stats._recent_markers)
                    if (_markers.empty() || marker._sequence > _markers.back()._sequence)
                    {
                        if (_markers.size() == kMemoryDebugLifecycleMarkerCapacity) _markers.erase(_markers.begin());
                        _markers.push_back(marker);
                    }
                InvalidatePaint();
            }

        protected:
            void RenderImpl(UIRenderer &renderer) override
            {
                const UIColorTokens fallback;
                const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
                const auto rect = GetContentRect();
                const Vector4f plot(rect.x + 8, rect.y + 24, std::max(1.0f, rect.z - 16), std::max(1.0f, rect.w - 44));
                renderer.PushScissor(rect);
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = colors._surface;
                renderer.DrawQuad(rect, brush);
                if (!_count)
                {
                    renderer.PopScissor();
                    return;
                }
                const f64 end = At(_count - 1u)._time, start = end - _range;
                f64 maximum = 1.0;
                for (size_t i = 0; i < _count; ++i)
                    if (At(i)._time >= start)
                        for (size_t j = 0; j < 5; ++j)
                            if (_series[j] && At(i)._values[j]) maximum = std::max(maximum, static_cast<f64>(*At(i)._values[j]));
                const auto position = [&](f64 time, u64 value) -> Vector2f
                { return {plot.x + static_cast<f32>((time - start) / _range) * plot.z, plot.y + plot.w - static_cast<f32>(value / maximum) * plot.w}; };
                renderer.DrawText(std::format("0 - {} | independent domains; never summed", MemoryBytes(static_cast<u64>(maximum))), rect.xy + Vector2f{8, 2},
                                  11.5f, colors._text_disabled, Vector2f::kOne, TextRenderer::GetFont(EUIFontRole::kMonospace));
                for (i32 i = 0; i < 5; ++i) renderer.DrawLine({plot.x, plot.y + plot.w * i / 4}, {plot.x + plot.z, plot.y + plot.w * i / 4}, 1, colors._border);
                const bool light = colors._surface.ToSrgb().r > 0.5f;
                const std::array<Color, 5> palette = {colors._accent, Color::FromSrgb(light ? Color{0.18f, 0.48f, 0.30f, 1} : Color{0.4f, 0.8f, 0.5f, 1}),
                                                      Color::FromSrgb(light ? Color{0.46f, 0.28f, 0.62f, 1} : Color{0.7f, 0.55f, 0.9f, 1}),
                                                      Color::FromSrgb(light ? Color{0.2f, 0.44f, 0.7f, 1} : Color{0.4f, 0.65f, 0.95f, 1}),
                                                      Color::FromSrgb(light ? Color{0.63f, 0.43f, 0.18f, 1} : Color{0.9f, 0.7f, 0.35f, 1})};
                for (size_t series = 0; series < 5; ++series)
                {
                    if (!_series[series]) continue;
                    bool previous_valid = false;
                    Vector2f previous;
                    for (size_t i = 0; i < _count; ++i)
                    {
                        const auto &sample = At(i);
                        if (sample._time < start || !sample._values[series])
                        {
                            previous_valid = false;
                            continue;
                        }
                        const auto point = position(sample._time, *sample._values[series]);
                        if (previous_valid) renderer.DrawLine(previous, point, 1.5f, palette[series]);
                        previous = point;
                        previous_valid = true;
                    }
                }
                for (const auto &marker: _markers)
                    if (marker._time_sec >= start && marker._time_sec <= end)
                    {
                        const f32 x = position(marker._time_sec, 0u).x;
                        renderer.DrawLine({x, plot.y}, {x, plot.y + plot.w}, 1, colors._text_disabled);
                    }
                renderer.DrawText(std::format("-{:.0f}s       engine clock {:.2f}s | {} / 600 samples", _range, end, _count), {plot.x, plot.y + plot.w + 3},
                                  11.5f, colors._text_disabled, Vector2f::kOne, TextRenderer::GetFont(EUIFontRole::kMonospace));
                renderer.PopScissor();
            }

        private:
            const InsightsSample &At(size_t index) const { return _samples[(_head + _samples.size() - _count + index) % _samples.size()]; }
            void UpdateTooltip(Vector2f point)
            {
                if (!_count) return;
                const auto rect = GetContentRect();
                const f64 time = At(_count - 1u)._time - _range + std::clamp((point.x - rect.x - 8) / std::max(1.0f, rect.z - 16), 0.0f, 1.0f) * _range;
                const InsightsSample *nearest = nullptr;
                for (size_t i = 0; i < _count; ++i)
                    if (!nearest || std::abs(At(i)._time - time) < std::abs(nearest->_time - time)) nearest = &At(i);
                const char *labels[] = {"Private commit", "CPU requested", "CPU reserved", "DXGI local", "GPU heap capacity"};
                String text = std::format("{:.2f}s | frame {}", nearest->_time, nearest->_frame);
                for (size_t j = 0; j < 5; ++j) text += std::format("\n{}: {}", labels[j], MemoryBytes(nearest->_values[j]));
                text += std::format("\nAlloc/s: {} | Free/s: {}", nearest->_alloc_rate ? std::format("{:.1f}", *nearest->_alloc_rate) : "N/A",
                                    nearest->_free_rate ? std::format("{:.1f}", *nearest->_free_rate) : "N/A");
                for (const auto &marker: _markers)
                    if (std::abs(marker._time_sec - time) < _range * 5.0 / std::max(1.0f, rect.z))
                        text += std::format("\n{}: {} ({:.2f}s)", marker._category, marker._detail, marker._time_sec);
                SetTooltip(text);
            }
        };

        class InsightsBreakdown final : public TableDataSource
        {
        public:
            Vector<std::array<String, 3>> _rows;
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            { return row >= 0 && row < GetRowCount() && column >= 0 && column < 3 ? _rows[row][column] : String{}; }
        };

        class InsightsTagBreakdown final : public TableDataSource
        {
        public:
            Vector<std::array<String, 4>> _rows;
            i32 GetRowCount() const override { return static_cast<i32>(_rows.size()); }
            String GetCellText(i32 row, i32 column) const override
            { return row >= 0 && row < GetRowCount() && column >= 0 && column < 4 ? _rows[row][column] : String{}; }
        };

        class InsightsBudgetMeter final : public UIElement
        {
        public:
            u64 _used = 0u, _capacity = 0u;
            bool _available = false;

        protected:
            void RenderImpl(UIRenderer &renderer) override
            {
                if (!_available || !_capacity) return;
                const UIColorTokens fallback;
                const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
                auto rect = GetContentRect();
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = colors._border;
                renderer.DrawQuad(rect, brush);
                rect.z *= static_cast<f32>(std::min(1.0, static_cast<f64>(_used) / _capacity));
                brush._tint = colors._accent;
                renderer.DrawQuad(rect, brush);
            }
        };

        Text *MemoryLabel(LinearBox *parent, const String &name, const String &text, f32 height = 24)
        {
            auto *label = parent->AddChild<Text>(text);
            label->Name(name);
            label->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, height});
            return label;
        }
    }// namespace
    struct MemoryInsightsWindow::Impl
    {
        MemoryInsightsWindow *_owner;
        Ref<u8> _lifetime = MakeRef<u8>(0u);
        Scope<MemoryInsightsCpuPanel> _cpu;
        Scope<MemoryInsightsGpuPanel> _gpu;
        Scope<MemoryInsightsAssetsPanel> _assets;
        Scope<MemoryInsightsSnapshotsPanel> _snapshots;
        InsightsBreakdown _cpu_breakdown, _gpu_breakdown;
        InsightsTagBreakdown _cpu_tag_breakdown;
        UITableElement *_cpu_table = nullptr, *_gpu_table = nullptr;
        UITableElement *_cpu_tag_table = nullptr;
        InsightsTimeline *_timeline = nullptr;
        Button *_pause = nullptr;
        Text *_status = nullptr, *_coverage = nullptr, *_owner_coverage = nullptr;
        std::array<Text *, 4> _values{}, _details{};
        std::array<InsightsBudgetMeter *, 4> _meters{};
        std::array<Button *, 5> _tabs{};
        std::array<Border *, 5> _hosts{};
        EngineMemoryStatsSnapshot _stats;
        std::array<u64, 6> _gpu_types{};
        f64 _gpu_time = -1.0;
        f32 _elapsed = 0.0f;
        i32 _tab = 0, _rate = 1;
        bool _paused = false, _force = true;

        explicit Impl(MemoryInsightsWindow *owner) : _owner(owner)
        {
            _cpu = MakeScope<MemoryInsightsCpuPanel>();
            _gpu = MakeScope<MemoryInsightsGpuPanel>();
            _assets = MakeScope<MemoryInsightsAssetsPanel>();
            _snapshots = MakeScope<MemoryInsightsSnapshotsPanel>();
            Build();
        }
        ~Impl()
        {
            _lifetime.reset();
            _cpu_table->SetDataSource(nullptr);
            _gpu_table->SetDataSource(nullptr);
            _cpu_tag_table->SetDataSource(nullptr);
        }

        Button *Action(HorizontalBox *parent, const char *name, const char *label, f32 width, std::function<void()> callback)
        {
            auto *button = parent->AddChild<Button>(label);
            button->Name(name);
            button->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 26}).Margin(Padding(0, 0, 6, 0));
            button->OnMouseClick() += [lifetime = Weak<u8>(_lifetime), callback = std::move(callback)](UIEvent &)
            {
                if (!lifetime.expired()) callback();
            };
            return button;
        }

        void Build()
        {
            auto *root = _owner->_content_root->AddChild<VerticalBox>();
            root->Name("MemoryInsights.Root");
            root->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *tools_scroll = root->AddChild<ScrollView>();
            tools_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 40});
            auto *tools = tools_scroll->AddChild<HorizontalBox>();
            tools->SetPadding(Padding(8, 6, 8, 6));
            _pause = Action(tools, "MemoryInsights.Pause", "Pause", 72,
                            [this]()
                            {
                                _paused = !_paused;
                                _pause->SetText(_paused ? "Resume" : "Pause");
                                UpdateStatus();
                            });
            Action(tools, "MemoryInsights.Refresh", "Refresh", 76, [this]() { _force = true; });
            auto *rate = tools->AddChild<Dropdown>(Vector<String>{"1 Hz", "2 Hz", "5 Hz", "Manual"});
            rate->Name("MemoryInsights.Rate");
            rate->SetSelectedIndex(1, false);
            rate->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({100, 26}).Margin(Padding(0, 0, 6, 0));
            rate->_on_selected_changed += [this, lifetime = Weak<u8>(_lifetime)](i32 index)
            {
                if (!lifetime.expired()) _rate = std::clamp(index, 0, 3);
            };
            auto *capture = Action(tools, "MemoryInsights.Capture", "Capture Snapshot", 138,
                                   [this]()
                                   {
                                       _snapshots->Capture();
                                       SelectTab(4);
                                   });
            capture->SetStyleId("Primary");
            _status = tools->AddChild<Text>();
            _status->Name("MemoryInsights.Status");
            _status->SetFontRole(EUIFontRole::kMonospace);
            _status->FontSize(11.5f);
            _status->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kAuto, ESizePolicy::kFill);
            auto *tabs_scroll = root->AddChild<ScrollView>();
            tabs_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 34});
            auto *tabs = tabs_scroll->AddChild<HorizontalBox>();
            tabs->SetPadding(Padding(8, 4, 8, 4));
            const char *labels[] = {"Overview", "CPU Memory", "GPU Memory", "Assets", "Snapshots"};
            const char *names[] = {"MemoryInsights.OverviewTab", "MemoryInsights.CpuTab", "MemoryInsights.GpuTab", "MemoryInsights.AssetsTab",
                                   "MemoryInsights.SnapshotsTab"};
            for (i32 i = 0; i < 5; ++i)
                _tabs[i] = Action(tabs, names[i], labels[i], 132, [this, i]() { SelectTab(i); });
            auto *host = root->AddChild<VerticalBox>();
            host->Name("MemoryInsights.Content");
            host->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _hosts[0] = host->AddChild<Border>();
            _hosts[0]->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            _hosts[1] = _cpu->Root().get();
            host->AddChild(_cpu->Root());
            _hosts[2] = _gpu->Root().get();
            host->AddChild(_gpu->Root());
            _hosts[3] = _assets->Root().get();
            host->AddChild(_assets->Root());
            _hosts[4] = _snapshots->Root().get();
            host->AddChild(_snapshots->Root());
            for (auto *entry: _hosts) entry->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            BuildOverview();
            SelectTab(0);
        }

        void SelectTab(i32 tab)
        {
            _tab = tab;
            for (i32 i = 0; i < 5; ++i)
            {
                _hosts[i]->SetVisibility(i == tab ? EVisibility::kVisible : EVisibility::kCollapsed);
                _tabs[i]->SetStyleId(i == tab ? "Primary" : "Default");
            }
            if (tab == 3)
                _assets->Refresh();
            if (!_paused && _rate != 3) _force = true;
        }

        void BuildOverview()
        {
            auto *scroll = _hosts[0]->AddChild<ScrollView>();
            scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
            auto *body = scroll->AddChild<VerticalBox>();
            body->SetPadding(Padding(12, 8, 12, 8));
            MemoryLabel(body, "MemoryInsights.OverviewTitle", "Memory overview")->SetFontRole(EUIFontRole::kEmphasis);
            MemoryLabel(body, "MemoryInsights.DomainNote", "Process, allocator, DXGI and GPU heap values have independent coverage; never sum domains.");
            auto *cards = body->AddChild<HorizontalBox>();
            cards->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 100});
            const char *titles[] = {"PROCESS PRIVATE COMMIT", "CPU REQUESTED / RESERVED", "DXGI LOCAL USAGE / BUDGET", "GPU HEAP LIVE / CAPACITY"};
            for (i32 i = 0; i < 4; ++i)
            {
                auto *card = cards->AddChild<VerticalBox>();
                card->SetPadding(Padding(8, 8, 8, 8));
                card->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill).Margin(Padding(0, 0, 8, 0));
                auto *title = MemoryLabel(card, std::format("MemoryInsights.Card{}.Title", i), titles[i], 22);
                title->FontSize(10);
                title->SetFontRole(EUIFontRole::kMonospace);
                _values[i] = MemoryLabel(card, std::format("MemoryInsights.Card{}.Value", i), "Unavailable", 28);
                _values[i]->FontSize(20);
                _values[i]->SetFontRole(EUIFontRole::kEmphasis);
                _details[i] = MemoryLabel(card, std::format("MemoryInsights.Card{}.Detail", i), "Awaiting telemetry", 22);
                _details[i]->FontSize(11.5f);
                _details[i]->SetFontRole(EUIFontRole::kMonospace);
                _meters[i] = card->AddChild<InsightsBudgetMeter>();
                _meters[i]->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 5});
            }
            _coverage = MemoryLabel(body, "MemoryInsights.Coverage", "Awaiting telemetry", 24);
            _owner_coverage = MemoryLabel(body, "MemoryInsights.OwnerCoverage", "CPU owner allocation details are available on demand in CPU Owners.", 24);
            auto *chart_tools = body->AddChild<HorizontalBox>();
            chart_tools->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 30});
            auto *range = chart_tools->AddChild<Dropdown>(Vector<String>{"30 seconds", "120 seconds", "300 seconds"});
            range->Name("MemoryInsights.TimeRange");
            range->SetSelectedIndex(1, false);
            range->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({126, 24});
            _timeline = body->AddChild<InsightsTimeline>();
            _timeline->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 212});
            range->_on_selected_changed += [this, lifetime = Weak<u8>(_lifetime)](i32 index)
            {
                if (lifetime.expired()) return;
                const f64 seconds[] = {30, 120, 300};
                _timeline->_range = seconds[std::clamp(index, 0, 2)];
                _timeline->InvalidatePaint();
            };
            const char *series[] = {"Private commit", "CPU requested", "CPU reserved", "DXGI local", "Heap capacity"};
            for (size_t i = 0; i < 5; ++i)
            {
                auto *check = chart_tools->AddChild<CheckBox>();
                check->SetChecked(true, false);
                check->Name(std::format("MemoryInsights.Series{}", i));
                check->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({22, 24});
                check->_on_click += [this, i, lifetime = Weak<u8>(_lifetime)](bool checked)
                {
                    if (lifetime.expired()) return;
                    _timeline->_series[i] = checked;
                    _timeline->InvalidatePaint();
                };
                auto *text = chart_tools->AddChild<Text>(series[i]);
                text->FontSize(11.5f);
                text->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kAuto, ESizePolicy::kFill).Margin(Padding(0, 0, 8, 0));
            }
            auto *groups = body->AddChild<HorizontalBox>();
            groups->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 230});
            for (i32 i = 0; i < 2; ++i)
            {
                auto *group = groups->AddChild<VerticalBox>();
                group->SetPadding(Padding(4));
                group->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
                auto *tools = group->AddChild<HorizontalBox>();
                tools->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 30});
                Action(tools, i == 0 ? "MemoryInsights.ExploreCpu" : "MemoryInsights.ExploreGpu",
                       i == 0 ? "CPU payload / frame pools" : "GPU logical resources", 210, [this, i]() { SelectTab(i + 1); });
                auto *table = group->AddChild<UITableElement>();
                table->Name(i == 0 ? "MemoryInsights.CpuBreakdown" : "MemoryInsights.GpuBreakdown");
                table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
                for (const char *caption: {"Category", "Value / unit", "Coverage"})
                {
                    TableColumn column;
                    column._name = caption;
                    column._width = 140;
                    column._stretch = true;
                    column._sortable = false;
                    table->AddColumn(column);
                }
                table->GetStyleOverride().SetFontSize(11.5f);
                table->GetStyleOverride().SetRowHeight(24);
                table->SetDataSource(i == 0 ? &_cpu_breakdown : &_gpu_breakdown);
                if (i == 0) _cpu_table = table;
                else
                    _gpu_table = table;
            }
            MemoryLabel(body, "MemoryInsights.CpuTagsTitle", "CPU ALLOCATOR / PER TAG", 20)->SetFontRole(EUIFontRole::kMonospace);
            _cpu_tag_table = body->AddChild<UITableElement>();
            _cpu_tag_table->Name("MemoryInsights.CpuTags");
            _cpu_tag_table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 190});
            for (const char *caption : {"Tag", "Active requested", "Allocator charge", "Allocations"})
            {
                TableColumn column;
                column._name = caption;
                column._width = 125;
                column._stretch = true;
                column._sortable = false;
                _cpu_tag_table->AddColumn(column);
            }
            _cpu_tag_table->GetStyleOverride().SetFontRole(EUIFontRole::kMonospace);
            _cpu_tag_table->GetStyleOverride().SetFontSize(11.5f);
            _cpu_tag_table->GetStyleOverride().SetRowHeight(24);
            _cpu_tag_table->SetDataSource(&_cpu_tag_breakdown);
        }

        void UpdateStatus()
        {
            const String text = std::format("{} | {:.2f}s | frame {}",
                                            _paused      ? "Paused (panel only)"
                                            : _rate == 3 ? "Manual"
                                                         : "Live",
                                            _stats._time_sec, _stats._frame);
            _status->SetText(text);
        }

        void Refresh()
        {
            auto &service = MemoryDebugService::Get();
            _stats = service.CaptureEngineStats(true);
            _timeline->Push(_stats);
            UpdateStatus();
            _values[0]->SetText(MemoryBytes(_stats._process._private_usage_bytes));
            _details[0]->SetText("WS " + MemoryBytes(_stats._process._working_set_bytes));
            _values[1]->SetText(MemoryBytes(_stats._allocator._requested_bytes));
            _details[1]->SetText("Reserved " + MemoryBytes(_stats._allocator._reserved_bytes));
            _values[2]->SetText(_stats._dxgi._available ? MemoryBytes(_stats._dxgi._local_current_usage_bytes) : "Unavailable");
            const String budget_ratio = _stats._dxgi._local_budget_bytes
                                                ? std::format("{:.1f}%", 100.0 * _stats._dxgi._local_current_usage_bytes / _stats._dxgi._local_budget_bytes)
                                                : "N/A";
            _details[2]->SetText(_stats._dxgi._available ? std::format("{} budget | {}", MemoryBytes(_stats._dxgi._local_budget_bytes), budget_ratio)
                                                         : "DXGI unavailable");
            u64 live = 0u, retiring = 0u;
            for (const auto &entry: _stats._gpu_memory._classes)
            {
                live += entry._live_bytes;
                retiring += entry._retiring_bytes;
            }
            _values[3]->SetText(_stats._gpu_memory._available ? MemoryBytes(live) : "Unavailable");
            _details[3]->SetText(_stats._gpu_memory._available ? "Capacity " + MemoryBytes(HeapCapacity(_stats._gpu_memory)) : "Awaiting allocator telemetry");
            _details[3]->SetTooltip(std::format("Placed retiring: {}. Managed committed is a separate ledger domain.", MemoryBytes(retiring)));
            _meters[1]->_available = _stats._allocator._requested_bytes.has_value() && _stats._allocator._reserved_bytes.has_value();
            _meters[1]->_used = _stats._allocator._requested_bytes.value_or(0u);
            _meters[1]->_capacity = _stats._allocator._reserved_bytes.value_or(0u);
            _meters[2]->_available = _stats._dxgi._available;
            _meters[2]->_used = _stats._dxgi._local_current_usage_bytes;
            _meters[2]->_capacity = _stats._dxgi._local_budget_bytes;
            _meters[3]->_available = _stats._gpu_memory._available;
            _meters[3]->_used = live + retiring;
            _meters[3]->_capacity = HeapCapacity(_stats._gpu_memory);
            for (auto *meter: _meters) meter->InvalidatePaint();
            _coverage->SetText(_stats._dxgi._available ? std::format("DXGI non-local {} / {} | independent domain | heap ledger excludes committed bytes",
                                                                     MemoryBytes(_stats._dxgi._non_local_current_usage_bytes),
                                                                     MemoryBytes(_stats._dxgi._non_local_budget_bytes))
                                                       : _stats._dxgi._unavailable_reason);
            _cpu_breakdown._rows.clear();
            _gpu_breakdown._rows.clear();
            const auto &assets = _stats._cpu_assets;
            for (const auto &type : assets._types)
            {
                const auto separator = type._type.rfind("::");
                const String name = separator == String::npos ? type._type : type._type.substr(separator + 2u);
                const bool measured = assets._available && type._measured_count != 0u;
                _cpu_breakdown._rows.push_back({name + " CPU payload", measured ? MemoryBytes(type._used_bytes) : "Unavailable",
                    std::format("{} objects | capacity {} | {} unavailable", type._object_count,
                        measured ? MemoryBytes(type._capacity_bytes) : "Unavailable", type._unavailable_count)});
            }
            for (const auto &pool: _stats._pools)
                if (pool._domain == EMemoryPoolDomain::kCpuFrameAllocator)
                    _cpu_breakdown._rows.push_back({std::format("{} [{}]", pool._name, pool._slot_index), MemoryBytes(pool._used_bytes), "Shared backing"});
            _cpu_tag_breakdown._rows.clear();
            for (size_t index = 0u; index < _stats._allocator._per_tag.size(); ++index)
            {
                const auto &tag = _stats._allocator._per_tag[index];
                const String tag_name(MemoryTagToString(static_cast<EMemoryTag>(index)));
                _cpu_tag_breakdown._rows.push_back({tag_name,
                    _stats._allocator._available ? MemoryBytes(tag._active_requested_bytes) : "Unavailable",
                    _stats._allocator._available ? MemoryBytes(tag._active_allocator_charge_bytes) : "Unavailable",
                    _stats._allocator._available ? std::to_string(tag._active_allocation_count) : "Unavailable"});
            }
            _cpu_tag_breakdown._rows.push_back({"Scratch allocator aggregate", "Unavailable", "Unavailable", "No aggregate interface"});
            _cpu_tag_table->Refresh();
            _owner_coverage->SetText(std::format(
                "CPU payload: {} measured / {} objects, {} unavailable | CPU owner details are on demand in CPU Owners; missing rows are not zero",
                assets._measured_object_count, assets._object_count, assets._unavailable_object_count));
            if (_tab == 1) _cpu->Refresh();
            if (_tab == 2)
            {
                auto inventory = service.CaptureEngineInventory(kMemoryInventoryMaxExportLimit, 0u, true, 0u, false, 0u);
                _gpu_types.fill(0u);
                _gpu_time = inventory._stats._time_sec;
                for (const auto &entry: inventory._gpu_resources)
                {
                    const auto kind = static_cast<size_t>(entry._kind);
                    if (kind < _gpu_types.size()) _gpu_types[kind] += entry._logical_bytes;
                }
                _gpu_breakdown._rows.push_back({"Inventory coverage", std::format("{} resources", inventory._gpu_resources.size()),
                                                inventory._stats._gpu_summary._truncated ? "Truncated subset" : "Registry coverage"});
                _gpu->SetInventory(std::move(inventory));
            }
            if (_gpu_time < 0.0) _gpu_breakdown._rows.push_back({"Type breakdown", "Unavailable", "Open GPU Memory to capture"});
            else
                for (size_t i = 0; i < _gpu_types.size(); ++i)
                    if (_gpu_types[i])
                        _gpu_breakdown._rows.push_back({GpuInventoryKindToCString(static_cast<EGpuInventoryKind>(i)), MemoryBytes(_gpu_types[i]),
                                                        std::format("Logical subset @ {:.2f}s", _gpu_time)});
            _cpu_table->Refresh();
            _gpu_table->Refresh();
        }
    };

    MemoryInsightsWindow::MemoryInsightsWindow() : DockWindow("Memory Insights", {1280, 820}), _impl(MakeScope<Impl>(this)) {}
    MemoryInsightsWindow::~MemoryInsightsWindow()
    {
        _impl.reset();
        _content_root->ClearChildren();
    }
    void MemoryInsightsWindow::Update(f32 dt)
    {
        DockWindow::Update(dt);
        if (_content_widget->_visibility != EVisibility::kVisible) return;
        _impl->_elapsed += dt;
        _impl->_assets->Update();
        const f32 intervals[] = {1.0f, 0.5f, 0.2f};
        if (_impl->_force || (!_impl->_paused && _impl->_rate != 3 && _impl->_elapsed >= intervals[_impl->_rate]))
        {
            _impl->_force = false;
            _impl->_elapsed = 0;
            _impl->Refresh();
        }
    }
}// namespace Ailu::Editor
