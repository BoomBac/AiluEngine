#include "Framework/Math/BVHBuilder.h"

#include <algorithm>
#include <cstdio>
#include <random>
#include <vector>

namespace
{
    using namespace Ailu;
    u32 s_checks = 0u;
    u32 s_failures = 0u;

    void Check(bool condition, const char *name)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::printf("FAIL %s\n", name);
        }
    }

    bool SameBounds(const AABB &a, const AABB &b)
    {
        for (i32 axis = 0; axis < 3; ++axis)
            if (a._min[axis] != b._min[axis] || a._max[axis] != b._max[axis])
                return false;
        return true;
    }

    AABB UnionBounds(const AABB &a, const AABB &b)
    {
        AABB result;
        for (i32 axis = 0; axis < 3; ++axis)
        {
            result._min[axis] = std::min(a._min[axis], b._min[axis]);
            result._max[axis] = std::max(a._max[axis], b._max[axis]);
        }
        return result;
    }

    bool ValidateNode(const BVHBuilder::Result &tree, const Vector<AABB> &bounds, i32 node_index,
                      std::vector<bool> &visited_nodes, std::vector<bool> &visited_primitives)
    {
        if (node_index < 0 || static_cast<size_t>(node_index) >= tree._nodes.size() || visited_nodes[node_index])
            return false;
        visited_nodes[node_index] = true;
        const auto &node = tree._nodes[node_index];
        if (node.IsLeaf())
        {
            const i32 first = node._child_index_or_first;
            const i32 count = node._count_or_flag;
            if (first < 0 || static_cast<size_t>(first) + count > tree._reordered_indices.size())
                return false;
            AABB expected;
            for (i32 offset = 0; offset < count; ++offset)
            {
                const u32 primitive = tree._reordered_indices[first + offset];
                if (primitive >= bounds.size() || visited_primitives[primitive])
                    return false;
                visited_primitives[primitive] = true;
                expected = offset == 0 ? bounds[primitive] : UnionBounds(expected, bounds[primitive]);
            }
            return SameBounds(node._aabb, expected);
        }
        const i32 left = node._child_index_or_first;
        const i32 right = -node._count_or_flag;
        if (!ValidateNode(tree, bounds, left, visited_nodes, visited_primitives) ||
            !ValidateNode(tree, bounds, right, visited_nodes, visited_primitives))
            return false;
        return SameBounds(node._aabb, UnionBounds(tree._nodes[left]._aabb, tree._nodes[right]._aabb));
    }

    bool Intersects(const AABB &bounds, const Vector3f &origin, const Vector3f &direction)
    {
        f32 enter = 0.0f;
        f32 exit = 10000.0f;
        for (i32 axis = 0; axis < 3; ++axis)
        {
            if (direction[axis] == 0.0f)
            {
                if (origin[axis] < bounds._min[axis] || origin[axis] > bounds._max[axis])
                    return false;
                continue;
            }
            const f32 a = (bounds._min[axis] - origin[axis]) / direction[axis];
            const f32 b = (bounds._max[axis] - origin[axis]) / direction[axis];
            enter = std::max(enter, std::min(a, b));
            exit = std::min(exit, std::max(a, b));
            if (enter > exit)
                return false;
        }
        return true;
    }

    void CollectHits(const BVHBuilder::Result &tree, const Vector<AABB> &bounds, i32 node_index,
                     const Vector3f &origin, const Vector3f &direction, std::vector<bool> &hits)
    {
        const auto &node = tree._nodes[node_index];
        if (!Intersects(node._aabb, origin, direction))
            return;
        if (node.IsLeaf())
        {
            for (i32 index = 0; index < node._count_or_flag; ++index)
            {
                const u32 primitive = tree._reordered_indices[node._child_index_or_first + index];
                hits[primitive] = Intersects(bounds[primitive], origin, direction);
            }
        }
        else
        {
            CollectHits(tree, bounds, node._child_index_or_first, origin, direction, hits);
            CollectHits(tree, bounds, -node._count_or_flag, origin, direction, hits);
        }
    }

    void CheckTree(const Vector<AABB> &bounds, i32 leaf_size, i32 bin_count)
    {
        BVHBuilder first(bounds), second(bounds);
        const auto a = first.Build(leaf_size, bin_count);
        const auto b = second.Build(leaf_size, bin_count);
        Check(a._reordered_indices == b._reordered_indices, "independent builds produce identical indices");
        Check(a._nodes.size() == b._nodes.size(), "independent builds produce identical node counts");
        if (a._nodes.size() == b._nodes.size())
        {
            bool identical = true;
            for (size_t index = 0u; index < a._nodes.size(); ++index)
            {
                const auto &x = a._nodes[index];
                const auto &y = b._nodes[index];
                identical &= SameBounds(x._aabb, y._aabb) && x._child_index_or_first == y._child_index_or_first &&
                             x._count_or_flag == y._count_or_flag;
            }
            Check(identical, "independent builds produce identical nodes");
        }
        if (bounds.empty())
        {
            Check(a._reordered_indices.empty(), "empty input has no primitive indices");
            return;
        }
        std::vector<bool> visited_nodes(a._nodes.size()), visited_primitives(bounds.size());
        const bool valid = !a._nodes.empty() && ValidateNode(a, bounds, 0, visited_nodes, visited_primitives);
        Check(valid, "node links, unique primitive coverage and tight bounds are valid");
        Check(std::all_of(visited_nodes.begin(), visited_nodes.end(), [](bool visited) { return visited; }) &&
              std::all_of(visited_primitives.begin(), visited_primitives.end(), [](bool visited) { return visited; }),
              "all nodes and primitives are reachable");
        if (!valid)
            return;
        for (i32 ray = 0; ray < 12; ++ray)
        {
            const Vector3f origin(static_cast<f32>(ray * 3 - 18), static_cast<f32>(ray % 5 - 2), -30.0f);
            const Vector3f direction(0.03f, ray % 2 == 0 ? 0.0f : -0.02f, 1.0f);
            std::vector<bool> hits(bounds.size());
            CollectHits(a, bounds, 0, origin, direction, hits);
            bool matches = true;
            for (size_t index = 0u; index < bounds.size(); ++index)
                matches &= hits[index] == Intersects(bounds[index], origin, direction);
            Check(matches, "tree ray hits match brute-force bounds");
        }
    }
}

int main()
{
    using namespace Ailu;
    Vector<AABB> pair{AABB(Vector3f(0.0f, 0.0f, 0.0f), Vector3f(1.0f, 1.0f, 1.0f)),
                      AABB(Vector3f(10.0f, 0.0f, 0.0f), Vector3f(11.0f, 1.0f, 1.0f))};
    BVHBuilder pair_builder(pair);
    const auto pair_tree = pair_builder.Build(1, 2);
    Check(pair_tree._nodes.size() == 3u && pair_tree._reordered_indices == Vector<u32>{0u, 1u}, "two separated boxes have expected order");
    if (pair_tree._nodes.size() == 3u)
        Check(pair_tree._nodes[0]._child_index_or_first == 1 && pair_tree._nodes[0]._count_or_flag == -2 &&
              pair_tree._nodes[1]._child_index_or_first == 0 && pair_tree._nodes[1]._count_or_flag == 1 &&
              pair_tree._nodes[2]._child_index_or_first == 1 && pair_tree._nodes[2]._count_or_flag == 1,
              "two separated boxes have expected child and leaf links");

    Vector<AABB> same_center, random_bounds;
    std::mt19937 random(81231u);
    auto coordinate = [&]() { return static_cast<f32>(static_cast<i32>(random() % 20001u) - 10000) * 0.01f; };
    auto extent = [&]() { return static_cast<f32>(random() % 300u) * 0.01f; };
    for (u32 index = 0u; index < 48u; ++index)
    {
        const f32 radius = static_cast<f32>(index % 7u);
        same_center.emplace_back(Vector3f(-radius), Vector3f(radius));
    }
    for (u32 index = 0u; index < 2048u; ++index)
    {
        const Vector3f center(coordinate(), coordinate(), coordinate());
        const Vector3f radius(extent(), extent(), extent());
        random_bounds.emplace_back(center - radius, center + radius);
    }
    const Vector<AABB> empty;
    for (const i32 bins : {1, 2, 4, 16, 31})
        for (const i32 leaf_size : {1, 4, 16})
        {
            CheckTree(empty, leaf_size, bins);
            CheckTree(pair, leaf_size, bins);
            CheckTree(same_center, leaf_size, bins);
            CheckTree(random_bounds, leaf_size, bins);
        }
    std::printf("BVHBuilderEquivalenceSmoke checks=%u failures=%u\n", s_checks, s_failures);
    return s_failures == 0u ? 0 : 1;
}

