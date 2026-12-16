#include "Terrain/TerrainInstanceQuery.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/TerrainComponents.h"

#include <cmath>

namespace Ailu
{
    bool ResolveTerrainTranslation(const SceneManagement::Scene &scene, ECS::Entity entity, Vector3f &translation, String *error)
    {
        if (error)
            error->clear();
        const auto fail = [error](const char *message)
        {
            if (error)
                *error = message;
            return false;
        };
        if (!scene.IsValidEntity(entity) || scene.IsEntityPendingDelete(entity))
            return fail("invalid_entity");
        const auto &registry = scene.GetRegister();
        Vector3f result = Vector3f::kZero;
        u64 remaining = static_cast<u64>(scene.EntityNum()) + 2u;
        while (entity != ECS::kInvalidEntity)
        {
            if (remaining-- == 0u || !scene.IsValidEntity(entity))
                return fail("invalid_transform: invalid or cyclic parent chain");
            if (const auto *component = registry.GetComponent<ECS::TransformComponent>(entity))
            {
                const auto &local = component->_local_transform;
                const auto &rotation = local._rotation;
                const auto &scale = local._scale;
                if (!std::isfinite(local._position.x) || !std::isfinite(local._position.y) || !std::isfinite(local._position.z) ||
                    !std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z) || !std::isfinite(rotation.w) ||
                    std::abs(rotation.x) > 1e-6f || std::abs(rotation.y) > 1e-6f || std::abs(rotation.z) > 1e-6f ||
                    std::abs(std::abs(rotation.w) - 1.0f) > 1e-6f || scale != Vector3f::kOne)
                    return fail("invalid_transform: Terrain and every ancestor require finite translation, identity rotation and unit scale");
                result += local._position;
            }
            const auto *hierarchy = registry.GetComponent<ECS::CHierarchy>(entity);
            entity = hierarchy ? hierarchy->_parent : ECS::kInvalidEntity;
        }
        if (!std::isfinite(result.x) || !std::isfinite(result.y) || !std::isfinite(result.z))
            return fail("invalid_transform: world translation overflow");
        translation = result;
        return true;
    }

    ETerrainInstanceStatus SampleTerrainWorld(const SceneManagement::Scene &scene, ECS::Entity entity, Vector3f world_position,
                                             TerrainSample &sample, String *error)
    {
        if (error)
            error->clear();
        const auto fail = [error](ETerrainInstanceStatus status, const char *message)
        {
            if (error)
                *error = message;
            return status;
        };
        if (!scene.IsValidEntity(entity) || scene.IsEntityPendingDelete(entity))
            return fail(ETerrainInstanceStatus::kInvalidEntity, "invalid_entity");
        const auto &registry = scene.GetRegister();
        const auto *component = registry.GetComponent<ECS::TerrainComponent>(entity);
        if (!component)
            return fail(ETerrainInstanceStatus::kMissingAsset, "missing_terrain_component");
        if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::TerrainComponent>(entity))
            return fail(ETerrainInstanceStatus::kDisabled, "disabled");
        Vector3f translation;
        if (!ResolveTerrainTranslation(scene, entity, translation, error))
            return ETerrainInstanceStatus::kInvalidTransform;
        const auto snapshot = component->_terrain.Resolve();
        if (!snapshot)
            return fail(ETerrainInstanceStatus::kMissingAsset, "missing_asset");
        if (!std::isfinite(world_position.x) || !std::isfinite(world_position.y) || !std::isfinite(world_position.z))
            return fail(ETerrainInstanceStatus::kOutOfBounds, "nonfinite_position");
        TerrainSample result;
        if (!SampleSurface(snapshot->GetData(), {world_position.x - translation.x, world_position.z - translation.z}, result))
            return fail(ETerrainInstanceStatus::kOutOfBounds, "out_of_bounds");
        result._position += translation;
        sample = std::move(result);
        return ETerrainInstanceStatus::kReady;
    }
}
