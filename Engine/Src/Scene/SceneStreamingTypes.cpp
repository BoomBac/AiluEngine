#include "Scene/SceneStreamingTypes.h"
#include "Objects/JsonArchive.h"
#include "Objects/SerializeSpecializations.h"

namespace Ailu
{
    void SceneStreamingBudget::Serialize(FArchive &ar)
    {
        SerializerWrapper<u8>::Serialize(&_default_policy, ar, &kDefaultPolicy);
        SerializerWrapper<u32>::Serialize(&_max_concurrent_groups, ar, &kMaxConcurrentGroups);
        SerializerWrapper<u32>::Serialize(&_max_entity_creations_per_frame, ar, &kMaxEntityCreations);
        SerializerWrapper<u32>::Serialize(&_max_entity_destructions_per_frame, ar, &kMaxEntityDestructions);
        SerializerWrapper<f32>::Serialize(&_integration_budget_ms, ar, &kIntegrationBudget);
        SerializerWrapper<f32>::Serialize(&_scan_interval_seconds, ar, &kScanInterval);
        SerializerWrapper<f32>::Serialize(&_default_load_distance, ar, &kDefaultLoadDistance);
        SerializerWrapper<f32>::Serialize(&_default_unload_distance, ar, &kDefaultUnloadDistance);
    }

    void SceneStreamingBudget::Deserialize(FArchive &ar)
    {
        auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
        if (json_ar == nullptr || json_ar->HasField(kDefaultPolicy))
            SerializerWrapper<u8>::Deserialize(&_default_policy, ar, &kDefaultPolicy);
        if (json_ar == nullptr || json_ar->HasField(kMaxConcurrentGroups))
            SerializerWrapper<u32>::Deserialize(&_max_concurrent_groups, ar, &kMaxConcurrentGroups);
        if (json_ar == nullptr || json_ar->HasField(kMaxEntityCreations))
            SerializerWrapper<u32>::Deserialize(&_max_entity_creations_per_frame, ar, &kMaxEntityCreations);
        if (json_ar == nullptr || json_ar->HasField(kMaxEntityDestructions))
            SerializerWrapper<u32>::Deserialize(&_max_entity_destructions_per_frame, ar, &kMaxEntityDestructions);
        if (json_ar == nullptr || json_ar->HasField(kIntegrationBudget))
            SerializerWrapper<f32>::Deserialize(&_integration_budget_ms, ar, &kIntegrationBudget);
        if (json_ar == nullptr || json_ar->HasField(kScanInterval))
            SerializerWrapper<f32>::Deserialize(&_scan_interval_seconds, ar, &kScanInterval);
        if (json_ar == nullptr || json_ar->HasField(kDefaultLoadDistance))
            SerializerWrapper<f32>::Deserialize(&_default_load_distance, ar, &kDefaultLoadDistance);
        if (json_ar == nullptr || json_ar->HasField(kDefaultUnloadDistance))
            SerializerWrapper<f32>::Deserialize(&_default_unload_distance, ar, &kDefaultUnloadDistance);
    }

    void EntityStreamingSettings::Serialize(FArchive &ar)
    {
        SerializerWrapper<u8>::Serialize(&_policy, ar, &kPolicy);
        SerializerWrapper<Vector3f>::Serialize(&_world_bounds_min, ar, &kWorldBoundsMin);
        SerializerWrapper<Vector3f>::Serialize(&_world_bounds_max, ar, &kWorldBoundsMax);
        SerializerWrapper<bool>::Serialize(&_bounds_valid, ar, &kBoundsValid);
        SerializerWrapper<f32>::Serialize(&_load_distance, ar, &kLoadDistance);
        SerializerWrapper<f32>::Serialize(&_unload_distance, ar, &kUnloadDistance);
        if (_use_scene_distances != (Policy() == EEntityStreamingPolicy::kInherit))
            SerializerWrapper<bool>::Serialize(&_use_scene_distances, ar, &kUseSceneDistances);
    }

    void EntityStreamingSettings::Deserialize(FArchive &ar)
    {
        auto *json_ar = dynamic_cast<JsonArchive *>(&ar);
        const bool has_fields = json_ar != nullptr && json_ar->HasField(kPolicy);
        if (json_ar != nullptr && !has_fields)
        {
            _policy = 255u;
            return;
        }
        SerializerWrapper<u8>::Deserialize(&_policy, ar, &kPolicy);
        if (json_ar == nullptr || json_ar->HasField(kWorldBoundsMin))
            SerializerWrapper<Vector3f>::Deserialize(&_world_bounds_min, ar, &kWorldBoundsMin);
        if (json_ar == nullptr || json_ar->HasField(kWorldBoundsMax))
            SerializerWrapper<Vector3f>::Deserialize(&_world_bounds_max, ar, &kWorldBoundsMax);
        if (json_ar == nullptr || json_ar->HasField(kBoundsValid))
            SerializerWrapper<bool>::Deserialize(&_bounds_valid, ar, &kBoundsValid);
        if (json_ar == nullptr || json_ar->HasField(kLoadDistance))
            SerializerWrapper<f32>::Deserialize(&_load_distance, ar, &kLoadDistance);
        if (json_ar == nullptr || json_ar->HasField(kUnloadDistance))
            SerializerWrapper<f32>::Deserialize(&_unload_distance, ar, &kUnloadDistance);
        if (json_ar == nullptr || json_ar->HasField(kUseSceneDistances))
            SerializerWrapper<bool>::Deserialize(&_use_scene_distances, ar, &kUseSceneDistances);
        else
            _use_scene_distances = _policy == static_cast<u8>(EEntityStreamingPolicy::kInherit);
    }

    void SceneStreamingConfigurationGroup::Serialize(FArchive &ar)
    {
        SerializerWrapper<Guid>::Serialize(&_guid, ar, &kGuid);
        SerializerWrapper<String>::Serialize(&_name, ar, &kName);
        SerializerWrapper<EntityStreamingSettings>::Serialize(&_settings, ar, &kSettings);
        SerializerWrapper<Vector<Guid>>::Serialize(&_root_guids, ar, &kRootGuids);
    }

    void SceneStreamingConfigurationGroup::Deserialize(FArchive &ar)
    {
        SerializerWrapper<Guid>::Deserialize(&_guid, ar, &kGuid);
        SerializerWrapper<String>::Deserialize(&_name, ar, &kName);
        SerializerWrapper<EntityStreamingSettings>::Deserialize(&_settings, ar, &kSettings);
        SerializerWrapper<Vector<Guid>>::Deserialize(&_root_guids, ar, &kRootGuids);
    }
}// namespace Ailu
