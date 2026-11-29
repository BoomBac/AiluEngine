#pragma once

#include "Render/RenderGraph/RenderGraphSnapshot.h"

namespace Ailu::Editor
{
    struct RenderGraphCanvasNode
    {
        u32 _snapshot_index = 0u;
        u32 _pass_record_index = 0u;
        u32 _sorted_index = 0u;
        u32 _layer = 0u;
        u32 _row = 0u;
        f32 _x = 0.0f, _y = 0.0f, _width = 240.0f, _height = 108.0f;
        u32 _input_count = 0u, _output_count = 0u;
        u32 _imported_input_count = 0u, _final_output_count = 0u;
        bool _visible = true;
        bool _matches = true;
    };

    struct RenderGraphCanvasEdge
    {
        u32 _snapshot_index = 0u;
        u32 _producer_node = 0u, _consumer_node = 0u;
        u32 _producer_access_index = ~0u, _consumer_access_index = ~0u;
        f32 _start_x = 0.0f, _start_y = 0.0f, _end_x = 0.0f, _end_y = 0.0f;
        f32 _parallel_offset = 0.0f;
        bool _visible = true;
        bool _matches = true;
    };

    // Main-thread-only, window-owned presentation data. Keeps the immutable DTO alive; never resolves runtime resources.
    class RenderGraphCanvasModel
    {
    public:
        bool SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot);
        void SetFilter(const String &pass_query, const String &resource_query, u32 type_mask = ~0u, bool show_internal = false);
        Ref<const Render::RDG::RenderGraphDebugSnapshot> Snapshot() const { return _snapshot; }
        const Vector<RenderGraphCanvasNode> &Nodes() const { return _nodes; }
        const Vector<RenderGraphCanvasEdge> &Edges() const { return _edges; }
        const String &Error() const { return _error; }
        f32 BoundsWidth() const { return _bounds_width; }
        f32 BoundsHeight() const { return _bounds_height; }
        u64 Revision() const { return _revision; }

    private:
        bool Build();
        bool Fail(const String &error);
        void ApplyFilter();
        Ref<const Render::RDG::RenderGraphDebugSnapshot> _snapshot;
        Vector<RenderGraphCanvasNode> _nodes;
        Vector<RenderGraphCanvasEdge> _edges;
        String _error, _pass_query, _resource_query;
        u32 _type_mask = ~0u;
        bool _show_internal = false;
        f32 _bounds_width = 0.0f, _bounds_height = 0.0f;
        u64 _revision = 0u;
    };
}
