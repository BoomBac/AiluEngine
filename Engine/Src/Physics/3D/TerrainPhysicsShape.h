#pragma once

#include "Physics3DInternal.h"
#include "Physics/3D/Physics3DWorld.h"
#include "Terrain/TerrainAsset.h"
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>

namespace Ailu::Physics3DInternal
{
    struct TerrainPhysicsTile
    {
        std::shared_ptr<const std::vector<float>> _source;
        JPH::RefConst<JPH::HeightFieldShape> _shape;
        float _max_height_error = 0.0f;
    };

    struct TerrainPhysicsShape
    {
        Math::Vector2f _spacing;
        Math::Vector2UInt _resolution;
        std::vector<TerrainPhysicsTile> _tiles;
        JPH::RefConst<JPH::Shape> _compound;
        Physics3DTerrainBuildStats _stats;
    };

    Physics3DResult BuildTerrainPhysicsShape(const TerrainData &data, const TerrainPhysicsShape *previous, TerrainPhysicsShape &candidate,
                                             std::span<const Math::Vector2UInt> dirty_tiles = {}, bool incremental = false);
}
