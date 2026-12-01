#pragma once

#include "Render/RenderGraph/RenderGraphSnapshot.h"

namespace Ailu::Editor
{
    struct ResourceLifetimeAccess
    {
        u32 _pass_record_index = 0u, _sorted_index = 0u, _access_index = 0u;
        bool _is_output = false;
        Render::RDG::RGHandle _handle{};
        Render::RDG::RenderGraphAccessSnapshot _access;
    };

    struct ResourceLifetimeRow
    {
        u32 _resource_index = 0u;
        // Groups: transient / imported / exported. Exported transients remain part of logical demand.
        u32 _group = 0u;
        i32 _first_use = -1, _last_use = -1;
        u64 _size_bytes = 0u;
        bool _has_size = false, _counts_transient = false;
        Vector<ResourceLifetimeAccess> _accesses;
    };

    // Window-owned immutable values; intervals come from the compiler, never inferred from UI access markers.
    class ResourceLifetimeModel
    {
    public:
        void SetSnapshot(Ref<const Render::RDG::RenderGraphDebugSnapshot> snapshot);
        // type: all/texture/buffer; group bits: transient=1/imported=2/exported=4; sort: first/size/lifetime.
        void SetFilter(const String &query, u32 type = 0u, u32 group_mask = 7u, u32 sort = 0u, i32 live_pass = -1);
        Ref<const Render::RDG::RenderGraphDebugSnapshot> Snapshot() const { return _snapshot; }
        const Vector<ResourceLifetimeRow> &Rows() const { return _rows; }
        const Vector<u32> &VisibleRows() const { return _visible_rows; }
        const Vector<u64> &LiveBytes() const { return _live_bytes; }
        const Vector<u32> &LiveCounts() const { return _live_counts; }
        const Vector<u32> &LiveUnknownCounts() const { return _live_unknown_counts; }
        u64 TotalBytes() const { return _total_bytes; }
        u64 PeakBytes() const { return _peak_bytes; }
        u32 PeakPass() const { return _peak_pass; }
        u32 TransientCount() const { return _transient_count; }
        u32 UnknownSizeCount() const { return _unknown_size_count; }
        // 1 = Read, 2 = Write, 3 = explicit ReadWrite usage (not attachment Load policy).
        static u32 AccessMode(Render::EResourceUsage usage);

    private:
        void ApplyFilter();
        Ref<const Render::RDG::RenderGraphDebugSnapshot> _snapshot;
        Vector<ResourceLifetimeRow> _rows;
        Vector<u32> _visible_rows, _live_counts, _live_unknown_counts;
        Vector<u64> _live_bytes;
        String _query;
        u32 _type = 0u, _group_mask = 7u, _sort = 0u;
        i32 _live_pass = -1;
        u64 _total_bytes = 0u, _peak_bytes = 0u;
        u32 _peak_pass = 0u, _transient_count = 0u, _unknown_size_count = 0u;
    };
}
