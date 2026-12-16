#pragma once

#include "Framework/Math/Geometry.h"

namespace Ailu
{
    struct BVHNode
    {
        AABB _aabb;
        //叶子节点时，对象索引；否则为左节点索引
        i32 _child_index_or_first;
        i32 _count_or_flag;//if >0，对象数量，否则为右节点索引的负值
        bool IsLeaf() const { return _count_or_flag > 0; }
    };
}
