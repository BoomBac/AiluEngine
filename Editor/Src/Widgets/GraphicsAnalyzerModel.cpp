#include "Widgets/GraphicsAnalyzerModel.h"
#include <algorithm>

namespace Ailu::Editor
{
    using namespace Render::FrameDebugger;
    using namespace Render::RDG;

    const Vector<Ref<const RenderGraphDebugSnapshot>> &GraphicsAnalyzerModel::Graphs() const
    {
        if (_source == EFrameAnalysisSource::kLive)
            return _live_graphs;
        return _capture ? _capture->Graphs() : _no_graphs;
    }

    void GraphicsAnalyzerModel::ResetGraphSelection()
    {
        _selection = {};
        if (_source == EFrameAnalysisSource::kCaptured && _capture)
        {
            _selection._capture_revision = _capture->Statistics()._capture_revision;
            _selection._frame_index = _capture->FrameIndex();
        }
        if (_graph)
        {
            _selection._frame_index = _graph->_frame_index;
            _selection._view_id = _graph->_view_id;
            _selection._graph_execution_id = _graph->_execution_id;
        }
        ++_revision;
    }

    void GraphicsAnalyzerModel::SetCapture(Ref<const FrameCapture> capture)
    {
        if (_capture == capture)
            return;
        _capture = std::move(capture);
        if (_source != EFrameAnalysisSource::kCaptured)
            return;
        _graph = _capture && !_capture->Graphs().empty() ? _capture->Graphs().front() : nullptr;
        ResetGraphSelection();
    }

    void GraphicsAnalyzerModel::SetSource(EFrameAnalysisSource source)
    {
        if (_source == source)
            return;
        _source = source;
        _graph = Graphs().empty() ? nullptr : Graphs().front();
        ResetGraphSelection();
    }

    bool GraphicsAnalyzerModel::SelectGraph(u64 execution_id)
    {
        if (execution_id == 0u && _source == EFrameAnalysisSource::kCaptured)
        {
            _graph.reset();
            ResetGraphSelection();
            return true;
        }
        const auto &graphs = Graphs();
        const auto found = std::find_if(graphs.begin(), graphs.end(), [execution_id](const auto &graph)
        {
            return graph->_execution_id == execution_id;
        });
        if (found == graphs.end())
            return false;
        if (_graph != *found)
        {
            _graph = *found;
            ResetGraphSelection();
        }
        return true;
    }

    void GraphicsAnalyzerModel::SetLiveSnapshots(Vector<RenderGraphDebugSnapshot> snapshots)
    {
        std::sort(snapshots.begin(), snapshots.end(), [](const auto &left, const auto &right)
        {
            return left._view_id != right._view_id ? left._view_id < right._view_id : left._execution_id < right._execution_id;
        });
        bool changed = snapshots.size() != _live_graphs.size();
        for (u32 index = 0u; !changed && index < snapshots.size(); ++index)
            changed = snapshots[index]._execution_id != _live_graphs[index]->_execution_id;
        if (!changed)
            return;
        const auto previous = _selection;
        const auto previous_graph = _graph;
        _live_graphs.clear();
        for (auto &snapshot : snapshots)
            _live_graphs.push_back(MakeRef<const RenderGraphDebugSnapshot>(std::move(snapshot)));
        if (_source != EFrameAnalysisSource::kLive)
            return;
        const auto same_view = std::find_if(_live_graphs.begin(), _live_graphs.end(), [&previous](const auto &graph)
        {
            return graph->_view_id == previous._view_id;
        });
        _graph = same_view != _live_graphs.end() ? *same_view : _live_graphs.empty() ? nullptr : _live_graphs.front();
        ResetGraphSelection();
        // Live observation follows a declaration/access slot and receives the new execution's identity and handle.
        // A completed capture is never rebound this way, and a vanished slot clears selection.
        if (_graph && previous_graph && _graph->_view_id == previous._view_id && _graph->_scene_identity == previous_graph->_scene_identity)
        {
            if (previous._access_index != ~0u)
            {
                if (SelectAccess(previous._pass_record_index, previous._access_index, previous._is_output))
                    SelectSubresource(previous._mip_level, previous._array_slice);
            }
            else
            {
                if (previous._pass_record_index != ~0u)
                    SelectPass(previous._pass_record_index);
                if (previous._resource_handle.IsValid())
                {
                    const auto old_resource = std::find_if(previous_graph->_resources.begin(), previous_graph->_resources.end(),
                        [&previous](const auto &resource) { return resource._handle._id == previous._resource_handle._id; });
                    if (old_resource == previous_graph->_resources.end())
                        return;
                    // Graph-local IDs may be recycled on recompilation. Follow a unique role/name and type in this same scene/View,
                    // and always receive the new graph's latest version; never reinterpret the old ID as current storage.
                    const RenderGraphResourceSnapshot *replacement = nullptr;
                    for (const auto &resource : _graph->_resources)
                        if (resource._name == old_resource->_name && resource._is_texture == old_resource->_is_texture)
                        {
                            if (replacement != nullptr)
                                return;
                            replacement = &resource;
                        }
                    if (replacement)
                        SelectResource(replacement->_handle, false);
                }
            }
        }
    }

    const FrameEvent *GraphicsAnalyzerModel::Event(u32 event_id) const
    {
        if (!_capture)
            return nullptr;
        const auto &events = _capture->Events();
        const auto found = std::find_if(events.begin(), events.end(), [event_id](const auto &event) { return event._event_id == event_id; });
        return found != events.end() ? &*found : nullptr;
    }

    const RenderGraphPassSnapshot *GraphicsAnalyzerModel::Pass(u32 record_index) const
    {
        if (!_graph)
            return nullptr;
        const auto found = std::find_if(_graph->_passes.begin(), _graph->_passes.end(), [record_index](const auto &pass)
        {
            return pass._record_index == record_index;
        });
        return found != _graph->_passes.end() ? &*found : nullptr;
    }

    bool GraphicsAnalyzerModel::SelectEvent(u32 event_id)
    {
        if (_source != EFrameAnalysisSource::kCaptured)
            return false;
        const auto *event = Event(event_id);
        if (!event)
            return false;
        const auto *ancestor = event;
        bool mapped_pass = false;
        for (u32 depth = 0u; ancestor && depth <= _capture->Events().size(); ++depth)
        {
            if (ancestor->_type == EFrameEventType::kRenderGraphPass && ancestor->_payload_index < _capture->RGPasses().size())
            {
                const auto &pass = _capture->RGPasses()[ancestor->_payload_index];
                const auto graph = std::find_if(_capture->Graphs().begin(), _capture->Graphs().end(), [&pass](const auto &entry)
                {
                    return entry->_execution_id == pass._graph_execution_id && entry->_view_id == pass._view_id;
                });
                if (graph == _capture->Graphs().end())
                    return false;
                _graph = *graph;
                ResetGraphSelection();
                _selection._pass_record_index = pass._pass_record_index;
                mapped_pass = true;
                break;
            }
            ancestor = Event(ancestor->_parent_event_id);
        }
        if (!mapped_pass)
        {
            _graph.reset();
            ResetGraphSelection();
        }
        _selection._event_id = event_id;
        ++_revision;
        return true;
    }

    void GraphicsAnalyzerModel::ResolvePassEvent()
    {
        _selection._event_id = ~0u;
        if (_source != EFrameAnalysisSource::kCaptured || !_capture)
            return;
        for (const auto &event : _capture->Events())
            if (event._type == EFrameEventType::kRenderGraphPass && event._payload_index < _capture->RGPasses().size())
            {
                const auto &pass = _capture->RGPasses()[event._payload_index];
                if (pass._view_id == _selection._view_id && pass._graph_execution_id == _selection._graph_execution_id &&
                    pass._pass_record_index == _selection._pass_record_index)
                {
                    _selection._event_id = event._event_id;
                    return;
                }
            }
    }

    bool GraphicsAnalyzerModel::SelectPass(u32 record_index)
    {
        if (!Pass(record_index))
            return false;
        ResetGraphSelection();
        _selection._pass_record_index = record_index;
        ResolvePassEvent();
        return true;
    }

    bool GraphicsAnalyzerModel::SelectAccess(u32 pass_record_index, u32 access_index, bool is_output)
    {
        const auto *pass = Pass(pass_record_index);
        if (!pass)
            return false;
        const auto found = std::find_if(pass->_accesses.begin(), pass->_accesses.end(), [access_index, is_output](const auto &access)
        {
            return access._access_index == access_index && access._is_output == is_output;
        });
        if (found == pass->_accesses.end())
            return false;
        SelectPass(pass_record_index);
        _selection._resource_handle = found->_handle;
        _selection._access_index = access_index;
        _selection._is_output = is_output;
        _selection._mip_level = found->_access._mip_level;
        _selection._array_slice = found->_access._array_slice;
        return true;
    }

    bool GraphicsAnalyzerModel::SelectResource(RGHandle handle, bool locate_access)
    {
        if (!_graph || !handle.IsValid())
            return false;
        if (!locate_access)
        {
            const auto resource = std::find_if(_graph->_resources.begin(), _graph->_resources.end(), [handle](const auto &entry)
            {
                return entry._handle._id == handle._id && entry._handle._version >= handle._version;
            });
            if (resource == _graph->_resources.end()) return false;
            _selection._resource_handle = handle;
            _selection._access_index = _selection._dependency_index = ~0u;
            _selection._mip_level = _selection._array_slice = 0u;
            ++_revision;
            return true;
        }
        for (const auto &pass : _graph->_passes)
            for (const auto &access : pass._accesses)
                if (access._handle == handle)
                    return SelectAccess(pass._record_index, access._access_index, access._is_output);
        return false;
    }

    bool GraphicsAnalyzerModel::SelectDependency(u32 dependency_index)
    {
        if (!_graph || dependency_index >= _graph->_dependencies.size())
            return false;
        const auto &dependency = _graph->_dependencies[dependency_index];
        const auto same_access = [](const auto &left, const auto &right)
        {
            return left._usage == right._usage && left._load == right._load && left._store == right._store &&
                left._mip_level == right._mip_level && left._mip_count == right._mip_count && left._array_slice == right._array_slice &&
                left._array_slice_count == right._array_slice_count && left._all_sub_resources == right._all_sub_resources;
        };
        // Compile emits one edge per input record in access order, including identical repeated reads.
        u32 matching_ordinal = 0u;
        if (!dependency._is_ordering_only)
            for (u32 index = 0u; index < dependency_index; ++index)
            {
                const auto &previous = _graph->_dependencies[index];
                if (!previous._is_ordering_only && previous._producer_record_index == dependency._producer_record_index &&
                    previous._consumer_record_index == dependency._consumer_record_index && previous._handle == dependency._handle &&
                    same_access(previous._access, dependency._access))
                    ++matching_ordinal;
            }
        // Ordering-only WriteAfter has no consumer read. Navigate to the actual producer output instead of inventing an input.
        const auto *pass = Pass(dependency._is_ordering_only ? dependency._producer_record_index : dependency._consumer_record_index);
        if (!pass)
            return false;
        for (const auto &access : pass->_accesses)
        {
            if (access._handle != dependency._handle || access._is_output != dependency._is_ordering_only)
                continue;
            if (!dependency._is_ordering_only)
            {
                if (!same_access(access._access, dependency._access))
                    continue;
                if (matching_ordinal > 0u) { --matching_ordinal; continue; }
            }
            if (!SelectAccess(pass->_record_index, access._access_index, access._is_output))
                return false;
            _selection._dependency_index = dependency_index;
            return true;
        }
        return false;
    }

    void GraphicsAnalyzerModel::SelectSubresource(u32 mip_level, u32 array_slice)
    {
        if (!_graph || !_selection._resource_handle.IsValid())
            return;
        for (const auto &texture : _graph->_textures)
            if (texture._handle._id == _selection._resource_handle._id && texture._has_physical_desc)
            {
                _selection._mip_level = std::min(mip_level, std::max(1u, texture._physical_desc._mip_levels) - 1u);
                _selection._array_slice = std::min(array_slice, std::max(1u, texture._physical_desc._array_layers) - 1u);
                ++_revision;
                return;
            }
    }
}
