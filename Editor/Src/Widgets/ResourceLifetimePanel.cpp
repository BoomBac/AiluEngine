#include "Widgets/ResourceLifetimePanel.h"
#include "Framework/Common/Input.h"
#include "UI/Basic.h"
#include "UI/Element/UITableElement.h"
#include "UI/TextRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace Ailu::Editor
{
    using namespace UI;
    using namespace Render::RDG;
    namespace
    {
        constexpr f32 kRowHeight = 28.0f;
        constexpr f32 kHeaderHeight = 122.0f;
        constexpr f32 kWheelDelta = 120.0f;
        constexpr f32 kScrollResponse = 16.0f;
        constexpr f32 kScrollSnapEpsilon = 0.05f;
        UIBrush Brush(Color color) { UIBrush brush; brush._type = EUIBrushType::kColor; brush._tint = color; return brush; }
        String Bytes(u64 bytes) { return std::format("{:.2f} MiB", static_cast<f64>(bytes) / (1024.0 * 1024.0)); }
        void Label(UIRenderer &renderer, const String &text, Vector4f rect, Color color, f32 size = 11.0f)
        {
            if (rect.z <= 0.0f || rect.w <= 0.0f) return;
            renderer.PushScissor(rect);
            renderer.DrawText(text, rect.xy, size, color, Vector2f::kOne, TextRenderer::GetFont(EUIFontRole::kMonospace));
            renderer.PopScissor();
        }
        const char *GroupName(u32 group) { return group == 1u ? "IMPORTED" : group == 2u ? "EXPORTED" : "TRANSIENT"; }
        const char *Mode(u32 mode) { return mode == 3u ? "RW" : mode == 2u ? "W" : mode == 1u ? "R" : "None"; }
    }

    class ResourceLifetimePanel::AccessSource final : public TableDataSource
    {
    public:
        Vector<ResourceLifetimeAccess> _accesses;
        Ref<const RenderGraphDebugSnapshot> _snapshot;
        i32 GetRowCount() const override { return static_cast<i32>(_accesses.size()); }
        String GetCellText(i32 row, i32 column) const override
        {
            if (row < 0 || row >= GetRowCount()) return {};
            const auto &item = _accesses[row];
            if (column == 0)
            {
                String name;
                if (_snapshot)
                    for (const auto &pass : _snapshot->_passes)
                        if (pass._record_index == item._pass_record_index) { name = pass._name; break; }
                return std::format("P{} {}", item._sorted_index, name);
            }
            if (column == 1) return Mode(ResourceLifetimeModel::AccessMode(item._access._usage));
            if (column == 2) return std::format("v{} {}[{}]", item._handle._version, item._is_output ? "Out" : "In", item._access_index);
            return item._access._all_sub_resources ? "All subresources" : std::format("Mip {}+{} Slice {}+{}",
                item._access._mip_level, item._access._mip_count, item._access._array_slice, item._access._array_slice_count);
        }
    };

    class ResourceLifetimePanel::Timeline final : public UIElement
    {
    public:
        explicit Timeline(ResourceLifetimePanel &panel) : UIElement("ResourceLifetime.Timeline"), _panel(panel)
        {
            SetWantsMouseEvents(true); SetInteractiveEnabled(true); SetFocusable(true);
            SetTooltip("Wheel: resources | Shift+wheel: passes | Ctrl+wheel: zoom | Middle/right drag: pan | F: Fit | Left/right: pass");
            OnMouseDown() += [this](UIEvent &event)
            {
                if (!IsPointInside(event._mouse_position, GetContentRect())) return;
                RequestFocus();
                _target_scroll = {_scroll_x, _scroll_y};
                if (event._key_code == EKey::kMBUTTON || event._key_code == EKey::kRBUTTON)
                {
                    _dragging = true; _drag_origin = event._mouse_position; _drag_scroll = {_scroll_x, _scroll_y};
                }
                else if (event._key_code == EKey::kLBUTTON) Pick(event._mouse_position);
                else return;
                event._is_handled = true;
            };
            OnMouseMove() += [this](UIEvent &event)
            {
                if (!_dragging) return;
                const auto delta = event._mouse_position - _drag_origin;
                _scroll_x = _drag_scroll.x - delta.x; _scroll_y = _drag_scroll.y - delta.y;
                Clamp(); _target_scroll = {_scroll_x, _scroll_y}; InvalidatePaint(); event._is_handled = true;
            };
            OnMouseUp() += [this](UIEvent &) { _dragging = false; };
            _on_focus_lost += [this]() { _dragging = false; };
            OnMouseScroll() += [this](UIEvent &event)
            {
                if (!std::isfinite(event._scroll_delta) || event._scroll_delta == 0.0f) return;
                // WinWindow forwards raw wheel units (120 per detent), including fractional high-resolution input.
                const f32 steps = event._scroll_delta / kWheelDelta;
                if (Input::IsKeyDown(EKey::kCONTROL)) Zoom(std::pow(1.2f, steps));
                else
                {
                    if (Input::IsKeyDown(EKey::kSHIFT)) _target_scroll.x -= steps * 72.0f;
                    else _target_scroll.y -= steps * kRowHeight * 3.0f;
                    Clamp(); InvalidatePaint();
                }
                event._is_handled = true;
            };
            OnKeyDown() += [this](UIEvent &event)
            {
                if (!_panel._snapshot || !PassCount()) return;
                if (event._key_code == EKey::kF) Fit();
                else if (event._key_code == EKey::kLEFT || event._key_code == EKey::kRIGHT)
                {
                    const i32 next = std::clamp(Cursor() + (event._key_code == EKey::kLEFT ? -1 : 1), 0, std::max(0, PassCount() - 1));
                    for (const auto &pass : _panel._snapshot->_passes)
                        if (pass._sorted_index == static_cast<u32>(next)) { _panel.Select(pass._record_index, ~0u, false, {}); break; }
                }
                else return;
                event._is_handled = true;
            };
        }
        Vector2f MeasureDesiredSize() override { return {420.0f, 300.0f}; }
        void Update(f32 dt) override
        {
            UIElement::Update(dt);
            if (_fit_pending && PassCount()) Fit();
            if (_dragging && (!IsPressed() || !IsFocused())) _dragging = false;
            Clamp();
            const f32 blend = std::isfinite(dt) && dt > 0.0f ? 1.0f - std::exp(-kScrollResponse * dt) : 0.0f;
            const auto advance = [blend](f32 current, f32 target)
            {
                const f32 next = current + (target - current) * blend;
                return std::abs(target - next) <= kScrollSnapEpsilon ? target : next;
            };
            const f32 next_x = advance(_scroll_x, _target_scroll.x), next_y = advance(_scroll_y, _target_scroll.y);
            if (next_x != _scroll_x || next_y != _scroll_y)
            {
                _scroll_x = next_x; _scroll_y = next_y;
                InvalidatePaint();
            }
            // Keep the OnDemand widget awake only until the wheel interpolation settles.
            if (_scroll_x != _target_scroll.x || _scroll_y != _target_scroll.y) InvalidatePaint();
            _panel.RefreshStatus();
        }
        void Reset() { _scroll_x = _scroll_y = 0.0f; _target_scroll = Vector2f::kZero; _fit_pending = true; _dragging = false; InvalidatePaint(); }
        void Fit()
        {
            _cell = std::clamp(Lane().z / std::max(1, PassCount()), 0.25f, 160.0f);
            _scroll_x = 0.0f; _target_scroll = {_scroll_x, _scroll_y}; _fit_pending = false; InvalidatePaint();
        }
        void Zoom(f32 factor)
        {
            const f32 center = (_scroll_x + Lane().z * 0.5f) / _cell;
            _cell = std::clamp(_cell * factor, 0.25f, 200.0f);
            _scroll_x = center * _cell - Lane().z * 0.5f;
            _fit_pending = false; Clamp(); _target_scroll = {_scroll_x, _scroll_y}; InvalidatePaint();
        }
        i32 Cursor() const
        {
            if (_panel._snapshot)
                for (const auto &pass : _panel._snapshot->_passes)
                    if (pass._record_index == _panel._selection._pass_record_index) return static_cast<i32>(pass._sorted_index);
            return -1;
        }
        String ViewStatus() const { return std::format("Cell {:.2f} | Scroll {:.1f},{:.1f}", _cell, _scroll_x, _scroll_y); }
    private:
        i32 PassCount() const { return static_cast<i32>(_panel._model.LiveBytes().size()); }
        Vector4f Lane() const
        {
            auto rect = GetContentRect();
            const f32 left = std::min(230.0f, rect.z * 0.45f);
            return {rect.x + left, rect.y, std::max(0.0f, rect.z - left - 8.0f), std::max(0.0f, rect.w - 8.0f)};
        }
        void Clamp()
        {
            const f32 max_x = std::max(0.0f, PassCount() * _cell - Lane().z);
            const f32 max_y = std::max(0.0f, _panel._model.VisibleRows().size() * kRowHeight - std::max(0.0f, Lane().w - kHeaderHeight));
            _scroll_x = std::clamp(_scroll_x, 0.0f, max_x); _scroll_y = std::clamp(_scroll_y, 0.0f, max_y);
            _target_scroll.x = std::clamp(_target_scroll.x, 0.0f, max_x); _target_scroll.y = std::clamp(_target_scroll.y, 0.0f, max_y);
        }
        void Pick(Vector2f point)
        {
            if (!_panel._snapshot || !PassCount()) return;
            const auto rect = GetContentRect(); const auto lane = Lane();
            const i32 pass_index = static_cast<i32>(std::floor((point.x - lane.x + _scroll_x) / _cell));
            u32 pass_record = ~0u;
            if (point.x >= lane.x && pass_index >= 0 && pass_index < PassCount())
                for (const auto &pass : _panel._snapshot->_passes)
                    if (pass._sorted_index == static_cast<u32>(pass_index)) { pass_record = pass._record_index; break; }
            if (point.y < rect.y + kHeaderHeight) { if (pass_record != ~0u) _panel.Select(pass_record, ~0u, false, {}); return; }
            const i32 index = static_cast<i32>((point.y - rect.y - kHeaderHeight + _scroll_y) / kRowHeight);
            const auto &visible = _panel._model.VisibleRows();
            if (index < 0 || index >= static_cast<i32>(visible.size())) return;
            const auto &row = _panel._model.Rows()[visible[index]];
            const auto &resource = _panel._snapshot->_resources[row._resource_index];
            // A marker resolves the original declared version/boundary; a band selects its allocation identity.
            if (point.x >= lane.x && std::abs(point.x - (lane.x + (pass_index + 0.5f) * _cell - _scroll_x)) <= 7.0f)
                for (const auto &access : row._accesses)
                    if (access._sorted_index == static_cast<u32>(pass_index))
                    {
                        _panel.Select(access._pass_record_index, access._access_index, access._is_output, access._handle); return;
                    }
            _panel.Select(pass_record, ~0u, false, resource._handle);
        }
        void RenderImpl(UIRenderer &renderer) override
        {
            const auto rect = GetContentRect(); const auto lane = Lane();
            const UIColorTokens fallback; const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
            renderer.PushScissor(rect); renderer.DrawQuad(rect, Brush(colors._surface));
            const auto snapshot = _panel._snapshot;
            if (!snapshot || snapshot->_resources.empty())
            {
                Label(renderer, "Select a graph. Live lifetime data is collected only while this page is open.",
                    {rect.x + 8, rect.y + 12, rect.z - 16, 40}, colors._text_primary); renderer.PopScissor(); return;
            }
            Label(renderer, "Resource / Estimated size", {rect.x + 6, rect.y + 6, lane.x - rect.x - 8, 22}, colors._text_primary);
            Label(renderer, "Live transient memory\nFull graph / Estimated", {rect.x + 6, rect.y + 50, lane.x - rect.x - 8, 42}, colors._text_disabled);
            const i32 cursor = Cursor();
            const i32 first_pass = std::max(0, static_cast<i32>(_scroll_x / _cell));
            const i32 last_pass = std::min(PassCount(), static_cast<i32>((_scroll_x + lane.z) / _cell) + 1);
            renderer.PushScissor(lane);
            const f32 base = rect.y + kHeaderHeight - 12.0f;
            const f64 peak = std::max<u64>(1u, _panel._model.PeakBytes());
            for (i32 i = first_pass; i < last_pass; ++i)
            {
                const f32 x = lane.x + i * _cell - _scroll_x;
                renderer.DrawLine({x, rect.y}, {x, rect.y + lane.w}, 1.0f, colors._border);
                if (i == cursor)
                {
                    Color shade = colors._accent; shade.a = 0.12f;
                    renderer.DrawQuad({x, rect.y, _cell, lane.w}, Brush(shade));
                    renderer.DrawLine({x + _cell * 0.5f, rect.y}, {x + _cell * 0.5f, rect.y + lane.w}, 1.0f, colors._accent);
                }
                const f32 y = base - static_cast<f32>(_panel._model.LiveBytes()[i] / peak * 60.0);
                Color fill = colors._accent; fill.a = 0.15f;
                renderer.DrawQuad({x, y, _cell, base - y}, Brush(fill));
                renderer.DrawLine({x, y}, {x + _cell, y}, 1.5f, colors._accent);
                if (i + 1 < PassCount())
                {
                    const f32 next_y = base - static_cast<f32>(_panel._model.LiveBytes()[i + 1] / peak * 60.0);
                    renderer.DrawLine({x + _cell, y}, {x + _cell, next_y}, 1.5f, colors._accent);
                }
                if (_cell >= 58.0f) Label(renderer, Bytes(_panel._model.LiveBytes()[i]), {x + 3, y - 16, _cell - 4, 16}, colors._text_disabled, 9.0f);
            }
            const u32 stride = std::max(1u, static_cast<u32>(std::ceil(45.0f / _cell)));
            for (const auto &pass : snapshot->_passes)
            {
                if (pass._sorted_index < static_cast<u32>(first_pass) || pass._sorted_index >= static_cast<u32>(last_pass)) continue;
                const f32 x = lane.x + pass._sorted_index * _cell - _scroll_x;
                if (pass._sorted_index % stride == 0 || static_cast<i32>(pass._sorted_index) == cursor)
                    Label(renderer, std::format("P{}{}", pass._sorted_index, pass._is_debugger_internal ? "*" : ""),
                        {x + 2, rect.y + 3, std::max(_cell - 3, 40.0f), 16}, colors._text_primary, 10.0f);
                if (_cell >= 65.0f) Label(renderer, pass._name, {x + 2, rect.y + 20, _cell - 3, 18}, colors._text_primary, 10.0f);
            }
            renderer.PopScissor();
            const auto &visible = _panel._model.VisibleRows();
            const u32 first_row = static_cast<u32>(_scroll_y / kRowHeight);
            const u32 last_row = std::min(static_cast<u32>(visible.size()), first_row +
                static_cast<u32>(std::max(0.0f, lane.w - kHeaderHeight) / kRowHeight) + 2u);
            renderer.PushScissor({rect.x, rect.y + kHeaderHeight, rect.z, std::max(0.0f, lane.w - kHeaderHeight)});
            for (u32 i = first_row; i < last_row; ++i)
            {
                const auto &row = _panel._model.Rows()[visible[i]];
                const auto &resource = snapshot->_resources[row._resource_index];
                const f32 y = rect.y + kHeaderHeight + i * kRowHeight - _scroll_y;
                const bool selected = _panel._selection._resource_handle.IsValid() && resource._handle._id == _panel._selection._resource_handle._id;
                if (selected) renderer.DrawQuad({rect.x, y, rect.z, kRowHeight}, Brush(colors._surface_hovered));
                Label(renderer, std::format("{} {}  {}", resource._is_texture ? "TEX" : "BUF", GroupName(row._group), resource._name),
                    {rect.x + 6, y + 1, lane.x - rect.x - 10, 14}, selected ? colors._accent : colors._text_primary, 10.5f);
                Label(renderer, resource._has_estimated_size ? Bytes(resource._estimated_size_bytes) : "Unknown size",
                    {rect.x + 6, y + 15, lane.x - rect.x - 10, 13}, colors._text_disabled, 9.0f);
                renderer.PushScissor({lane.x, y, lane.z, kRowHeight});
                if (resource._first_use >= 0 && resource._last_use >= resource._first_use)
                {
                    Color band = colors._accent; band.a = resource._is_imported ? 0.12f : 0.32f;
                    const f32 x = lane.x + resource._first_use * _cell - _scroll_x + 1;
                    const f32 width = std::max(1.0f, (resource._last_use - resource._first_use + 1) * _cell - 2);
                    renderer.DrawQuad({x, y + 5, width, 18}, Brush(band), Vector4f(3.0f));
                    renderer.DrawBox({x, y + 5}, {width, 18}, 1.0f, resource._is_imported ? colors._text_disabled : colors._accent);
                }
                // Combine same-pass declarations for shape; Inspector retains every original access/version/range.
                u32 previous_pass = ~0u, mode = 0u;
                const auto marker = [&](u32 pass, u32 access_mode)
                {
                    if (pass == ~0u || pass < static_cast<u32>(first_pass) || pass >= static_cast<u32>(last_pass)) return;
                    const f32 x = lane.x + (pass + 0.5f) * _cell - _scroll_x, cy = y + 14;
                    const Color color = access_mode == 1u ? colors._text_primary : colors._accent;
                    if (access_mode == 3u)
                    {
                        renderer.DrawLine({x, cy - 5}, {x + 5, cy}, 2.0f, color);
                        renderer.DrawLine({x + 5, cy}, {x, cy + 5}, 2.0f, color);
                        renderer.DrawLine({x, cy + 5}, {x - 5, cy}, 2.0f, color);
                        renderer.DrawLine({x - 5, cy}, {x, cy - 5}, 2.0f, color);
                    }
                    else if (access_mode) renderer.DrawQuad({x - 4, cy - 4, 8, 8}, Brush(color), Vector4f(access_mode == 1u ? 4.0f : 0.0f));
                };
                for (const auto &access : row._accesses)
                {
                    if (access._sorted_index != previous_pass) { marker(previous_pass, mode); mode = 0u; previous_pass = access._sorted_index; }
                    mode |= ResourceLifetimeModel::AccessMode(access._access._usage);
                }
                marker(previous_pass, mode);
                renderer.PopScissor();
                renderer.DrawLine({rect.x, y + kRowHeight}, {rect.x + rect.z, y + kRowHeight}, 1.0f, colors._border);
            }
            renderer.PopScissor();
            // Scroll thumbs share the same logical extents used by wheel and drag navigation.
            if (PassCount() * _cell > lane.z && lane.z > 0)
            {
                const f32 total = PassCount() * _cell;
                renderer.DrawQuad({lane.x + _scroll_x / total * lane.z, rect.y + rect.w - 6, lane.z / total * lane.z, 4}, Brush(colors._text_disabled));
            }
            const f32 body_height = std::max(0.0f, lane.w - kHeaderHeight), total_height = visible.size() * kRowHeight;
            if (total_height > body_height && body_height > 0)
                renderer.DrawQuad({rect.x + rect.z - 6, rect.y + kHeaderHeight + _scroll_y / total_height * body_height,
                    4, body_height / total_height * body_height}, Brush(colors._text_disabled));
            renderer.PopScissor();
        }
        ResourceLifetimePanel &_panel;
        f32 _cell = 75.0f, _scroll_x = 0.0f, _scroll_y = 0.0f;
        bool _fit_pending = true, _dragging = false;
        Vector2f _drag_origin{}, _drag_scroll{};
        Vector2f _target_scroll = Vector2f::kZero;
    };

    ResourceLifetimePanel::ResourceLifetimePanel()
    {
        Name("ResourceLifetime.Root");
        _access_source = MakeScope<AccessSource>();
        auto *tools_scroll = AddChild<ScrollView>();
        tools_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 36});
        auto *tools = tools_scroll->AddChild<HorizontalBox>(); tools->SetPadding(Padding(4.0f));
        _search = tools->AddChild<InputBlock>(); _search->Name("ResourceLifetime.Search"); _search->SetPlaceholder("Search resources");
        _search->SetContent({}, false);
        _search->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({150, 26});
        const auto dropdown = [tools](const char *name, Vector<String> items, f32 width)
        {
            auto *item = tools->AddChild<Dropdown>(items); item->Name(name); item->SetSelectedIndex(0, false);
            item->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 26}).Margin(Padding(4, 0, 0, 0));
            return item;
        };
        _type = dropdown("ResourceLifetime.Type", {"All types", "Textures", "Buffers"}, 108);
        _group = dropdown("ResourceLifetime.Group", {"All groups", "Transient", "Imported", "Exported"}, 112);
        _sort = dropdown("ResourceLifetime.Sort", {"First use", "Size", "Lifetime"}, 96);
        _live = tools->AddChild<CheckBox>(); _live->Name("ResourceLifetime.LiveAtPass");
        _live->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({26, 26});
        tools->AddChild<Text>("Live at pass")->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({84, 26});
        const auto button = [tools](const char *name, const char *text, f32 width)
        {
            auto *item = tools->AddChild<Button>(text); item->Name(name);
            item->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFixed, ESizePolicy::kFixed).Size({width, 26}); return item;
        };
        auto *zoom_out = button("ResourceLifetime.ZoomOut", "Zoom out", 72);
        auto *fit = button("ResourceLifetime.Fit", "Fit", 44);
        auto *zoom_in = button("ResourceLifetime.ZoomIn", "Zoom in", 66);
        const auto text = [](UIElement *parent, const char *name, f32 height)
        {
            auto *item = parent->AddChild<Text>(); item->Name(name); item->SetFontRole(EUIFontRole::kMonospace);
            item->FontSize(11.0f); item->SetSelectable(true);
            item->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, height}); return item;
        };
        auto *metric_scroll = AddChild<ScrollView>();
        metric_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 48});
        _metrics = text(metric_scroll, "ResourceLifetime.Metrics", 44);
        auto *legend = text(this, "ResourceLifetime.Legend", 24);
        legend->SetText("Circle: Read | Square: Write | Diamond: ReadWrite | * debugger pass | Inclusive compiled pass intervals");
        auto *workspace = AddChild<SplitView>(); workspace->SetRatio(0.70f);
        workspace->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        _timeline = workspace->AddChild<Timeline>(*this);
        auto *inspector = workspace->AddChild<VerticalBox>(); inspector->SetPadding(Padding(6.0f));
        text(inspector, "ResourceLifetime.InspectorTitle", 24)->SetText("RESOURCE INSPECTOR");
        auto *description = inspector->AddChild<ScrollView>();
        description->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 225});
        _inspector = description->AddChild<Text>(); _inspector->Name("ResourceLifetime.Inspector");
        _inspector->FontSize(11.0f); _inspector->SetFontRole(EUIFontRole::kMonospace); _inspector->SetSelectable(true);
        text(inspector, "ResourceLifetime.AccessTitle", 24)->SetText("DECLARED PASS ACCESSES");
        _access_table = inspector->AddChild<UITableElement>(); _access_table->Name("ResourceLifetime.Accesses");
        _access_table->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFill);
        const char *columns[] = {"Pass", "Use", "Version / Access", "Subresources"};
        const f32 widths[] = {160, 42, 125, 170};
        for (u32 i = 0; i < 4; ++i)
        {
            TableColumn column; column._name = columns[i]; column._width = widths[i]; column._sortable = false;
            _access_table->AddColumn(column);
        }
        _access_table->GetStyleOverride().SetRowHeight(26.0f); _access_table->GetStyleOverride().SetFontRole(EUIFontRole::kMonospace);
        _access_table->GetStyleOverride().SetFontSize(10.5f); _access_table->SetDataSource(_access_source.get());
        auto *status_scroll = AddChild<ScrollView>();
        status_scroll->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kFixed).Size({0, 44});
        _status = text(status_scroll, "ResourceLifetime.Status", 40);
        _search->_on_content_changed += [this](String) { ApplyFilter(); };
        for (auto *item : {_type, _group, _sort}) item->_on_selected_changed += [this](i32) { ApplyFilter(); };
        _live->_on_click += [this](bool) { ApplyFilter(); };
        fit->OnMouseClick() += [this](UIEvent &) { _timeline->Fit(); };
        zoom_out->OnMouseClick() += [this](UIEvent &) { _timeline->Zoom(1.0f / 1.25f); };
        zoom_in->OnMouseClick() += [this](UIEvent &) { _timeline->Zoom(1.25f); };
        _access_table->_on_selection_changed += [this](i32 row)
        {
            if (_refreshing || row < 0 || row >= _access_source->GetRowCount()) return;
            const auto access = _access_source->_accesses[row]; Select(access._pass_record_index, access._access_index, access._is_output, access._handle);
        };
        RefreshDetails();
    }
    ResourceLifetimePanel::~ResourceLifetimePanel() { _access_table->SetDataSource(nullptr); }
    void ResourceLifetimePanel::SetSnapshot(Ref<const RenderGraphDebugSnapshot> snapshot)
    {
        if (_snapshot == snapshot) return;
        const bool reset = !_snapshot || !snapshot || _snapshot->_view_id != snapshot->_view_id || _snapshot->_passes.size() != snapshot->_passes.size();
        _snapshot = std::move(snapshot); _model.SetSnapshot(_snapshot);
        if (reset) _timeline->Reset();
        ApplyFilter();
    }
    void ResourceLifetimePanel::SetSelection(const FrameAnalysisSelection &selection)
    {
        _selection = selection; ApplyFilter();
    }
    void ResourceLifetimePanel::Select(u32 pass, u32 access, bool output, RGHandle handle)
    {
        if (_on_selected) _on_selected(pass, access, output, handle);
    }
    void ResourceLifetimePanel::ApplyFilter()
    {
        const auto group = _group->GetSelectedIndex();
        _model.SetFilter(_search->GetContent(), std::max(0, _type->GetSelectedIndex()), group <= 0 ? 7u : 1u << (group - 1),
            std::max(0, _sort->GetSelectedIndex()), _live->IsChecked() ? _timeline->Cursor() : -1);
        _timeline->InvalidatePaint(); RefreshDetails();
    }
    void ResourceLifetimePanel::RefreshDetails()
    {
        _refreshing = true;
        _metrics->SetText(std::format("Resources {} | Transient {} | Total Resource Size {} (transient, estimated{})\n"
            "Peak Live Memory {} at P{} | Unknown transient sizes {} | Full graph, independent of filters",
            _model.Rows().size(), _model.TransientCount(), Bytes(_model.TotalBytes()), _model.UnknownSizeCount() ? ", known sizes only / incomplete" : "",
            Bytes(_model.PeakBytes()), _model.PeakPass(), _model.UnknownSizeCount()));
        String details = "Select a resource band or access marker.";
        _access_source->_accesses.clear(); _access_source->_snapshot = _snapshot;
        if (_snapshot)
            for (const auto &row : _model.Rows())
            {
                const auto &resource = _snapshot->_resources[row._resource_index];
                if (!_selection._resource_handle.IsValid() || resource._handle._id != _selection._resource_handle._id) continue;
                details = std::format("{}\n{} | {}{}\nR{} v{} (selected v{})\nEstimated Size: {}\nAllocation size: Unknown\nAlignment: Unknown\n"
                    "First use: {} | Last use: {}\nLifetime: {} passes | Versions: {}\n",
                    resource._name, resource._is_texture ? "Texture" : "Buffer", GroupName(row._group),
                    resource._is_imported && resource._is_exported ? " / Exported" : "",
                    resource._handle._id, resource._handle._version, _selection._resource_handle._version,
                    resource._has_estimated_size ? Bytes(resource._estimated_size_bytes) : "Unknown", resource._first_use, resource._last_use,
                    resource._first_use < 0 ? 0 : resource._last_use - resource._first_use + 1, resource._versions.size());
                if (resource._is_texture)
                {
                    const auto &desc = resource._texture_desc;
                    details += std::format("{} x {} x {} | {}\nMips {} | Layers {} | Samples {}\nUsage: 0x{:x}", desc._extent._width, desc._extent._height,
                        desc._extent._depth, RHI::GetFormatInfo(desc._format)._name, desc._mip_levels, desc._array_layers,
                        desc._sample_count, static_cast<u32>(desc._usage));
                }
                else details += std::format("Requested bytes: {}\nUsage: 0x{:x} | Memory: {}", resource._buffer_desc._size,
                    static_cast<u32>(resource._buffer_desc._usage), static_cast<u32>(resource._buffer_desc._memory));
                details += "\nVersion intervals:";
                for (const auto &version : resource._versions)
                    details += std::format("\nv{}: {}..{}", version._handle._version, version._first_use, version._last_use);
                _access_source->_accesses = row._accesses; break;
            }
        _inspector->SetText(details); _access_table->Refresh(); _access_table->ClearSelection();
        for (u32 i = 0; i < _access_source->_accesses.size(); ++i)
        {
            const auto &access = _access_source->_accesses[i];
            if (access._pass_record_index == _selection._pass_record_index && access._access_index == _selection._access_index &&
                access._is_output == _selection._is_output) _access_table->SetSelectedRow(static_cast<i32>(i));
        }
        RefreshStatus();
        _refreshing = false;
    }
    void ResourceLifetimePanel::RefreshStatus()
    {
        const i32 cursor = _timeline->Cursor();
        _status->SetText(std::format("Rows {}/{} | {} | Pass {} | Live transient {} resources / {} estimated\n"
            "Logical demand only. Pool capacity, allocation and residency: not captured. Physical Memory View: future.",
            _model.VisibleRows().size(), _model.Rows().size(), _timeline->ViewStatus(), cursor,
            cursor >= 0 ? _model.LiveCounts()[cursor] : 0u, cursor >= 0 ? Bytes(_model.LiveBytes()[cursor]) : "—"));
    }
}
