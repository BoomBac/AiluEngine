#include "Framework/Math/BVHBuilder.h"

namespace Ailu
{
    struct BVHBuilder::BuildScratch
    {
        struct Bin
        {
            AABB _aabb;
            i32 _count = 0;
        };

        void EnsureSize(i32 bin_count)
        {
            if (!_bins.empty())
                return;
            _bins.resize(bin_count);
            _left_aabb.resize(bin_count - 1);
            _left_count.resize(bin_count - 1);
            _right_aabb.resize(bin_count - 1);
            _right_count.resize(bin_count - 1);
        }

        std::vector<Bin> _bins;
        std::vector<AABB> _left_aabb;
        std::vector<i32> _left_count;
        std::vector<AABB> _right_aabb;
        std::vector<i32> _right_count;
    };

    BVHBuilder::BVHBuilder(const Vector<AABB> &tri_aabbs) : _tri_aabbs(tri_aabbs)
    {
        const i32 n = static_cast<i32>(tri_aabbs.size());
        _refs.resize(n);
        for (i32 i = 0; i < n; ++i)
        {
            _refs[i]._tri_index = i;
            for (i32 k = 0; k < 3; ++k)
                _refs[i]._centroid[k] = 0.5f * (tri_aabbs[i]._min[k] + tri_aabbs[i]._max[k]);
        }
        _nodes.reserve(static_cast<size_t>(n) * 2u + 1u);
    }

    BVHBuilder::Result BVHBuilder::Build(i32 max_leaf_size, i32 bin_count)
    {
        _max_leaf_size = max_leaf_size;
        _bin_count = bin_count;
        _nodes.clear();
        AABB root_aabb = AABB::Infinity();
        AABB root_centroid_aabb = root_aabb;
        for (const auto &ref : _refs)
        {
            AABB::Encapsulate(root_aabb, _tri_aabbs[ref._tri_index]);
            AABB::Encapsulate(root_centroid_aabb, ref._centroid);
        }
        BuildScratch scratch;
        BuildRange(0, static_cast<i32>(_refs.size()), root_aabb, root_centroid_aabb, scratch);
        Vector<u32> indices(_refs.size());
        for (size_t i = 0; i < _refs.size(); ++i)
            indices[i] = static_cast<u32>(_refs[i]._tri_index);
        return {std::move(_nodes), std::move(indices)};
    }

    i32 BVHBuilder::BuildRange(i32 begin, i32 end, const AABB &node_aabb, const AABB &centroid_aabb, BuildScratch &scratch)
    {
        const i32 node_index = static_cast<i32>(_nodes.size());
        _nodes.emplace_back();
        _nodes[node_index]._aabb = node_aabb;

        const i32 n = end - begin;
        if (n <= _max_leaf_size)
        {
            _nodes[node_index]._child_index_or_first = begin;
            _nodes[node_index]._count_or_flag = n;// >0 means leaf
            return node_index;
        }

        const i32 axis = centroid_aabb.LongestAxis();
        const f32 cmin = centroid_aabb._min[axis];
        const f32 cmax = centroid_aabb._max[axis];
        if (cmax <= cmin)//所有物体重心在一起
        {
            _nodes[node_index]._child_index_or_first = begin;
            _nodes[node_index]._count_or_flag = n;
            return node_index;
        }

        // binning
        scratch.EnsureSize(_bin_count);
        auto &bins = scratch._bins;
        for (auto &b : bins)
        {
            b._aabb = AABB::Infinity();
            b._count = 0;
        }
        const f32 inv_range = 1.0f / (cmax - cmin);
        for (i32 i = begin; i < end; ++i)
        {
            const TriRef &ref = _refs[i];
            i32 bidx = static_cast<i32>(((ref._centroid[axis] - cmin) * inv_range) * _bin_count);
            if (bidx == _bin_count)
                bidx = _bin_count - 1;
            bins[bidx]._count++;
            AABB::Encapsulate(bins[bidx]._aabb, _tri_aabbs[ref._tri_index]);
        }
        auto &left_aabb = scratch._left_aabb;
        auto &left_count = scratch._left_count;
        AABB acc = AABB::Infinity();
        i32 acc_count = 0;
        for (i32 i = 0; i < _bin_count - 1; ++i)
        {
            acc_count += bins[i]._count;
            AABB::Encapsulate(acc, bins[i]._aabb);
            left_aabb[i] = acc;
            left_count[i] = acc_count;
        }
        auto &right_aabb = scratch._right_aabb;
        auto &right_count = scratch._right_count;
        acc = AABB::Infinity();
        acc_count = 0;
        for (i32 i = _bin_count - 1; i > 0; --i)
        {
            acc_count += bins[i]._count;
            AABB::Encapsulate(acc, bins[i]._aabb);
            right_aabb[i - 1] = acc;
            right_count[i - 1] = acc_count;
        }
        f32 best_cost = std::numeric_limits<f32>::infinity();
        i32 best_split = -1;
        for (i32 i = 0; i < _bin_count - 1; ++i)
        {
            if (left_count[i] == 0 || right_count[i] == 0)
                continue;
            const f32 cost = left_aabb[i].Area() * left_count[i] + right_aabb[i].Area() * right_count[i];
            if (cost < best_cost)
            {
                best_cost = cost;
                best_split = i;
            }
        }

        if (best_split == -1)
        {
            const i32 mid = (begin + end) >> 1;
            std::nth_element(_refs.begin() + begin, _refs.begin() + mid, _refs.begin() + end,
                             [axis](const TriRef &a, const TriRef &b) { return a._centroid[axis] < b._centroid[axis]; });
            AABB left_bounds = AABB::Infinity(), left_centroids = AABB::Infinity();
            for (i32 i = begin; i < mid; ++i)
            {
                AABB::Encapsulate(left_bounds, _tri_aabbs[_refs[i]._tri_index]);
                AABB::Encapsulate(left_centroids, _refs[i]._centroid);
            }
            AABB right_bounds = AABB::Infinity(), right_centroids = AABB::Infinity();
            for (i32 i = mid; i < end; ++i)
            {
                AABB::Encapsulate(right_bounds, _tri_aabbs[_refs[i]._tri_index]);
                AABB::Encapsulate(right_centroids, _refs[i]._centroid);
            }
            const i32 left_child = BuildRange(begin, mid, left_bounds, left_centroids, scratch);
            const i32 right_child = BuildRange(mid, end, right_bounds, right_centroids, scratch);
            _nodes[node_index]._child_index_or_first = left_child;
            _nodes[node_index]._count_or_flag = -right_child;
            return node_index;
        }

        AABB left_centroids = AABB::Infinity();
        AABB right_centroids = AABB::Infinity();
        const i32 mid = PartitionByBin(begin, end, axis, cmin, cmax, best_split, left_centroids, right_centroids);
        if (mid == begin || mid == end)
        {
            _nodes[node_index]._child_index_or_first = begin;
            _nodes[node_index]._count_or_flag = n;
            return node_index;
        }

        const AABB left_bounds = left_aabb[best_split];
        const AABB right_bounds = right_aabb[best_split];
        const i32 left_child = BuildRange(begin, mid, left_bounds, left_centroids, scratch);
        const i32 right_child = BuildRange(mid, end, right_bounds, right_centroids, scratch);
        _nodes[node_index]._child_index_or_first = left_child;
        _nodes[node_index]._count_or_flag = -right_child;
        return node_index;
    }

    i32 BVHBuilder::PartitionByBin(i32 begin, i32 end, i32 axis, f32 cmin, f32 cmax, i32 split_bin,
                                   AABB &out_left_centroid, AABB &out_right_centroid)
    {
        const f32 inv_range = 1.0f / (cmax - cmin);
        i32 i = begin, j = end;
        while (i < j)
        {
            const f32 v = (_refs[i]._centroid[axis] - cmin) * inv_range;
            i32 bidx = static_cast<i32>(v * _bin_count);
            if (bidx == _bin_count)
                bidx = _bin_count - 1;
            if (bidx <= split_bin)
            {
                AABB::Encapsulate(out_left_centroid, _refs[i]._centroid);
                ++i;
            }
            else
            {
                --j;
                AABB::Encapsulate(out_right_centroid, _refs[i]._centroid);
                std::swap(_refs[i], _refs[j]);
            }
        }
        return i;
    }
}// namespace Ailu
