#include "Widgets/RenderGraphCanvasModel.h"
#include <algorithm>
#include <cctype>
#include <queue>
#include <unordered_map>
#include <unordered_set>

namespace Ailu::Editor
{
    using namespace Render::RDG;

    namespace
    {
        String Lowercase(String value)
        {
            for (auto &character : value)
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            return value;
        }

        bool Contains(const String &value, const String &query) { return query.empty() || Lowercase(value).find(query) != String::npos; }
        u64 HandleKey(RGHandle handle) { return (static_cast<u64>(handle._id) << 32u) | handle._version; }

        bool SameAccess(const RenderGraphAccessSnapshot &left, const RenderGraphAccessSnapshot &right)
        {
            return left._usage == right._usage && left._load == right._load && left._store == right._store &&
                left._mip_level == right._mip_level && left._mip_count == right._mip_count && left._array_slice == right._array_slice &&
                left._array_slice_count == right._array_slice_count && left._all_sub_resources == right._all_sub_resources;
        }

        struct ConsumerAccessKey
        {
            u32 _node_index;
            RGHandle _handle;
            RenderGraphAccessSnapshot _access;
            bool operator==(const ConsumerAccessKey &other) const
            {
                return _node_index == other._node_index && _handle == other._handle && SameAccess(_access, other._access);
            }
        };

        struct ConsumerAccessHash
        {
            size_t operator()(const ConsumerAccessKey &key) const
            {
                size_t hash = 0u;
                const auto append = [&hash](u32 value) { hash ^= std::hash<u32>{}(value) + 0x9e3779b9u + (hash << 6u) + (hash >> 2u); };
                append(key._node_index);
                append(key._handle._id);
                append(key._handle._version);
                append(static_cast<u32>(key._access._usage));
                append(static_cast<u32>(key._access._load));
                append(static_cast<u32>(key._access._store));
                append(key._access._mip_level);
                append(key._access._mip_count);
                append(key._access._array_slice);
                append(key._access._array_slice_count);
                append(key._access._all_sub_resources);
                return hash;
            }
        };

        struct ConsumerAccessOccurrences
        {
            Vector<u32> _indices;
            size_t _next = 0u;
        };
    }

    bool RenderGraphCanvasModel::SetSnapshot(Ref<const RenderGraphDebugSnapshot> snapshot)
    {
        if (_snapshot == snapshot)
            return _error.empty();
        _snapshot = std::move(snapshot);
        ++_revision;
        _nodes.clear();
        _edges.clear();
        _error.clear();
        _bounds_width = _bounds_height = 0.0f;
        if (!_snapshot)
            return true;
        if (!Build())
            return false;
        ApplyFilter();
        return true;
    }

    bool RenderGraphCanvasModel::Fail(const String &error)
    {
        _error = error;
        _nodes.clear();
        _edges.clear();
        _bounds_width = _bounds_height = 0.0f;
        return false;
    }

    bool RenderGraphCanvasModel::Build()
    {
        const auto &passes = _snapshot->_passes;
        std::unordered_map<u32, u32> record_to_node;
        std::unordered_map<u64, u32> output_producers;
        std::unordered_set<u32> sorted_indices;
        std::unordered_set<u64> consumed_handles;
        _nodes.reserve(passes.size());
        for (u32 index = 0u; index < passes.size(); ++index)
        {
            const auto &pass = passes[index];
            if (pass._record_index == ~0u || !record_to_node.emplace(pass._record_index, index).second)
                return Fail("Invalid or duplicate pass record identity");
            if (pass._sorted_index == ~0u || !sorted_indices.insert(pass._sorted_index).second)
                return Fail("Invalid or duplicate compiled pass order");
            RenderGraphCanvasNode node;
            node._snapshot_index = index;
            node._pass_record_index = pass._record_index;
            node._sorted_index = pass._sorted_index;
            std::unordered_set<u64> access_slots;
            for (const auto &access : pass._accesses)
            {
                const u64 slot = (static_cast<u64>(access._is_output) << 32u) | access._access_index;
                if (!access._handle.IsValid() || !access_slots.insert(slot).second)
                    return Fail("Invalid resource handle or duplicate pass access slot");
                if (access._is_output)
                {
                    const auto [producer, inserted] = output_producers.emplace(HandleKey(access._handle), index);
                    if (!inserted && producer->second != index)
                        return Fail("Resource version has multiple producer passes");
                    ++node._output_count;
                }
                else
                {
                    ++node._input_count;
                    if (access._is_imported && !access._has_producer)
                        ++node._imported_input_count;
                }
            }
            node._height += 16.0f * static_cast<f32>(std::min(3u, std::max(node._input_count, node._output_count)));
            _nodes.push_back(node);
        }

        Vector<Vector<u32>> successors(passes.size());
        Vector<u32> indegrees(passes.size(), 0u);
        std::unordered_map<u64, Vector<u32>> parallel_edges;
        std::unordered_map<ConsumerAccessKey, ConsumerAccessOccurrences, ConsumerAccessHash> consumer_accesses;
        for (u32 node_index = 0u; node_index < passes.size(); ++node_index)
            for (u32 access_index = 0u; access_index < passes[node_index]._accesses.size(); ++access_index)
            {
                const auto &access = passes[node_index]._accesses[access_index];
                if (!access._is_output)
                    consumer_accesses[{node_index, access._handle, access._access}]._indices.push_back(access_index);
            }
        _edges.reserve(_snapshot->_dependencies.size());
        for (u32 index = 0u; index < _snapshot->_dependencies.size(); ++index)
        {
            const auto &dependency = _snapshot->_dependencies[index];
            const auto producer = record_to_node.find(dependency._producer_record_index);
            const auto consumer = record_to_node.find(dependency._consumer_record_index);
            if (producer == record_to_node.end() || consumer == record_to_node.end() || !dependency._handle.IsValid())
                return Fail("Dependency endpoint or resource identity is missing");
            RenderGraphCanvasEdge edge;
            edge._snapshot_index = index;
            edge._producer_node = producer->second;
            edge._consumer_node = consumer->second;
            const auto &outputs = passes[edge._producer_node]._accesses;
            for (u32 access_index = 0u; access_index < outputs.size(); ++access_index)
                if (outputs[access_index]._is_output && outputs[access_index]._handle == dependency._handle)
                {
                    edge._producer_access_index = access_index;
                    break;
                }
            if (edge._producer_access_index == ~0u)
                return Fail("Dependency resource version is absent from producer outputs");
            if (dependency._is_ordering_only)
            {
                bool has_later_output = false;
                bool has_input = false;
                for (const auto &access : passes[edge._consumer_node]._accesses)
                {
                    has_later_output |= access._is_output && access._handle._id == dependency._handle._id &&
                        access._handle._version > dependency._handle._version;
                    has_input |= !access._is_output && access._handle == dependency._handle;
                }
                // WriteAfter names the previous version but declares only a newer output, never a synthetic GPU read.
                if (!has_later_output || has_input)
                    return Fail("Ordering dependency must have a later output version and no GPU input read");
                edge._consumer_access_index = ~0u;
            }
            else
            {
                // Compile emits each consumer's matching input records in declaration order, including repeated identical reads.
                const auto found = consumer_accesses.find({edge._consumer_node, dependency._handle, dependency._access});
                if (found == consumer_accesses.end() || found->second._next >= found->second._indices.size())
                    return Fail("Dependency resource access does not match an unused consumer input");
                auto &occurrences = found->second;
                edge._consumer_access_index = occurrences._indices[occurrences._next++];
            }
            consumed_handles.insert(HandleKey(dependency._handle));
            successors[edge._producer_node].push_back(edge._consumer_node);
            ++indegrees[edge._consumer_node];
            const u64 pair_key = (static_cast<u64>(edge._producer_node) << 32u) | edge._consumer_node;
            parallel_edges[pair_key].push_back(index);
            _edges.push_back(edge);
        }

        const auto later_order = [this](u32 left, u32 right) { return _nodes[left]._sorted_index > _nodes[right]._sorted_index; };
        std::priority_queue<u32, Vector<u32>, decltype(later_order)> ready(later_order);
        for (u32 index = 0u; index < indegrees.size(); ++index)
            if (indegrees[index] == 0u)
                ready.push(index);
        u32 visited_count = 0u;
        Vector<Vector<u32>> layers;
        while (!ready.empty())
        {
            const u32 current = ready.top();
            ready.pop();
            ++visited_count;
            const u32 layer = _nodes[current]._layer;
            if (layers.size() <= layer)
                layers.resize(static_cast<size_t>(layer) + 1u);
            layers[layer].push_back(current);
            for (u32 successor : successors[current])
            {
                _nodes[successor]._layer = std::max(_nodes[successor]._layer, layer + 1u);
                if (--indegrees[successor] == 0u)
                    ready.push(successor);
            }
        }
        if (visited_count != passes.size())
            return Fail("RenderGraph dependency cycle detected");
        for (const auto &edge : _edges)
            if (_nodes[edge._producer_node]._sorted_index >= _nodes[edge._consumer_node]._sorted_index)
                return Fail("Dependency contradicts compiled pass order");

        for (u32 layer = 0u; layer < layers.size(); ++layer)
        {
            auto &members = layers[layer];
            std::sort(members.begin(), members.end(), [this](u32 left, u32 right) { return _nodes[left]._sorted_index < _nodes[right]._sorted_index; });
            f32 next_y = 24.0f;
            for (u32 row = 0u; row < members.size(); ++row)
            {
                auto &node = _nodes[members[row]];
                node._row = row;
                node._x = 24.0f + 360.0f * static_cast<f32>(layer);
                node._y = next_y;
                next_y += node._height + 40.0f;
                _bounds_width = std::max(_bounds_width, node._x + node._width + 24.0f);
                _bounds_height = std::max(_bounds_height, next_y - 16.0f);
                for (const auto &access : passes[node._snapshot_index]._accesses)
                    if (access._is_output && !consumed_handles.contains(HandleKey(access._handle)))
                        ++node._final_output_count;
            }
        }
        for (const auto &[pair_key, members] : parallel_edges)
            for (u32 parallel_index = 0u; parallel_index < members.size(); ++parallel_index)
            {
                auto &edge = _edges[members[parallel_index]];
                const auto &producer = _nodes[edge._producer_node];
                const auto &consumer = _nodes[edge._consumer_node];
                const f32 endpoint_span = std::max(0.0f, std::min(producer._height, consumer._height) - 20.0f);
                const f32 spacing = members.size() > 1u ? std::min(10.0f, endpoint_span / static_cast<f32>(members.size() - 1u)) : 0.0f;
                edge._parallel_offset = (static_cast<f32>(parallel_index) - 0.5f * static_cast<f32>(members.size() - 1u)) * spacing;
                edge._start_x = producer._x + producer._width;
                edge._start_y = producer._y + producer._height * 0.5f + edge._parallel_offset;
                edge._end_x = consumer._x;
                edge._end_y = consumer._y + consumer._height * 0.5f + edge._parallel_offset;
            }
        return true;
    }

    void RenderGraphCanvasModel::SetFilter(const String &pass_query, const String &resource_query, u32 type_mask, bool show_internal)
    {
        const String lowered_pass = Lowercase(pass_query), lowered_resource = Lowercase(resource_query);
        if (_pass_query == lowered_pass && _resource_query == lowered_resource && _type_mask == type_mask && _show_internal == show_internal)
            return;
        _pass_query = lowered_pass;
        _resource_query = lowered_resource;
        _type_mask = type_mask;
        _show_internal = show_internal;
        ++_revision;
        ApplyFilter();
    }

    void RenderGraphCanvasModel::ApplyFilter()
    {
        if (!_snapshot)
            return;
        for (auto &node : _nodes)
        {
            const auto &pass = _snapshot->_passes[node._snapshot_index];
            node._visible = _show_internal || !pass._is_debugger_internal;
            bool resource_matches = _resource_query.empty();
            for (const auto &access : pass._accesses)
                resource_matches |= Contains(access._resource_name, _resource_query);
            const u32 pass_type = static_cast<u32>(pass._type);
            node._matches = node._visible && pass_type < 32u && (_type_mask & (1u << pass_type)) &&
                Contains(pass._name, _pass_query) && resource_matches;
        }
        for (auto &edge : _edges)
        {
            const auto &producer = _nodes[edge._producer_node];
            const auto &consumer = _nodes[edge._consumer_node];
            const auto &access = _snapshot->_passes[producer._snapshot_index]._accesses[edge._producer_access_index];
            edge._visible = producer._visible && consumer._visible;
            edge._matches = edge._visible && (producer._matches || consumer._matches) && Contains(access._resource_name, _resource_query);
        }
    }
}
