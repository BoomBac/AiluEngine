#include "Widgets/RenderGraphCanvas.h"
#include "Framework/Common/Input.h"
#include "UI/Basic.h"
#include "UI/Style/UITheme.h"
#include "UI/TextRenderer.h"
#include "UI/UIFramework.h"
#include "UI/UIRenderer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace Ailu::Editor
{
    using namespace Render::RDG;
    namespace
    {
        constexpr f32 kDetailHeight = 120.0f;
        constexpr f32 kMinZoom = 0.00001f;
        constexpr f32 kMaxZoom = 2.5f;
        UI::UIBrush Brush(Color color)
        {
            UI::UIBrush brush;
            brush._type = UI::EUIBrushType::kColor;
            brush._tint = color;
            return brush;
        }

        bool Intersects(Vector4f a, Vector4f b)
        {
            return a.x < b.x + b.z && a.x + a.z > b.x && a.y < b.y + b.w && a.y + a.w > b.y;
        }

        Vector2f Bezier(Vector2f a, Vector2f b, Vector2f c, Vector2f d, f32 t)
        {
            const f32 inv = 1.0f - t;
            return a * (inv * inv * inv) + b * (3.0f * inv * inv * t) + c * (3.0f * inv * t * t) + d * (t * t * t);
        }

        void EdgePoints(const RenderGraphCanvasEdge &edge, Vector2f &a, Vector2f &b, Vector2f &c, Vector2f &d)
        {
            const f32 tangent = std::max(48.0f, (edge._end_x - edge._start_x) * 0.45f);
            a = {edge._start_x, edge._start_y};
            d = {edge._end_x, edge._end_y};
            b = a + Vector2f(tangent, 0.0f);
            c = d + Vector2f(-tangent, 0.0f);
        }

        f32 SegmentDistanceSquared(Vector2f point, Vector2f a, Vector2f b)
        {
            const auto delta = b - a;
            const f32 length = delta.x * delta.x + delta.y * delta.y;
            const auto relative = point - a;
            const f32 t = length > 0.0001f ? std::clamp((relative.x * delta.x + relative.y * delta.y) / length, 0.0f, 1.0f) : 0.0f;
            const auto nearest = a + delta * t - point;
            return nearest.x * nearest.x + nearest.y * nearest.y;
        }

        const char *PassType(EPassType type)
        {
            const char *names[] = {"Graphics", "Compute", "Async compute", "Copy", "Ray tracing"};
            const auto index = static_cast<u32>(type);
            return index < 5u ? names[index] : "Unknown";
        }

        String Usage(u32 usage)
        {
            const char *names[] = {"SRV", "UAV", "RTV", "DSV", "CopySrc", "CopyDst", "Indirect", "ASRead", "Vertex", "ASWrite"};
            String text;
            for (u32 i = 0u; i < 10u; ++i)
                if (usage & (1u << i))
                    text += (text.empty() ? String() : String("|")) + names[i];
            return text.empty() ? std::format("0x{:x}", usage) : text;
        }

        void DrawTextClipped(UI::UIRenderer &renderer, const String &text, Vector4f rect, f32 size, Color color, UI::EUIFontRole role)
        {
            if (rect.z <= 0.0f || rect.w <= 0.0f)
                return;
            renderer.PushScissor(rect);
            renderer.DrawText(text, rect.xy, size, color, Vector2f::kOne, UI::TextRenderer::GetFont(role));
            renderer.PopScissor();
        }
    }

    RenderGraphCanvas::RenderGraphCanvas() : UIElement("GraphicsAnalyzer.Canvas")
    {
        SetWantsMouseEvents(true);
        SetInteractiveEnabled(true);
        SetFocusable(true);
        _status = AddChild<UI::Text>();
        _status->Name("GraphicsAnalyzer.GraphStatus");
        _status->SetFontRole(UI::EUIFontRole::kMonospace);
        _status->FontSize(11.5f);
        _status->SetHitTestVisible(false);
        RefreshStatus();
        OnMouseDown() += [this](UI::UIEvent &event)
        {
            if (!IsPointInside(event._mouse_position, Viewport()))
                return;
            RequestFocus();
            _drag_mouse = event._mouse_position;
            _drag_offset = _view_offset;
            if (event._key_code == EKey::kRBUTTON || event._key_code == EKey::kMBUTTON)
                _panning = true;
            else if (event._key_code == EKey::kLBUTTON)
            {
                if (IsPointInside(event._mouse_position, MiniMapRect()))
                {
                    _minimap_drag = true;
                    NavigateMiniMap(event._mouse_position);
                }
                else if (const u32 node = HitNode(event._mouse_position); node != ~0u)
                {
                    if (_on_pass_selected)
                        _on_pass_selected(_model.Nodes()[node]._pass_record_index);
                }
                else if (const u32 edge = HitEdge(event._mouse_position); edge != ~0u)
                {
                    if (_on_dependency_selected)
                        _on_dependency_selected(_model.Edges()[edge]._snapshot_index);
                }
                else
                    _panning = true;
            }
            event._is_handled = true;
        };
        OnMouseMove() += [this](UI::UIEvent &event)
        {
            if (_panning)
            {
                _view_offset = _drag_offset + event._mouse_position - _drag_mouse;
                RefreshStatus();
                InvalidatePaint();
            }
            else if (_minimap_drag)
                NavigateMiniMap(event._mouse_position);
            else
                UpdateHover(event._mouse_position);
            event._is_handled = true;
        };
        OnMouseUp() += [this](UI::UIEvent &event) { EndInteraction(); event._is_handled = true; };
        OnMouseExit() += [this](UI::UIEvent &)
        {
            if (_hover_node != ~0u || _hover_edge != ~0u)
            {
                _hover_node = _hover_edge = ~0u;
                InvalidatePaint();
            }
        };
        OnMouseScroll() += [this](UI::UIEvent &event)
        {
            if (event._scroll_delta == 0.0f || !IsPointInside(event._mouse_position, Viewport()))
                return;
            const auto graph_point = ScreenToGraph(event._mouse_position);
            _zoom = std::clamp(_zoom * (event._scroll_delta > 0.0f ? 1.15f : 1.0f / 1.15f), kMinZoom, kMaxZoom);
            _view_offset = event._mouse_position - Viewport().xy - graph_point * _zoom;
            _pending_fit = false;
            RefreshStatus();
            InvalidatePaint();
            event._is_handled = true;
        };
        OnKeyDown() += [this](UI::UIEvent &event)
        {
            if (event._key_code == EKey::kF)
                Fit();
            else if (event._key_code == EKey::kESCAPE)
                EndInteraction();
            else
                return;
            event._is_handled = true;
        };
        _on_focus_lost += [this]() { EndInteraction(); };
    }

    void RenderGraphCanvas::SetSnapshot(Ref<const RenderGraphDebugSnapshot> snapshot)
    {
        if (_model.Snapshot() == snapshot)
            return;
        const auto previous = _model.Snapshot();
        const bool new_context = !previous || !snapshot || previous->_view_id != snapshot->_view_id ||
            previous->_execution_id != snapshot->_execution_id || previous->_passes.size() != snapshot->_passes.size();
        _model.SetSnapshot(std::move(snapshot));
        _hover_node = _hover_edge = ~0u;
        if (new_context)
        {
            EndInteraction();
            _pending_fit = true;
        }
        RefreshStatus();
        InvalidatePaint();
    }

    void RenderGraphCanvas::SetSelection(const FrameAnalysisSelection &selection)
    {
        if (_selection._pass_record_index == selection._pass_record_index && _selection._dependency_index == selection._dependency_index &&
            _selection._resource_handle == selection._resource_handle && _selection._graph_execution_id == selection._graph_execution_id)
            return;
        _selection = selection;
        RefreshStatus();
        InvalidatePaint();
    }

    void RenderGraphCanvas::SetFilter(const String &pass_query, const String &resource_query, u32 type_mask, bool show_internal)
    {
        const auto revision = _model.Revision();
        _model.SetFilter(pass_query, resource_query, type_mask, show_internal);
        if (_model.Revision() != revision)
        {
            _hover_node = _hover_edge = ~0u;
            RefreshStatus();
            InvalidatePaint();
        }
    }

    void RenderGraphCanvas::SetView(Vector2f offset, f32 zoom)
    {
        if (!std::isfinite(offset.x) || !std::isfinite(offset.y) || !std::isfinite(zoom))
            return;
        _view_offset = offset;
        _zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
        _pending_fit = false;
        RefreshStatus();
        InvalidatePaint();
    }

    void RenderGraphCanvas::SetEmptyMessage(const String &message)
    {
        if (_empty_message == message)
            return;
        _empty_message = message;
        InvalidatePaint();
    }

    void RenderGraphCanvas::RefreshStatus()
    {
        u32 visible_nodes = 0u, visible_edges = 0u, matched_nodes = 0u, matched_edges = 0u;
        for (const auto &node : _model.Nodes())
        {
            visible_nodes += node._visible;
            matched_nodes += node._visible && node._matches;
        }
        for (const auto &edge : _model.Edges())
        {
            visible_edges += edge._visible;
            matched_edges += edge._visible && edge._matches;
        }
        _status->SetText(std::format("Nodes {}/{} | Edges {}/{} | Matches {}/{} | Zoom {:.3f}% | Pan {:.1f},{:.1f} | Edge {}\n"
            "Last paint {:.3f} ms | Drawn {} nodes / {} edges",
            visible_nodes, _model.Nodes().size(), visible_edges, _model.Edges().size(), matched_nodes, matched_edges, _zoom * 100.0f,
            _view_offset.x, _view_offset.y, _selection._dependency_index == ~0u ? String("—") : std::to_string(_selection._dependency_index),
            _last_paint_ms, _painted_nodes, _painted_edges));
    }

    void RenderGraphCanvas::MeasureAndArrange(f32 dt)
    {
        const auto rect = GetContentRect();
        _status->Arrange(8.0f, std::max(0.0f, rect.w - 44.0f), std::max(0.0f, rect.z - 16.0f), std::min(44.0f, rect.w));
    }

    Vector4f RenderGraphCanvas::Viewport() const
    {
        auto rect = GetContentRect();
        rect.w = std::max(0.0f, rect.w - kDetailHeight);
        return rect;
    }

    Vector4f RenderGraphCanvas::NodeRect(const RenderGraphCanvasNode &node) const
    {
        const auto position = GraphToScreen({node._x, node._y});
        return {position.x, position.y, node._width * _zoom, node._height * _zoom};
    }

    Vector2f RenderGraphCanvas::GraphToScreen(Vector2f point) const { return Viewport().xy + _view_offset + point * _zoom; }
    Vector2f RenderGraphCanvas::ScreenToGraph(Vector2f point) const { return (point - Viewport().xy - _view_offset) / _zoom; }
    Vector2f RenderGraphCanvas::MeasureDesiredSize() { return {480.0f, 320.0f}; }

    void RenderGraphCanvas::Fit()
    {
        const auto viewport = Viewport();
        if (viewport.z <= 40.0f || viewport.w <= 40.0f)
        {
            _pending_fit = true;
            return;
        }
        const f32 width = std::max(1.0f, _model.BoundsWidth());
        const f32 height = std::max(1.0f, _model.BoundsHeight());
        _zoom = std::clamp(std::min((viewport.z - 40.0f) / width, (viewport.w - 40.0f) / height), kMinZoom, 1.0f);
        _view_offset = {(viewport.z - width * _zoom) * 0.5f, (viewport.w - height * _zoom) * 0.5f};
        _pending_fit = false;
        RefreshStatus();
        InvalidatePaint();
    }

    void RenderGraphCanvas::Update(f32 dt)
    {
        UIElement::Update(dt);
        if (_pending_fit)
            Fit();
        if ((_panning || _minimap_drag) && (!IsPressed() || !IsFocused()))
            EndInteraction();
    }

    void RenderGraphCanvas::EndInteraction()
    {
        _panning = _minimap_drag = false;
    }

    Vector4f RenderGraphCanvas::MiniMapRect() const
    {
        const auto viewport = Viewport();
        if (_model.Nodes().empty() || viewport.z < 280.0f || viewport.w < 180.0f)
            return {0.0f, 0.0f, 0.0f, 0.0f};
        return {viewport.x + viewport.z - 180.0f, viewport.y + viewport.w - 120.0f, 168.0f, 108.0f};
    }

    bool RenderGraphCanvas::MiniMapGeometry(Vector4f &rect, Vector2f &origin, f32 &scale) const
    {
        rect = MiniMapRect();
        if (rect.z <= 0.0f || rect.w <= 0.0f)
            return false;
        scale = std::min((rect.z - 12.0f) / std::max(1.0f, _model.BoundsWidth()), (rect.w - 12.0f) / std::max(1.0f, _model.BoundsHeight()));
        origin = {rect.x + 6.0f, rect.y + 6.0f};
        return true;
    }

    void RenderGraphCanvas::NavigateMiniMap(Vector2f point)
    {
        Vector4f rect;
        Vector2f origin;
        f32 scale;
        if (!MiniMapGeometry(rect, origin, scale))
            return;
        point.x = std::clamp(point.x, rect.x, rect.x + rect.z);
        point.y = std::clamp(point.y, rect.y, rect.y + rect.w);
        _view_offset = Viewport().zw * 0.5f - (point - origin) * (_zoom / scale);
        _pending_fit = false;
        RefreshStatus();
        InvalidatePaint();
    }

    u32 RenderGraphCanvas::HitNode(Vector2f point) const
    {
        if (!IsPointInside(point, Viewport()) || IsPointInside(point, MiniMapRect()))
            return ~0u;
        for (u32 i = 0u; i < _model.Nodes().size(); ++i)
            if (_model.Nodes()[i]._visible && IsPointInside(point, NodeRect(_model.Nodes()[i])))
                return i;
        return ~0u;
    }

    u32 RenderGraphCanvas::HitEdge(Vector2f point) const
    {
        if (!IsPointInside(point, Viewport()) || IsPointInside(point, MiniMapRect()))
            return ~0u;
        u32 nearest = ~0u;
        f32 nearest_distance = 49.0f;
        for (u32 i = 0u; i < _model.Edges().size(); ++i)
        {
            const auto &edge = _model.Edges()[i];
            if (!edge._visible)
                continue;
            Vector2f a, b, c, d;
            EdgePoints(edge, a, b, c, d);
            a = GraphToScreen(a); b = GraphToScreen(b); c = GraphToScreen(c); d = GraphToScreen(d);
            const f32 left = std::min({a.x, b.x, c.x, d.x}), top = std::min({a.y, b.y, c.y, d.y});
            const f32 right = std::max({a.x, b.x, c.x, d.x}), bottom = std::max({a.y, b.y, c.y, d.y});
            if (!IsPointInside(point, {left - 7.0f, top - 7.0f, right - left + 14.0f, bottom - top + 14.0f}))
                continue;
            auto previous = a;
            for (u32 segment = 1u; segment <= 24u; ++segment)
            {
                const auto next = Bezier(a, b, c, d, static_cast<f32>(segment) / 24.0f);
                const auto distance = SegmentDistanceSquared(point, previous, next);
                if (distance < nearest_distance)
                {
                    nearest_distance = distance;
                    nearest = i;
                }
                previous = next;
            }
        }
        return nearest;
    }

    void RenderGraphCanvas::UpdateHover(Vector2f point)
    {
        const u32 node = HitNode(point);
        const u32 edge = node == ~0u ? HitEdge(point) : ~0u;
        if (node != _hover_node || edge != _hover_edge)
        {
            _hover_node = node;
            _hover_edge = edge;
            InvalidatePaint();
        }
    }

    String RenderGraphCanvas::DependencyDetails(u32 index) const
    {
        const auto snapshot = _model.Snapshot();
        if (!snapshot || index >= snapshot->_dependencies.size())
            return {};
        const auto &dependency = snapshot->_dependencies[index];
        String name;
        for (const auto &edge : _model.Edges())
            if (edge._snapshot_index == index)
            {
                const auto &producer = snapshot->_passes[_model.Nodes()[edge._producer_node]._snapshot_index];
                if (edge._producer_access_index < producer._accesses.size())
                    name = producer._accesses[edge._producer_access_index]._resource_name;
                break;
            }
        return std::format("{} | R{} v{}\nPass #{} -> #{} | {}{}\nMip {} +{} | Slice {} +{} | {}",
            name, dependency._handle._id, dependency._handle._version, dependency._producer_record_index, dependency._consumer_record_index,
            Usage(static_cast<u32>(dependency._access._usage)), dependency._is_ordering_only ? " | ordering only (no input preview)" : "",
            dependency._access._mip_level, dependency._access._mip_count, dependency._access._array_slice, dependency._access._array_slice_count,
            dependency._access._all_sub_resources ? "all subresources" : "explicit range");
    }

    String RenderGraphCanvas::NodeDetails(u32 index) const
    {
        const auto snapshot = _model.Snapshot();
        if (!snapshot || index >= _model.Nodes().size())
            return {};
        const auto &node = _model.Nodes()[index];
        const auto &pass = snapshot->_passes[node._snapshot_index];
        return std::format("{}\n{} | record #{} | compiled #{} | {}{}\n{} inputs ({} imported) | {} outputs ({} terminal)",
            pass._name, PassType(pass._type), pass._record_index, pass._sorted_index, snapshot->_execution_status,
            pass._is_debugger_internal ? " | internal debugger" : "", node._input_count, node._imported_input_count,
            node._output_count, node._final_output_count);
    }

    void RenderGraphCanvas::RenderImpl(UI::UIRenderer &renderer)
    {
        const auto start = std::chrono::steady_clock::now();
        _painted_nodes = _painted_edges = 0u;
        const auto full_rect = GetContentRect();
        const auto viewport = Viewport();
        const UI::UIColorTokens fallback;
        const auto &colors = GetTheme() ? GetTheme()->_colors : fallback;
        renderer.PushScissor(full_rect);
        renderer.DrawQuad(full_rect, Brush(colors._surface));
        renderer.PushScissor(viewport);
        const f32 grid_step = 32.0f * std::max(0.5f, _zoom);
        Color grid = colors._border;
        grid.a *= 0.35f;
        for (f32 x = viewport.x + std::fmod(_view_offset.x, grid_step); x < viewport.x + viewport.z; x += grid_step)
            renderer.DrawLine({x, viewport.y}, {x, viewport.y + viewport.w}, 1.0f, grid);
        for (f32 y = viewport.y + std::fmod(_view_offset.y, grid_step); y < viewport.y + viewport.w; y += grid_step)
            renderer.DrawLine({viewport.x, y}, {viewport.x + viewport.z, y}, 1.0f, grid);
        const auto snapshot = _model.Snapshot();
        if (snapshot && _model.Error().empty())
        {
            for (u32 i = 0u; i < _model.Edges().size(); ++i)
            {
                const auto &edge = _model.Edges()[i];
                if (!edge._visible)
                    continue;
                Vector2f a, b, c, d;
                EdgePoints(edge, a, b, c, d);
                a = GraphToScreen(a); b = GraphToScreen(b); c = GraphToScreen(c); d = GraphToScreen(d);
                const f32 left = std::min({a.x, b.x, c.x, d.x}), top = std::min({a.y, b.y, c.y, d.y});
                const f32 right = std::max({a.x, b.x, c.x, d.x}), bottom = std::max({a.y, b.y, c.y, d.y});
                if (!Intersects({left - 6.0f, top - 6.0f, right - left + 12.0f, bottom - top + 12.0f}, viewport))
                    continue;
                const auto &dependency = snapshot->_dependencies[edge._snapshot_index];
                const bool selected = _selection._dependency_index == edge._snapshot_index ||
                    (_selection._dependency_index == ~0u && _selection._resource_handle.IsValid() && _selection._resource_handle == dependency._handle);
                Color color = selected || i == _hover_edge ? colors._accent : colors._text_disabled;
                if (!edge._matches && !selected && i != _hover_edge)
                    color.a *= 0.25f;
                renderer.DrawBezier(a, b, c, d, selected || i == _hover_edge ? 3.0f : 1.5f, color, 0.05f, 24u);
                const auto arrow = Bezier(a, b, c, d, 0.88f);
                const auto before = Bezier(a, b, c, d, 0.85f);
                const auto direction = arrow - before;
                const f32 length = std::sqrt(direction.x * direction.x + direction.y * direction.y);
                if (length > 0.01f)
                {
                    const auto unit = direction / length;
                    const Vector2f normal(-unit.y, unit.x);
                    renderer.DrawLine(arrow, arrow - unit * 8.0f + normal * 4.0f, 1.5f, color, 0.06f);
                    renderer.DrawLine(arrow, arrow - unit * 8.0f - normal * 4.0f, 1.5f, color, 0.06f);
                }
                if (_zoom >= 0.65f || selected || i == _hover_edge)
                {
                    const auto &producer = snapshot->_passes[_model.Nodes()[edge._producer_node]._snapshot_index];
                    const String name = edge._producer_access_index < producer._accesses.size() ?
                        producer._accesses[edge._producer_access_index]._resource_name : String();
                    const auto middle = Bezier(a, b, c, d, 0.5f);
                    const Vector4f label_rect(middle.x - 106.0f, middle.y - 20.0f, 212.0f, 18.0f);
                    renderer.DrawQuad(label_rect, Brush(colors._surface_pressed), Vector4f(3.0f), 0.07f);
                    DrawTextClipped(renderer, std::format("R{}v{} {}{} | {}", dependency._handle._id, dependency._handle._version,
                        Usage(static_cast<u32>(dependency._access._usage)), dependency._is_ordering_only ? " [order]" : "", name),
                        {label_rect.x + 3.0f, label_rect.y + 1.0f, label_rect.z - 6.0f, label_rect.w - 2.0f},
                        10.0f, color, UI::EUIFontRole::kMonospace);
                }
                ++_painted_edges;
            }
            for (u32 i = 0u; i < _model.Nodes().size(); ++i)
            {
                const auto &node = _model.Nodes()[i];
                if (!node._visible)
                    continue;
                const auto rect = NodeRect(node);
                if (!Intersects(rect, viewport))
                    continue;
                const auto &pass = snapshot->_passes[node._snapshot_index];
                const bool selected = pass._record_index == _selection._pass_record_index;
                const Color background = selected || i == _hover_node ? colors._surface_hovered : colors._surface;
                renderer.DrawQuad(rect, Brush(background), Vector4f(6.0f * _zoom), 0.10f);
                renderer.DrawBorder(rect, Matrix4x4f::Identity(), Vector4f(selected ? 2.0f : 1.0f), Vector4f(6.0f * _zoom),
                    selected ? colors._accent : colors._border, 0.11f);
                Color text = node._matches || selected || i == _hover_node ? colors._text_primary : colors._text_disabled;
                // Type is encoded in both text and a stable dash count; color always follows the current theme.
                for (u32 dash = 0u; dash <= std::min(4u, static_cast<u32>(pass._type)); ++dash)
                    renderer.DrawLine({rect.x + (8.0f + dash * 7.0f) * _zoom, rect.y + 7.0f * _zoom},
                        {rect.x + (12.0f + dash * 7.0f) * _zoom, rect.y + 7.0f * _zoom}, 2.0f, text, 0.13f);
                if (_zoom >= 0.4f)
                {
                    const f32 padding = 8.0f * _zoom;
                    DrawTextClipped(renderer, pass._name, {rect.x + padding, rect.y + 13.0f * _zoom, rect.z - padding * 2.0f, 22.0f * _zoom},
                        12.0f * _zoom, text, UI::EUIFontRole::kEmphasis);
                    DrawTextClipped(renderer, std::format("{}  #{} / {}{}", PassType(pass._type), pass._record_index, pass._sorted_index,
                        pass._is_debugger_internal ? " [internal]" : ""),
                        {rect.x + padding, rect.y + 35.0f * _zoom, rect.z - padding * 2.0f, 18.0f * _zoom}, 10.5f * _zoom, text, UI::EUIFontRole::kMonospace);
                    DrawTextClipped(renderer, std::format("In {}  Out {} | Imported {}  Final {}", node._input_count, node._output_count,
                        node._imported_input_count, node._final_output_count),
                        {rect.x + padding, rect.y + 55.0f * _zoom, rect.z - padding * 2.0f, 18.0f * _zoom}, 10.0f * _zoom, text, UI::EUIFontRole::kMonospace);
                    f32 access_y = 75.0f;
                    u32 summary_count = 0u;
                    for (const auto &access : pass._accesses)
                    {
                        if (summary_count == 3u || access_y + 16.0f > node._height)
                            break;
                        DrawTextClipped(renderer, std::format("{} {} R{}v{}", access._is_output ? "Out" : "In", access._resource_name,
                            access._handle._id, access._handle._version),
                            {rect.x + padding, rect.y + access_y * _zoom, rect.z - padding * 2.0f, 16.0f * _zoom},
                            10.0f * _zoom, text, UI::EUIFontRole::kMonospace);
                        access_y += 16.0f;
                        ++summary_count;
                    }
                }
                ++_painted_nodes;
            }
            Vector4f mini_rect;
            Vector2f mini_origin;
            f32 mini_scale;
            if (MiniMapGeometry(mini_rect, mini_origin, mini_scale))
            {
                renderer.DrawQuad(mini_rect, Brush(colors._surface), Vector4f(5.0f), 0.30f);
                renderer.DrawBox(mini_rect.xy, mini_rect.zw, 1.0f, colors._border, 0.31f);
                renderer.PushScissor(mini_rect);
                for (const auto &node : _model.Nodes())
                    if (node._visible)
                        renderer.DrawQuad({mini_origin.x + node._x * mini_scale, mini_origin.y + node._y * mini_scale,
                            std::max(1.0f, node._width * mini_scale), std::max(1.0f, node._height * mini_scale)},
                            Brush(node._pass_record_index == _selection._pass_record_index ? colors._accent : colors._text_disabled), 0.32f);
                const auto view_min = ScreenToGraph(viewport.xy);
                renderer.DrawBox(mini_origin + view_min * mini_scale, viewport.zw * (mini_scale / _zoom), 1.0f, colors._accent, 0.33f);
                renderer.PopScissor();
            }
        }
        else
        {
            const String message = !snapshot ? _empty_message : "Invalid DAG: " + _model.Error();
            DrawTextClipped(renderer, message, {viewport.x + 12.0f, viewport.y + 12.0f, viewport.z - 24.0f, 36.0f},
                12.0f, colors._text_primary, UI::EUIFontRole::kBody);
        }
        renderer.PopScissor();
        const Vector4f detail_rect(full_rect.x, viewport.y + viewport.w, full_rect.z, std::min(kDetailHeight, full_rect.w));
        renderer.DrawQuad(detail_rect, Brush(colors._surface), 0.4f);
        renderer.DrawLine(detail_rect.xy, {detail_rect.x + detail_rect.z, detail_rect.y}, 1.0f, colors._border, 0.41f);
        String details;
        if (_hover_edge != ~0u)
            details = DependencyDetails(_model.Edges()[_hover_edge]._snapshot_index);
        else if (_hover_node != ~0u)
            details = NodeDetails(_hover_node);
        else if (_selection._dependency_index != ~0u)
            details = DependencyDetails(_selection._dependency_index);
        else
            for (u32 i = 0u; i < _model.Nodes().size(); ++i)
                if (_model.Nodes()[i]._pass_record_index == _selection._pass_record_index)
                {
                    details = NodeDetails(i);
                    break;
                }
        if (details.empty())
            details = std::format("{} nodes | {} dependencies | {} | Zoom {:.0f}%\n"
                "Wheel: zoom | Drag background / right button: pan | F: fit | MiniMap: navigate\n"
                "Filters dim nonmatches; upstream / downstream context is retained",
                _model.Nodes().size(), _model.Edges().size(), snapshot ? snapshot->_execution_status : "No graph", _zoom * 100.0f);
        DrawTextClipped(renderer, details, {detail_rect.x + 8.0f, detail_rect.y + 7.0f, detail_rect.z - 16.0f, detail_rect.w - 51.0f},
            11.5f, colors._text_primary, UI::EUIFontRole::kMonospace);
        _status->Render(renderer);
        renderer.PopScissor();
        _last_paint_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
}
