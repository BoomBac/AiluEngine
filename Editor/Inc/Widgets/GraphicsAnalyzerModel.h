#pragma once

#include "Render/FrameDebugger/FrameCapture.h"

namespace Ailu::Editor
{
    enum class EFrameAnalysisSource : u8 { kCaptured, kLive };

    struct FrameAnalysisSelection
    {
        u32 _capture_revision = 0u;
        u64 _frame_index = 0u;
        u64 _view_id = 0u;
        u64 _graph_execution_id = 0u;
        u32 _event_id = ~0u;
        u32 _pass_record_index = ~0u;
        u32 _dependency_index = ~0u;
        Render::RDG::RGHandle _resource_handle{};
        u32 _access_index = ~0u;
        bool _is_output = false;
        u32 _mip_level = 0u;
        u32 _array_slice = 0u;
    };

    // Window-owned, main-thread-only navigation over immutable values. Engine capture/preview lifetimes remain independent.
    class GraphicsAnalyzerModel
    {
    public:
        void SetCapture(Ref<const Render::FrameDebugger::FrameCapture> capture);
        void SetLiveSnapshots(Vector<Render::RDG::RenderGraphDebugSnapshot> snapshots);
        void SetSource(EFrameAnalysisSource source);
        bool SelectGraph(u64 execution_id);
        bool SelectEvent(u32 event_id);
        bool SelectPass(u32 record_index);
        bool SelectAccess(u32 pass_record_index, u32 access_index, bool is_output);
        bool SelectResource(Render::RDG::RGHandle handle, bool locate_access = true);
        bool SelectDependency(u32 dependency_index);
        void SelectSubresource(u32 mip_level, u32 array_slice);

        EFrameAnalysisSource Source() const { return _source; }
        const FrameAnalysisSelection &Selection() const { return _selection; }
        Ref<const Render::FrameDebugger::FrameCapture> Capture() const { return _capture; }
        Ref<const Render::RDG::RenderGraphDebugSnapshot> Graph() const { return _graph; }
        const Vector<Ref<const Render::RDG::RenderGraphDebugSnapshot>> &Graphs() const;
        const Render::FrameDebugger::FrameEvent *Event(u32 event_id) const;
        const Render::RDG::RenderGraphPassSnapshot *Pass(u32 record_index) const;
        u64 Revision() const { return _revision; }

    private:
        void ResetGraphSelection();
        void ResolvePassEvent();
        Ref<const Render::FrameDebugger::FrameCapture> _capture;
        Vector<Ref<const Render::RDG::RenderGraphDebugSnapshot>> _live_graphs;
        Vector<Ref<const Render::RDG::RenderGraphDebugSnapshot>> _no_graphs;
        Ref<const Render::RDG::RenderGraphDebugSnapshot> _graph;
        EFrameAnalysisSource _source = EFrameAnalysisSource::kCaptured;
        FrameAnalysisSelection _selection;
        u64 _revision = 0u;
    };
}
