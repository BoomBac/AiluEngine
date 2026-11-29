#pragma once

#include "UI/UIElement.h"
#include "Widgets/GraphicsAnalyzerModel.h"
#include "Widgets/RenderGraphCanvasModel.h"
#include <functional>

namespace Ailu::UI { class Text; }

namespace Ailu::Editor
{
    // Read-only, main-thread presentation of immutable capture values. No GraphDocument or live RG resources are retained.
    class RenderGraphCanvas final : public UI::UIElement
    {
    public:
        RenderGraphCanvas();
        void SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot);
        void SetSelection(const FrameAnalysisSelection &selection);
        void SetFilter(const String &pass_query, const String &resource_query, u32 type_mask = ~0u, bool show_internal = false);
        void SetEmptyMessage(const String &message);
        void SetPassSelectionCallback(std::function<void(u32)> callback) { _on_pass_selected = std::move(callback); }
        void SetDependencySelectionCallback(std::function<void(u32)> callback) { _on_dependency_selected = std::move(callback); }
        void Fit();
        void SetView(Vector2f offset, f32 zoom);
        Vector2f ViewOffset() const { return _view_offset; }
        f32 Zoom() const { return _zoom; }
        const RenderGraphCanvasModel &Model() const { return _model; }
        f64 LastPaintMilliseconds() const { return _last_paint_ms; }
        u32 PaintedNodes() const { return _painted_nodes; }
        u32 PaintedEdges() const { return _painted_edges; }
        Vector2f GraphToScreen(Vector2f point) const;
        Vector2f ScreenToGraph(Vector2f point) const;
        Vector2f MeasureDesiredSize() override;
        void Update(f32 dt) override;
        void MeasureAndArrange(f32 dt) override;

    protected:
        void RenderImpl(UI::UIRenderer &renderer) override;

    private:
        Vector4f Viewport() const;
        Vector4f MiniMapRect() const;
        Vector4f NodeRect(const RenderGraphCanvasNode &node) const;
        bool MiniMapGeometry(Vector4f &rect, Vector2f &origin, f32 &scale) const;
        void NavigateMiniMap(Vector2f point);
        u32 HitNode(Vector2f point) const;
        u32 HitEdge(Vector2f point) const;
        void UpdateHover(Vector2f point);
        void EndInteraction();
        void RefreshStatus();
        String DependencyDetails(u32 index) const;
        String NodeDetails(u32 index) const;

        RenderGraphCanvasModel _model;
        FrameAnalysisSelection _selection;
        std::function<void(u32)> _on_pass_selected;
        std::function<void(u32)> _on_dependency_selected;
        Vector2f _view_offset = Vector2f::kZero;
        Vector2f _drag_mouse = Vector2f::kZero;
        Vector2f _drag_offset = Vector2f::kZero;
        f32 _zoom = 1.0f;
        bool _pending_fit = true;
        bool _panning = false;
        bool _minimap_drag = false;
        u32 _hover_node = ~0u;
        u32 _hover_edge = ~0u;
        f64 _last_paint_ms = 0.0;
        u32 _painted_nodes = 0u;
        u32 _painted_edges = 0u;
        UI::Text *_status = nullptr;
        String _empty_message = "Capture a frame and select a View / Graph execution to inspect dependencies";
    };
}
