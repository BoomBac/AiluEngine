#include "TerrainPhysicsShape.h"
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <algorithm>

namespace Ailu::Physics3DInternal
{
    Physics3DResult BuildTerrainPhysicsShape(const TerrainData &data, const TerrainPhysicsShape *previous, TerrainPhysicsShape &candidate)
    {
        String error;
        if (!ValidateTerrainData(data, &error))
            return {EPhysics3DError::kInvalidArgument, "Terrain collision source: " + error};
        TerrainPhysicsShape result;
        result._resolution = data._height_resolution;
        result._spacing = {data._size.x / (data._height_resolution.x - 1u), data._size.y / (data._height_resolution.y - 1u)};
        const u32 tiles_x = (data._height_resolution.x - 1u) / kTerrainTileCells;
        const u32 tiles_z = (data._height_resolution.y - 1u) / kTerrainTileCells;
        constexpr u32 kSamples = kTerrainTileCells + 1u;
        result._tiles.reserve(static_cast<size_t>(tiles_x) * tiles_z);
        JPH::StaticCompoundShapeSettings compound;
        const bool same_layout = previous && previous->_spacing == result._spacing && previous->_resolution == result._resolution;
        for (u32 tz = 0u; tz < tiles_z; ++tz)
        {
            for (u32 tx = 0u; tx < tiles_x; ++tx)
            {
                TerrainPhysicsTile tile;
                tile._source.reserve(kSamples * kSamples);
                for (u32 z = 0u; z < kSamples; ++z)
                {
                    const auto first = data._heights.begin() + static_cast<size_t>(tz * kTerrainTileCells + z) * data._height_resolution.x +
                                       tx * kTerrainTileCells;
                    tile._source.insert(tile._source.end(), first, first + kSamples);
                }
                const size_t index = static_cast<size_t>(tz) * tiles_x + tx;
                if (same_layout && index < previous->_tiles.size() && previous->_tiles[index]._source == tile._source)
                {
                    tile._shape = previous->_tiles[index]._shape;
                    tile._max_height_error = previous->_tiles[index]._max_height_error;
                    ++result._stats._reused_tiles;
                }
                else
                {
                    JPH::HeightFieldShapeSettings settings(tile._source.data(), JPH::Vec3::sZero(),
                                                          JPH::Vec3(result._spacing.x, 1.0f, result._spacing.y), kSamples);
                    settings.mBitsPerSample = 16u;
                    settings.mBlockSize = 2u;
                    const auto created = settings.Create();
                    if (created.HasError())
                        return {EPhysics3DError::kSdk, "Terrain heightfield creation failed: " + std::string(created.GetError().c_str())};
                    tile._shape = static_cast<const JPH::HeightFieldShape *>(created.Get().GetPtr());
                    for (u32 z = 0u; z < kSamples; ++z)
                    {
                        for (u32 x = 0u; x < kSamples; ++x)
                        {
                            const float decoded = tile._shape->GetPosition(x, z).GetY();
                            const float error_m = std::abs(decoded - tile._source[static_cast<size_t>(z) * kSamples + x]);
                            if (!std::isfinite(decoded) || tile._shape->IsNoCollision(x, z) || error_m > 0.0095f)
                                return {EPhysics3DError::kInvalidArgument, "Terrain collision quantization exceeds 9.5 mm or lost a source sample"};
                            tile._max_height_error = std::max(tile._max_height_error, error_m);
                        }
                    }
                    ++result._stats._rebuilt_tiles;
                }
                result._stats._max_height_error = std::max(result._stats._max_height_error, tile._max_height_error);
                compound.AddShape(JPH::Vec3(tx * kTerrainTileCells * result._spacing.x, 0.0f, tz * kTerrainTileCells * result._spacing.y),
                                  JPH::Quat::sIdentity(), tile._shape.GetPtr(), static_cast<u32>(index));
                result._tiles.push_back(std::move(tile));
            }
        }
        const auto created = compound.Create();
        if (created.HasError())
            return {EPhysics3DError::kSdk, "Terrain tile compound creation failed: " + std::string(created.GetError().c_str())};
        result._compound = created.Get();
        result._stats._tile_count = static_cast<u32>(result._tiles.size());
        candidate = std::move(result);
        return {};
    }
}
