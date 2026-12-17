#ifndef __BVH_BUILDER_H__
#define __BVH_BUILDER_H__
#include "Framework/Math/BVHNode.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Platform/Api.h"
namespace Ailu
{
    struct TriRef
    {
        i32 _tri_index;
        Vector3f _centroid;
    };

    class BVHBuilder
    {
    public:
        struct Result
        {
            Vector<BVHNode> _nodes;
            Vector<u32> _reordered_indices;
        };
        AILU_API BVHBuilder(const Vector<AABB> &tri_aabbs);

        AILU_API Result Build(i32 max_leaf_size = 4, i32 bin_count = 16);

    private:
        struct BuildScratch;
        const Vector<AABB> &_tri_aabbs;
        Vector<TriRef> _refs;
        Vector<BVHNode> _nodes;
        i32 _max_leaf_size = 4;
        i32 _bin_count = 16;

        i32 BuildRange(i32 begin, i32 end, const AABB &node_aabb, const AABB &centroid_aabb, BuildScratch &scratch);

        i32 PartitionByBin(i32 begin, i32 end, i32 axis, f32 cmin, f32 cmax, i32 split_bin,
                           AABB &out_left_centroid, AABB &out_right_centroid);
    };
}// namespace Ailu
#endif
