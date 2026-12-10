#include "TerrainPhysicsShape.h"
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <algorithm>
#include <cstring>
#include <unordered_set>

namespace Ailu::Physics3DInternal
{
    namespace
    {
        /// @brief Copies one tile's height sample grid out of the terrain height array using raw row memcpy.
        std::shared_ptr<std::vector<float>> CopyTerrainTileSource(const TerrainData &data, u32 tx, u32 tz, u32 samples)
        {
            auto source = std::make_shared<std::vector<float>>(static_cast<size_t>(samples) * samples);
            const u32 stride = data._height_resolution.x;
            const float *src = data._heights.data() + static_cast<size_t>(tz * kTerrainTileCells) * stride + tx * kTerrainTileCells;
            float *dst = source->data();
            const size_t row_bytes = static_cast<size_t>(samples) * sizeof(float);
            for (u32 z = 0u; z < samples; ++z)
            {
                std::memcpy(dst + static_cast<size_t>(z) * samples, src + static_cast<size_t>(z) * stride, row_bytes);
            }
            return source;
        }
    }

    Physics3DResult BuildTerrainPhysicsShape(const TerrainData &data, const TerrainPhysicsShape *previous, TerrainPhysicsShape &candidate,
                                             std::span<const Math::Vector2UInt> dirty_tiles, bool incremental)
    {
        String error;
        u64 height_count = 0u;
        u64 weight_bytes = 0u;
        if (!(incremental ? ValidateTerrainLayout(data, height_count, weight_bytes, &error) : ValidateTerrainData(data, &error)))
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
        std::unordered_set<u64> dirty_tile_indices;
        if (incremental && same_layout)
        {
            dirty_tile_indices.reserve(dirty_tiles.size());
            for (const auto &tile : dirty_tiles)
            {
                if (tile.x >= tiles_x || tile.y >= tiles_z)
                    return {EPhysics3DError::kInvalidArgument, "Terrain dirty collision tile is outside the current layout"};
                dirty_tile_indices.insert(static_cast<u64>(tile.y) * tiles_x + tile.x);
            }
        }
        else
            incremental = false;
        for (u32 tz = 0u; tz < tiles_z; ++tz)
        {
            for (u32 tx = 0u; tx < tiles_x; ++tx)
            {
                TerrainPhysicsTile tile;
                const size_t index = static_cast<size_t>(tz) * tiles_x + tx;
                const bool rebuild = !same_layout || index >= previous->_tiles.size() ||
                                     (incremental ? dirty_tile_indices.contains(index) :
                                                    false);
                if (!rebuild)
                {
                    if (!incremental)
                    {
                        auto source = CopyTerrainTileSource(data, tx, tz, kSamples);
                        result._stats._source_bytes_copied += source->size() * sizeof(float);
                        if (*previous->_tiles[index]._source != *source)
                        {
                            tile._source = std::move(source);
                        }
                        else
                        {
                            tile._source = previous->_tiles[index]._source;
                            tile._shape = previous->_tiles[index]._shape;
                            tile._max_height_error = previous->_tiles[index]._max_height_error;
                            ++result._stats._reused_tiles;
                        }
                    }
                    else
                    {
                        tile._source = previous->_tiles[index]._source;
                        tile._shape = previous->_tiles[index]._shape;
                        tile._max_height_error = previous->_tiles[index]._max_height_error;
                        ++result._stats._reused_tiles;
                    }
                }
                if (rebuild || tile._shape == nullptr)
                {
                    if (tile._source == nullptr)
                    {
                        tile._source = CopyTerrainTileSource(data, tx, tz, kSamples);
                        result._stats._source_bytes_copied += tile._source->size() * sizeof(float);
                    }
                    const float *src_ptr = tile._source->data();
                    const size_t sample_count = static_cast<size_t>(kSamples) * kSamples;
                    if (incremental)
                    {
                        for (size_t s = 0u; s < sample_count; ++s)
                        {
                            const float value = src_ptr[s];
                            if (!std::isfinite(value) || std::abs(value) > 10000.0f)
                                return {EPhysics3DError::kInvalidArgument, "Terrain collision dirty tile contains an invalid height"};
                        }
                    }
                    JPH::HeightFieldShapeSettings settings(src_ptr, JPH::Vec3::sZero(),
                                                          JPH::Vec3(result._spacing.x, 1.0f, result._spacing.y), kSamples);
                    settings.mBitsPerSample = 16u;
                    settings.mBlockSize = 2u;
                    const auto created = settings.Create();
                    if (created.HasError())
                        return {EPhysics3DError::kSdk, "Terrain heightfield creation failed: " + std::string(created.GetError().c_str())};
                    tile._shape = static_cast<const JPH::HeightFieldShape *>(created.Get().GetPtr());
                    for (u32 z = 0u; z < kSamples; ++z)
                    {
                        const float *row_src = src_ptr + static_cast<size_t>(z) * kSamples;
                        for (u32 x = 0u; x < kSamples; ++x)
                        {
                            const float decoded = tile._shape->GetPosition(x, z).GetY();
                            const float error_m = std::abs(decoded - row_src[x]);
                            if (!std::isfinite(decoded) || error_m > 0.0095f || tile._shape->IsNoCollision(x, z))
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
        result._stats._compound_rebuilds = 1u;
        result._stats._tile_count = static_cast<u32>(result._tiles.size());
        candidate = std::move(result);
        return {};
    }
}
