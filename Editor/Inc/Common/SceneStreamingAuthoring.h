#pragma once
#ifndef __SCENE_STREAMING_AUTHORING_H__
#define __SCENE_STREAMING_AUTHORING_H__

#include "Scene/SceneStreamingTypes.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Core/Containers/Map.h"
#include "Scene/SceneStreamingSystem.h"

#include <optional>
#include <memory>

namespace Ailu
{
    class SceneAssetDocument;
}

namespace Ailu::SceneManagement
{
    class Scene;
}

namespace Ailu::Editor
{
    class IEditorCommand;
}

namespace Ailu::Editor
{
    struct SceneStreamingRootView
    {
        Guid _root_guid = Guid::EmptyGuid();
        String _name;
        u32 _entity_count = 0u;
        EntityStreamingSettings _override;
        bool _has_override = false;
        Guid _configuration_group_guid = Guid::EmptyGuid();
        String _configuration_group_name;
        EEntityStreamingPolicy _effective_policy = EEntityStreamingPolicy::kAlwaysLoaded;
        SceneManagement::EStreamingPolicySource _policy_source = SceneManagement::EStreamingPolicySource::kScene;
        String _policy_reason;
        f32 _load_distance = 100.0f;
        f32 _unload_distance = 130.0f;
        AABB _world_bounds;
        bool _bounds_valid = false;
    };

    struct SceneStreamingAuthoredState
    {
        bool _enabled = false;
        SceneStreamingBudget _budget;
        Vector<SceneStreamingConfigurationGroup> _groups;
        // Contains entity policy overrides and root baked bounds. kInherit rows may still own valid bounds.
        HashMap<Guid, EntityStreamingSettings, GuidHasher> _root_overrides;
    };

    struct SceneStreamingPolicyPatch
    {
        std::optional<EEntityStreamingPolicy> _policy;
        std::optional<f32> _load_distance;
        std::optional<f32> _unload_distance;
        std::optional<bool> _use_scene_distances;
    };

    // Shared Editor/Automation access to authored streaming data. These operations never instantiate entities.
    class SceneStreamingAuthoring final
    {
    public:
        static bool IsEditable(const SceneManagement::Scene &scene, String *error = nullptr);
        static bool Capture(const SceneManagement::Scene &scene, SceneAssetDocument &document, String *error = nullptr);
        static bool CaptureState(const SceneManagement::Scene &scene, SceneStreamingAuthoredState &out_state, String *error = nullptr);
        static bool ApplyState(SceneManagement::Scene &scene, const SceneStreamingAuthoredState &state, String *error = nullptr);
        static std::unique_ptr<IEditorCommand> MakeNativeStateCommand(SceneManagement::Scene &scene,
                                                                     const SceneStreamingAuthoredState &before,
                                                                     const SceneStreamingAuthoredState &after,
                                                                     String *error = nullptr);
        static bool ResolveSelectionRoots(const SceneManagement::Scene &scene, const Vector<Guid> &selection,
                                          Vector<Guid> &out_roots, String *error = nullptr);
        static bool DescribeRoots(const SceneManagement::Scene &scene, const Vector<Guid> &selection,
                                  Vector<SceneStreamingRootView> &out_roots, String *error = nullptr);
        static bool BuildGroups(const SceneManagement::Scene &scene,
                                Vector<SceneManagement::SceneStreamingGroupDescriptor> &groups,
                                HashMap<Guid, Guid, GuidHasher> &entity_to_root, String *error = nullptr);
        static bool Validate(const SceneManagement::Scene &scene, String *error = nullptr);
        static bool ValidateConfigurationGroups(const SceneManagement::Scene &scene,
                                                const Vector<SceneStreamingConfigurationGroup> &groups,
                                                String *error = nullptr, const SceneStreamingBudget *budget = nullptr);
        static bool ApplySceneSettings(SceneManagement::Scene &scene, bool enabled, const SceneStreamingBudget &budget,
                                       String *error = nullptr);
        static bool ApplyGroupSettings(SceneManagement::Scene &scene, const Guid &entity_guid,
                                       const EntityStreamingSettings &settings, String *error = nullptr);
        static bool ClearGroupSettings(SceneManagement::Scene &scene, const Guid &entity_guid, String *error = nullptr);
        static bool ApplyGroupSnapshot(SceneManagement::Scene &scene, const Guid &entity_guid,
                                       const std::optional<EntityStreamingSettings> &settings, String *error = nullptr);
        static bool ApplyRootOverrides(SceneManagement::Scene &scene, const Vector<Guid> &root_guids,
                                       const EntityStreamingSettings &settings, String *error = nullptr);
        static bool ApplyPolicyPatch(SceneManagement::Scene &scene, const Vector<Guid> &root_guids,
                                     const SceneStreamingPolicyPatch &patch, String *error = nullptr);
        static bool ApplyGroups(SceneManagement::Scene &scene, const Vector<SceneStreamingConfigurationGroup> &groups,
                                String *error = nullptr);
        static bool BuildBounds(const SceneManagement::Scene &scene, const Guid &root_guid,
                                HashMap<Guid, EntityStreamingSettings, GuidHasher> &out_settings, String *error = nullptr);
        static bool RebuildBounds(SceneManagement::Scene &scene, const Guid &root_guid = Guid::EmptyGuid(),
                                  String *error = nullptr);
    };
}

#endif
