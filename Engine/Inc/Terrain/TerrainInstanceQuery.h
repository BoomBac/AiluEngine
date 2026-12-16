#pragma once

#include "Scene/EntityTypes.h"
#include "Terrain/TerrainQuery.h"

namespace Ailu
{
    namespace SceneManagement { class Scene; }

    enum class ETerrainInstanceStatus : u8
    {
        kReady,
        kInvalidEntity,
        kDisabled,
        kMissingAsset,
        kInvalidTransform,
        kOutOfBounds
    };

    // Owner/stable point API. Checks every local transform in the parent chain; no cached world matrix is required.
    AILU_API bool ResolveTerrainTranslation(const SceneManagement::Scene &scene, ECS::Entity entity, Vector3f &translation, String *error = nullptr);
    AILU_API ETerrainInstanceStatus SampleTerrainWorld(const SceneManagement::Scene &scene, ECS::Entity entity, Vector3f world_position,
                                                     TerrainSample &sample, String *error = nullptr);
}
