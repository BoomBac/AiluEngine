#include "Widgets/ResourceLifetimeModel.h"
#include "Render/CoreType.h"
#include <algorithm>
#include <cctype>
#include <unordered_map>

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
    }

    u32 ResourceLifetimeModel::AccessMode(Render::EResourceUsage usage)
    {
        using Render::EResourceUsage;
        const auto kReadMask = EResourceUsage::kReadSRV | EResourceUsage::kCopySrc | EResourceUsage::kIndirectArgument |
            EResourceUsage::kAccelStructRead | EResourceUsage::kVertexBuffer;
        const auto kWriteMask = EResourceUsage::kWriteUAV | EResourceUsage::kWriteRTV | EResourceUsage::kDSV |
            EResourceUsage::kCopyDst | EResourceUsage::kAccelStructWrite;
        return (static_cast<u32>(usage) & static_cast<u32>(kReadMask) ? 1u : 0u) |
            (static_cast<u32>(usage) & static_cast<u32>(kWriteMask) ? 2u : 0u);
    }

    void ResourceLifetimeModel::SetSnapshot(Ref<const RenderGraphDebugSnapshot> snapshot)
    {
        if (_snapshot == snapshot)
            return;
        _snapshot = std::move(snapshot);
        _rows.clear();
        _live_bytes.clear();
        _live_counts.clear();
        _live_unknown_counts.clear();
        _total_bytes = _peak_bytes = 0u;
        _peak_pass = _transient_count = _unknown_size_count = 0u;
        if (!_snapshot)
        {
            ApplyFilter();
            return;
        }
        std::unordered_map<u32, u32> resource_rows;
        resource_rows.reserve(_snapshot->_resources.size());
        for (u32 index = 0u; index < _snapshot->_resources.size(); ++index)
        {
            const auto &resource = _snapshot->_resources[index];
            if (!resource._handle.IsValid())
                continue;
            const auto [found, inserted] = resource_rows.emplace(resource._handle._id, static_cast<u32>(_rows.size()));
            if (inserted)
            {
                ResourceLifetimeRow row;
                row._resource_index = index;
                row._group = resource._is_imported ? 1u : resource._is_exported ? 2u : 0u;
                row._first_use = resource._first_use;
                row._last_use = resource._last_use;
                row._has_size = resource._has_estimated_size;
                row._size_bytes = resource._estimated_size_bytes;
                row._counts_transient = resource._is_transient && !resource._is_imported;
                _rows.push_back(std::move(row));
            }
            else
            {
                // Defensive handling for old/custom DTO producers exposing a row per version.
                auto &row = _rows[found->second];
                if (resource._first_use >= 0)
                    row._first_use = row._first_use < 0 ? resource._first_use : std::min(row._first_use, resource._first_use);
                row._last_use = std::max(row._last_use, resource._last_use);
                row._has_size = row._has_size && resource._has_estimated_size && row._size_bytes == resource._estimated_size_bytes;
                row._counts_transient = row._counts_transient && !resource._is_imported;
            }
        }
        u32 pass_count = 0u;
        Vector<const RenderGraphPassSnapshot *> ordered_passes(_snapshot->_passes.size(), nullptr);
        for (const auto &pass : _snapshot->_passes)
        {
            // Reject corrupt indices rather than allocate an unbounded curve from external DTO values.
            if (pass._sorted_index >= _snapshot->_passes.size())
                continue;
            pass_count = std::max(pass_count, pass._sorted_index + 1u);
            ordered_passes[pass._sorted_index] = &pass;
        }
        for (const auto *pass : ordered_passes)
        {
            if (!pass)
                continue;
            for (const auto &access : pass->_accesses)
            {
                const auto found = resource_rows.find(access._handle._id);
                if (found == resource_rows.end())
                    continue;
                _rows[found->second]._accesses.push_back({pass->_record_index, pass->_sorted_index, access._access_index,
                    access._is_output, access._handle, access._access});
            }
        }
        Vector<u64> added_bytes(pass_count + 1u, 0u), removed_bytes(pass_count + 1u, 0u);
        Vector<i32> count_delta(pass_count + 1u, 0), unknown_delta(pass_count + 1u, 0);
        for (auto &row : _rows)
        {
            if (!row._counts_transient)
                continue;
            ++_transient_count;
            if (row._has_size)
                _total_bytes += row._size_bytes;
            else
                ++_unknown_size_count;
            if (row._first_use < 0 || row._last_use < row._first_use || static_cast<u32>(row._last_use) >= pass_count)
                continue;
            ++count_delta[row._first_use];
            --count_delta[row._last_use + 1];
            if (row._has_size)
            {
                added_bytes[row._first_use] += row._size_bytes;
                removed_bytes[row._last_use + 1] += row._size_bytes;
            }
            else
            {
                ++unknown_delta[row._first_use];
                --unknown_delta[row._last_use + 1];
            }
        }
        _live_bytes.resize(pass_count);
        _live_counts.resize(pass_count);
        _live_unknown_counts.resize(pass_count);
        u64 bytes = 0u;
        i32 count = 0, unknown = 0;
        for (u32 pass = 0u; pass < pass_count; ++pass)
        {
            bytes = bytes - removed_bytes[pass] + added_bytes[pass];
            count += count_delta[pass];
            unknown += unknown_delta[pass];
            _live_bytes[pass] = bytes;
            _live_counts[pass] = static_cast<u32>(count);
            _live_unknown_counts[pass] = static_cast<u32>(unknown);
            if (bytes > _peak_bytes)
            {
                _peak_bytes = bytes;
                _peak_pass = pass;
            }
        }
        ApplyFilter();
    }

    void ResourceLifetimeModel::SetFilter(const String &query, u32 type, u32 group_mask, u32 sort, i32 live_pass)
    {
        const auto lowered = Lowercase(query);
        if (_query == lowered && _type == type && _group_mask == group_mask && _sort == sort && _live_pass == live_pass)
            return;
        _query = lowered;
        _type = type;
        _group_mask = group_mask;
        _sort = sort;
        _live_pass = live_pass;
        ApplyFilter();
    }

    void ResourceLifetimeModel::ApplyFilter()
    {
        _visible_rows.clear();
        if (!_snapshot)
            return;
        for (u32 index = 0u; index < _rows.size(); ++index)
        {
            const auto &row = _rows[index];
            const auto &resource = _snapshot->_resources[row._resource_index];
            if ((_group_mask & (1u << row._group)) == 0u || (_type == 1u && !resource._is_texture) || (_type == 2u && resource._is_texture))
                continue;
            if (!_query.empty() && Lowercase(resource._name).find(_query) == String::npos)
                continue;
            if (_live_pass >= 0 && (row._first_use < 0 || _live_pass < row._first_use || _live_pass > row._last_use))
                continue;
            _visible_rows.push_back(index);
        }
        std::stable_sort(_visible_rows.begin(), _visible_rows.end(), [this](u32 left_index, u32 right_index)
        {
            const auto &left = _rows[left_index], &right = _rows[right_index];
            if (left._group != right._group)
                return left._group < right._group;
            if (_sort == 1u)
            {
                if (left._has_size != right._has_size)
                    return left._has_size;
                if (left._size_bytes != right._size_bytes)
                    return left._size_bytes > right._size_bytes;
            }
            if (_sort == 2u && left._last_use - left._first_use != right._last_use - right._first_use)
                return left._last_use - left._first_use > right._last_use - right._first_use;
            if (left._first_use != right._first_use)
                return left._first_use < right._first_use;
            return _snapshot->_resources[left._resource_index]._handle._id < _snapshot->_resources[right._resource_index]._handle._id;
        });
    }
}
