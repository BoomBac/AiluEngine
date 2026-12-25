#include "Scene/SceneStreamingTypes.h"
#include "Common/SceneStreamingAuthoring.h"
#include "Assets/Documents/SceneDocuments.h"

#include "Automation/AutomationCommand.h"
#include "Common/Undo.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Geometry.h"
#include "Render/Mesh.h"
#include "Scene/Components/MeshComponents.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <unordered_set>

namespace Ailu::Editor
{
    using namespace SceneManagement;

    namespace
    {
        bool SetError(String *error, String message)
        {
            if (error != nullptr)
                *error = std::move(message);
            return false;
        }

        bool SameSettings(const EntityStreamingSettings &left, const EntityStreamingSettings &right)
        {
            return left._policy == right._policy && left._world_bounds_min == right._world_bounds_min &&
                   left._world_bounds_max == right._world_bounds_max && left._bounds_valid == right._bounds_valid &&
                   left._load_distance == right._load_distance && left._unload_distance == right._unload_distance &&
                   left._use_scene_distances == right._use_scene_distances;
        }

        bool SameBudget(const SceneStreamingBudget &left, const SceneStreamingBudget &right)
        {
            return left._default_policy == right._default_policy && left._max_concurrent_groups == right._max_concurrent_groups &&
                   left._max_entity_creations_per_frame == right._max_entity_creations_per_frame &&
                   left._max_entity_destructions_per_frame == right._max_entity_destructions_per_frame &&
                   left._integration_budget_ms == right._integration_budget_ms &&
                   left._scan_interval_seconds == right._scan_interval_seconds &&
                   left._default_load_distance == right._default_load_distance &&
                   left._default_unload_distance == right._default_unload_distance;
        }

        bool SameGroups(const Vector<SceneStreamingConfigurationGroup> &left,
                        const Vector<SceneStreamingConfigurationGroup> &right)
        {
            if (left.size() != right.size())
                return false;
            for (size_t index = 0u; index < left.size(); ++index)
            {
                const auto &a = left[index];
                const auto &b = right[index];
                if (a._guid != b._guid || a._name != b._name || a._root_guids != b._root_guids ||
                    !SameSettings(a._settings, b._settings))
                    return false;
            }
            return true;
        }

        bool SameState(const SceneStreamingAuthoredState &left, const SceneStreamingAuthoredState &right)
        {
            if (left._enabled != right._enabled || !SameBudget(left._budget, right._budget) ||
                !SameGroups(left._groups, right._groups) || left._root_overrides.size() != right._root_overrides.size())
                return false;
            for (const auto &[root_guid, settings] : left._root_overrides)
            {
                const auto found = right._root_overrides.find(root_guid);
                if (found == right._root_overrides.end() || !SameSettings(settings, found->second))
                    return false;
            }
            return true;
        }

        bool BuildCandidateDocument(const Scene &scene, const SceneStreamingAuthoredState &state,
                                    SceneAssetDocument &document, String *error)
        {
            if (!SceneStreamingSystem::ValidateBudget(state._budget, error))
                return false;
            if (state._budget._default_policy > static_cast<u8>(EEntityStreamingPolicy::kManual))
            {
                if (error != nullptr)
                    *error = "Scene default policy must be AlwaysLoaded, Distance, or Manual";
                return false;
            }
            if (!EntitySerializer::BuildSceneDocument(scene, document, error, false))
                return false;

            document._streaming_enabled = state._enabled;
            document._streaming_budget = state._budget;
            document._streaming_groups = state._groups;
            HashMap<Guid, size_t, GuidHasher> entity_indices;
            entity_indices.reserve(document._entities.size());
            for (size_t index = 0u; index < document._entities.size(); ++index)
            {
                entity_indices.emplace(document._entities[index]._entity_guid, index);
            }
            for (auto &entity : document._entities)
                entity._streaming_settings = EntityStreamingSettings{};
            for (const auto &[root_guid, settings] : state._root_overrides)
            {
                const auto found = entity_indices.find(root_guid);
                if (found == entity_indices.end() || settings.Policy() > EEntityStreamingPolicy::kInherit)
                {
                    if (error != nullptr)
                        *error = std::format("Invalid streaming override root {}", root_guid.ToString());
                    return false;
                }
                const auto &row = document._entities[found->second];
                if (!row._has_hierarchy_component || !row._hierarchy_component._parent_guid.IsEmpty())
                    return SetError(error, std::format("Streaming override {} must target an atomic top-level root",
                                                       root_guid.ToString()));
                document._entities[found->second]._streaming_settings = settings;
            }

            Vector<SceneStreamingGroupDescriptor> groups;
            HashMap<Guid, Guid, GuidHasher> entity_to_root;
            if (!SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, error))
                return false;
            for (const auto &[root_guid, settings] : state._root_overrides)
            {
                (void)settings;
                const auto root = entity_to_root.find(root_guid);
                if (root == entity_to_root.end() || root->second != root_guid)
                    return SetError(error, std::format("Streaming override {} must target a top-level atomic root",
                                                       root_guid.ToString()));
            }
            if (!SceneStreamingAuthoring::ValidateConfigurationGroups(scene, state._groups, error, &state._budget))
                return false;
            if (!state._enabled)
                return SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, error);
            if (!EntitySerializer::ValidateStreamingComponents(scene, groups, error))
                return false;

            std::unordered_set<Guid, GuidHasher> skip_roots;
            bool has_bake_target = false;
            for (const auto &group : groups)
            {
                if (group._policy != EEntityStreamingPolicy::kDistance)
                    continue;
                if (scene.IsEditorStreaming() && !scene.IsValidEntity(scene.FindEntity(group._root_guid)))
                {
                    skip_roots.insert(group._root_guid); // An unloaded root keeps its last baked bounds in the complete authoring document.
                    continue;
                }
                has_bake_target = true;
            }
            if (has_bake_target)
            {
                HashMap<Guid, AABB, GuidHasher> mesh_bounds;
                for (const auto &entity : document._entities)
                {
                    if (!entity._has_static_mesh_component || entity._static_mesh_component._mesh_guid.empty())
                        continue;
                    const ECS::Entity scene_entity = scene.FindEntity(entity._entity_guid);
                    const auto *component = scene.GetRegister().GetComponent<ECS::StaticMeshComponent>(scene_entity);
                    if (component == nullptr || component->_p_mesh == nullptr || component->_p_mesh->BoundBox().empty())
                        continue;
                    AABB bounds = AABB::Infinity();
                    for (const auto &submesh_bounds : component->_p_mesh->BoundBox())
                        AABB::Encapsulate(bounds, submesh_bounds);
                    mesh_bounds.emplace(Guid(entity._static_mesh_component._mesh_guid), bounds);
                }
                SceneStreamingSystem::BakeBoundsOptions bake_options{};
                bake_options._skip_roots = &skip_roots;
                bake_options._stop_on_first_error = true;
                if (!SceneStreamingSystem::BakeGroupBounds(document, groups, mesh_bounds, bake_options, error))
                    return false;
                for (const auto &group : groups)
                {
                    if (group._policy != EEntityStreamingPolicy::kDistance || skip_roots.contains(group._root_guid))
                        continue;
                    if (!group._bounds_valid)
                        return SetError(error, std::format("Distance root {} has no valid baked bounds", group._root_guid.ToString()));
                    auto &settings = document._entities[group._document_indices.front()]._streaming_settings;
                    settings._world_bounds_min = group._world_bounds._min;
                    settings._world_bounds_max = group._world_bounds._max;
                    settings._bounds_valid = true;
                }
            }
            if (!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, error))
                return false;
            return true;
        }

        void PreserveBakedRootSettings(const SceneAssetDocument &document, SceneStreamingAuthoredState &state)
        {
            for (const auto &entity : document._entities)
            {
                const auto *hierarchy = entity._has_hierarchy_component ? &entity._hierarchy_component : nullptr;
                if (hierarchy != nullptr && !hierarchy->_parent_guid.IsEmpty())
                    continue;
                if (entity._streaming_settings._bounds_valid)
                    state._root_overrides.insert_or_assign(entity._entity_guid, entity._streaming_settings);
            }
        }

        class SceneStreamingAuthoredStateCommand final : public IEditorCommand
        {
        public:
            SceneStreamingAuthoredStateCommand(Scene &scene, SceneStreamingAuthoredState before, SceneStreamingAuthoredState after)
                : _lifetime(scene.LifetimeReference()), _scene_guid(scene.AssetGuid()), _expected(before),
                  _before(std::move(before)), _after(std::move(after))
            {
            }

            EditorCommandResult Validate(EditorCommandContext &context) override
            {
                const auto lifetime = _lifetime.lock();
                Scene *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr || scene->AssetGuid() != _scene_guid || !SceneStreamingAuthoring::IsEditable(*scene) ||
                    (context._scene != nullptr && context._scene != scene))
                    return {false, "scene_streaming_conflict", "The original Scene is not an editable active Scene"};
                String error;
                SceneStreamingAuthoredState current;
                if (!SceneStreamingAuthoring::CaptureState(*scene, current, &error))
                    return {false, "scene_streaming_conflict", error};
                if (!SameState(current, _expected))
                    return {false, "scene_streaming_conflict", "Streaming authoring state changed before the command was applied"};
                return {true, {}, {}};
            }
            EditorCommandResult Execute(EditorCommandContext &) override { return Apply(_after); }
            EditorCommandResult Undo(EditorCommandContext &) override { return Apply(_before); }
            StringView Name() const override { return "SceneStreamingAuthoredState"; }

        private:
            EditorCommandResult Apply(const SceneStreamingAuthoredState &state)
            {
                const auto lifetime = _lifetime.lock();
                Scene *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr || scene->AssetGuid() != _scene_guid || !SceneStreamingAuthoring::IsEditable(*scene))
                    return {false, "scene_streaming_conflict", "The original Scene is not an editable active Scene"};
                String error;
                SceneStreamingAuthoredState current;
                if (!SceneStreamingAuthoring::CaptureState(*scene, current, &error))
                    return {false, "scene_streaming_conflict", error};
                if (!SameState(current, _expected))
                    return {false, "scene_streaming_conflict", "Streaming authoring state changed before the command was applied"};
                if (!SceneStreamingAuthoring::ApplyState(*scene, state, &error))
                    return {false, "scene_streaming_conflict", error};
                if (!SceneStreamingAuthoring::CaptureState(*scene, _expected, &error))
                    _expected = state;
                return {true, {}, {}};
            }

            std::weak_ptr<SceneManagement::SceneLifetimeReference> _lifetime;
            Guid _scene_guid;
            SceneStreamingAuthoredState _expected;
            SceneStreamingAuthoredState _before;
            SceneStreamingAuthoredState _after;
        };
    }

    bool SceneStreamingAuthoring::IsEditable(const Scene &scene, String *error)
    {
        if (SceneMgr::Get().ActiveScene() != &scene || SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating() ||
            scene.IsStreamingRuntime())
        {
            if (error != nullptr)
                *error = "Scene streaming authoring requires the active Edit Scene";
            return false;
        }
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::Capture(const Scene &scene, SceneAssetDocument &document, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        return EntitySerializer::BuildSceneDocument(scene, document, error);
    }

    bool SceneStreamingAuthoring::CaptureState(const Scene &scene, SceneStreamingAuthoredState &out_state, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        out_state._enabled = scene.StreamingEnabled();
        out_state._budget = scene.GetStreamingBudget();
        out_state._groups = scene.StreamingGroups();
        out_state._root_overrides = scene.StreamingSettings();
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::ResolveSelectionRoots(const Scene &scene, const Vector<Guid> &selection,
                                                        Vector<Guid> &out_roots, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        std::unordered_set<Guid, GuidHasher> roots;
        if (selection.empty())
            return SetError(error, "Select at least one entity before applying a streaming operation");
        else
        {
            for (const Guid &selected_guid : selection)
            {
                ECS::Entity entity = scene.FindEntity(selected_guid);
                if (selected_guid.IsEmpty())
                    return SetError(error, "Selected entity GUID is empty");
                if (!scene.IsValidEntity(entity) && scene.IsEditorStreaming())
                {
                    SceneAssetDocument document;
                    if (!EntitySerializer::BuildSceneDocument(scene, document, error, false))
                        return false;
                    HashMap<Guid, const SceneEntityDocument *, GuidHasher> rows;
                    rows.reserve(document._entities.size());
                    for (const auto &row : document._entities)
                        rows.emplace(row._entity_guid, &row);
                    const auto selected = rows.find(selected_guid);
                    if (selected == rows.end())
                        return SetError(error, std::format("Selected entity {} is not in the complete authoring document", selected_guid.ToString()));
                    Guid root_guid = selected_guid;
                    std::unordered_set<Guid, GuidHasher> visited;
                    while (true)
                    {
                        if (!visited.insert(root_guid).second)
                            return SetError(error, "Selected entity hierarchy contains a cycle");
                        const auto row = rows.find(root_guid);
                        if (row == rows.end() || !row->second->_has_hierarchy_component)
                            return SetError(error, "Selected entity has no stable hierarchy root");
                        const Guid parent_guid = row->second->_hierarchy_component._parent_guid;
                        if (parent_guid.IsEmpty())
                            break;
                        root_guid = parent_guid;
                    }
                    roots.insert(root_guid);
                    continue;
                }
                if (!scene.IsValidEntity(entity) || scene.IsSceneRoot(entity))
                    return SetError(error, std::format("Selected entity {} is not a valid streamable scene entity", selected_guid.ToString()));
                u32 guard = 0u;
                while (true)
                {
                    const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
                    if (hierarchy == nullptr || hierarchy->_parent == ECS::kInvalidEntity)
                        return SetError(error, std::format("Selected entity {} has no stable hierarchy root", selected_guid.ToString()));
                    if (hierarchy->_parent == scene.SceneRoot())
                        break;
                    entity = hierarchy->_parent;
                    if (!scene.IsValidEntity(entity) || ++guard > scene.EntityNum())
                        return SetError(error, std::format("Selected entity {} has an invalid hierarchy", selected_guid.ToString()));
                }
                const Guid *root_guid = scene.FindEntityGuid(entity);
                if (root_guid == nullptr || root_guid->IsEmpty())
                    return SetError(error, "Streaming root has no persistent GUID");
                roots.insert(*root_guid);
            }
        }
        out_roots.assign(roots.begin(), roots.end());
        std::sort(out_roots.begin(), out_roots.end(), [](const Guid &left, const Guid &right)
        { return left.ToString() < right.ToString(); });
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::DescribeRoots(const Scene &scene, const Vector<Guid> &selection,
                                                Vector<SceneStreamingRootView> &out_roots, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        SceneAssetDocument document;
        if (!EntitySerializer::BuildSceneDocument(scene, document, error, false))
            return false;
        Vector<Guid> normalized_roots;
        if (selection.empty())
        {
            for (const SceneEntityDocument &entity : document._entities)
            {
                if (entity._has_hierarchy_component && entity._hierarchy_component._parent_guid.IsEmpty())
                    normalized_roots.push_back(entity._entity_guid);
            }
        }
        else if (!ResolveSelectionRoots(scene, selection, normalized_roots, error))
        {
            return false;
        }
        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> entity_to_root;
        if (!SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, error))
            return false;
        std::unordered_set<Guid, GuidHasher> target_roots;
        if (!selection.empty())
        {
            target_roots.reserve(normalized_roots.size());
            for (const Guid &root_guid : normalized_roots)
                target_roots.insert(root_guid);
        }
        std::unordered_set<Guid, GuidHasher> skip_roots;
        bool has_bake_target = false;
        for (const auto &group : groups)
        {
            if (group._policy != EEntityStreamingPolicy::kDistance)
                continue;
            const bool selected_root = selection.empty() || target_roots.contains(group._root_guid);
            const bool loaded_root = !scene.IsEditorStreaming() || scene.IsValidEntity(scene.FindEntity(group._root_guid));
            if (!selected_root || !loaded_root)
            {
                skip_roots.insert(group._root_guid);
                continue;
            }
            has_bake_target = true;
        }
        String bounds_error;
        if (has_bake_target)
        {
            HashMap<Guid, AABB, GuidHasher> mesh_bounds;
            for (const auto &entity : document._entities)
            {
                if (!entity._has_static_mesh_component || entity._static_mesh_component._mesh_guid.empty())
                    continue;
                const ECS::Entity scene_entity = scene.FindEntity(entity._entity_guid);
                const auto *component = scene.GetRegister().GetComponent<ECS::StaticMeshComponent>(scene_entity);
                if (component == nullptr || component->_p_mesh == nullptr || component->_p_mesh->BoundBox().empty())
                    continue;
                AABB bounds = AABB::Infinity();
                for (const auto &submesh_bounds : component->_p_mesh->BoundBox())
                    AABB::Encapsulate(bounds, submesh_bounds);
                mesh_bounds.emplace(Guid(entity._static_mesh_component._mesh_guid), bounds);
            }
            SceneStreamingSystem::BakeBoundsOptions bake_options{};
            bake_options._skip_roots = &skip_roots;
            bake_options._stop_on_first_error = false;
            SceneStreamingSystem::BakeGroupBounds(document, groups, mesh_bounds, bake_options, &bounds_error);
        }

        HashMap<Guid, const SceneStreamingGroupDescriptor *, GuidHasher> descriptors;
        descriptors.reserve(groups.size());
        for (const auto &group : groups)
            descriptors.emplace(group._root_guid, &group);

        HashMap<Guid, const SceneStreamingConfigurationGroup *, GuidHasher> configurations;
        configurations.reserve(scene.StreamingGroups().size());
        for (const auto &group : scene.StreamingGroups())
            for (const Guid &root_guid : group._root_guids)
                configurations.emplace(root_guid, &group);

        Vector<SceneStreamingRootView> result;
        result.reserve(normalized_roots.size());
        for (const Guid &root_guid : normalized_roots)
        {
            const auto descriptor = descriptors.find(root_guid);
            if (descriptor == descriptors.end())
                return SetError(error, std::format("Streaming root {} is missing from the scene document", root_guid.ToString()));
            const auto &source = *descriptor->second;
            SceneStreamingRootView view;
            view._root_guid = root_guid;
            view._name = source._name;
            view._entity_count = static_cast<u32>(source._document_indices.size());
            view._effective_policy = source._policy;
            view._policy_source = source._policy_source;
            view._policy_reason = source._policy_reason;
            view._load_distance = source._load_distance;
            view._unload_distance = source._unload_distance;
            view._world_bounds = source._world_bounds;
            view._bounds_valid = source._bounds_valid;
            if (view._effective_policy == EEntityStreamingPolicy::kDistance && !view._bounds_valid && view._policy_reason.empty())
                view._policy_reason = bounds_error.empty() ? "Distance policy requires baked static mesh bounds" : bounds_error;
            if (const auto override = scene.StreamingSettings().find(root_guid); override != scene.StreamingSettings().end())
            {
                view._override = override->second;
                view._has_override = override->second.Policy() != EEntityStreamingPolicy::kInherit ||
                    !override->second._use_scene_distances;
            }
            if (const auto group = configurations.find(root_guid); group != configurations.end())
            {
                view._configuration_group_guid = group->second->_guid;
                view._configuration_group_name = group->second->_name;
            }
            result.push_back(std::move(view));
        }
        out_roots = std::move(result);
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::ValidateConfigurationGroups(const Scene &scene,
                                                               const Vector<SceneStreamingConfigurationGroup> &groups,
                                                               String *error, const SceneStreamingBudget *budget)
    {
        if (!IsEditable(scene, error))
            return false;
        SceneAssetDocument document;
        if (!EntitySerializer::BuildSceneDocument(scene, document, error, false))
            return false;
        HashMap<Guid, size_t, GuidHasher> document_indices;
        document_indices.reserve(document._entities.size());
        for (size_t index = 0u; index < document._entities.size(); ++index)
            document_indices.emplace(document._entities[index]._entity_guid, index);
        const SceneStreamingBudget &effective_budget = budget != nullptr ? *budget : scene.GetStreamingBudget();
        std::unordered_set<Guid, GuidHasher> group_guids;
        std::unordered_set<Guid, GuidHasher> assigned_roots;
        std::unordered_set<String> normalized_names;
        for (const auto &group : groups)
        {
            String normalized_name = group._name;
            std::transform(normalized_name.begin(), normalized_name.end(), normalized_name.begin(),
                           [](unsigned char value) { return static_cast<char>(std::tolower(value)); });
            if (group._guid.IsEmpty() || !group_guids.insert(group._guid).second)
                return SetError(error, "Configuration groups require unique nonempty GUIDs");
            if (group._name.empty() || group._name.size() > 128u ||
                !normalized_names.insert(normalized_name).second)
                return SetError(error, "Configuration group names must be nonempty, unique, and at most 128 characters");
            if (group._settings.Policy() > EEntityStreamingPolicy::kInherit ||
                !std::isfinite(group._settings._load_distance) || !std::isfinite(group._settings._unload_distance) ||
                group._settings._load_distance < 0.0f || group._settings._unload_distance < 0.0f)
                return SetError(error, std::format("Configuration group {} has an invalid policy or distance range", group._name));
            const bool distance_policy = group._settings.Policy() == EEntityStreamingPolicy::kDistance ||
                (group._settings.Policy() == EEntityStreamingPolicy::kInherit &&
                 effective_budget._default_policy == static_cast<u8>(EEntityStreamingPolicy::kDistance));
            const f32 load_distance = group._settings._use_scene_distances
                ? effective_budget._default_load_distance : group._settings._load_distance;
            const f32 unload_distance = group._settings._use_scene_distances
                ? effective_budget._default_unload_distance : group._settings._unload_distance;
            if (distance_policy && unload_distance <= load_distance)
                return SetError(error, std::format("Configuration group {} requires unload distance > load distance", group._name));
            for (const Guid &root_guid : group._root_guids)
            {
                if (root_guid.IsEmpty() || !assigned_roots.insert(root_guid).second)
                    return SetError(error, std::format("Root {} is empty or assigned to multiple configuration groups", root_guid.ToString()));
                const auto found = document_indices.find(root_guid);
                if (found == document_indices.end())
                    return SetError(error, std::format("Configuration group {} references a missing root {}",
                                                       group._name, root_guid.ToString()));
                const auto &row = document._entities[found->second];
                if (!row._has_hierarchy_component || !row._hierarchy_component._parent_guid.IsEmpty())
                    return SetError(error, std::format("Configuration group {} references a missing or non-root entity {}",
                                                        group._name, root_guid.ToString()));
            }
        }
        if (error != nullptr)
            error->clear();
        return true;
    }

    std::unique_ptr<IEditorCommand> SceneStreamingAuthoring::MakeNativeStateCommand(
        Scene &scene, const SceneStreamingAuthoredState &before, const SceneStreamingAuthoredState &after, String *error)
    {
        if (!IsEditable(scene, error))
            return nullptr;
        SceneStreamingAuthoredState current;
        if (!CaptureState(scene, current, error) || !SameState(current, before))
        {
            if (error != nullptr && error->empty())
                *error = "Streaming authoring state changed before the command was created";
            return nullptr;
        }
        if (SameState(before, after))
        {
            if (error != nullptr)
                error->clear();
            return nullptr;
        }
        SceneAssetDocument candidate;
        if (!BuildCandidateDocument(scene, after, candidate, error))
            return nullptr;
        SceneStreamingAuthoredState canonical_after = after;
        PreserveBakedRootSettings(candidate, canonical_after);
        return std::make_unique<SceneStreamingAuthoredStateCommand>(scene, before, std::move(canonical_after));
    }

    bool SceneStreamingAuthoring::ApplyState(Scene &scene, const SceneStreamingAuthoredState &state, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        SceneAssetDocument candidate;
        if (!BuildCandidateDocument(scene, state, candidate, error))
            return false;
        SceneStreamingAuthoredState canonical_state = state;
        PreserveBakedRootSettings(candidate, canonical_state);
        SceneStreamingAuthoredState current;
        current._enabled = scene.StreamingEnabled();
        current._budget = scene.GetStreamingBudget();
        current._groups = scene.StreamingGroups();
        current._root_overrides = scene.StreamingSettings();
        if (SameState(current, canonical_state))
        {
            if (error != nullptr)
                error->clear();
            return true;
        }

        if (!scene.SetStreamingAuthoringSettings(canonical_state._enabled, canonical_state._budget, error) ||
            !scene.SetStreamingGroups(canonical_state._groups, error))
            return false;
        Vector<Guid> old_roots;
        old_roots.reserve(current._root_overrides.size());
        for (const auto &[root_guid, settings] : current._root_overrides)
        {
            (void)settings;
            old_roots.push_back(root_guid);
        }
        for (const Guid &root_guid : old_roots)
        {
            if (!canonical_state._root_overrides.contains(root_guid) && !scene.ClearEntityStreamingSettings(root_guid))
            {
                if (error != nullptr)
                    *error = std::format("Failed to clear streaming override {}", root_guid.ToString());
                return false;
            }
        }
        for (const auto &[root_guid, settings] : canonical_state._root_overrides)
        {
            const auto found = current._root_overrides.find(root_guid);
            if (found == current._root_overrides.end() || !SameSettings(found->second, settings))
            {
                if (!scene.SetEntityStreamingSettings(root_guid, settings))
                {
                    if (error != nullptr)
                        *error = std::format("Failed to apply streaming override {}", root_guid.ToString());
                    return false;
                }
            }
        }
        if (scene.IsEditorStreaming() && !SceneMgr::Get().ReconfigureEditorStreaming(scene, candidate, error))
            return false;
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::BuildGroups(const Scene &scene, Vector<SceneStreamingGroupDescriptor> &groups,
                                               HashMap<Guid, Guid, GuidHasher> &entity_to_root, String *error)
    {
        SceneAssetDocument document;
        if (!Capture(scene, document, error))
            return false;
        return SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, error);
    }

    bool SceneStreamingAuthoring::Validate(const Scene &scene, String *error)
    {
        SceneAssetDocument document;
        if (!Capture(scene, document, error))
            return false;
        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> entity_to_root;
        if (!SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, error))
            return false;
        return SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, error);
    }

    bool SceneStreamingAuthoring::ApplySceneSettings(Scene &scene, bool enabled, const SceneStreamingBudget &budget,
                                                       String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        if (!scene.SetStreamingAuthoringSettings(enabled, budget, error))
        {
            if (error != nullptr)
                *error = "Streaming budget is invalid or Scene rejected the settings update";
            return false;
        }
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::ApplyGroups(Scene &scene, const Vector<SceneStreamingConfigurationGroup> &groups, String *error)
    {
        if (!ValidateConfigurationGroups(scene, groups, error))
            return false;
        return scene.SetStreamingGroups(groups, error);
    }

    bool SceneStreamingAuthoring::ApplyRootOverrides(Scene &scene, const Vector<Guid> &root_guids,
                                                      const EntityStreamingSettings &settings, String *error)
    {
        if (root_guids.empty())
            return SetError(error, "Select at least one streaming root");
        Vector<Guid> normalized_roots;
        if (!ResolveSelectionRoots(scene, root_guids, normalized_roots, error))
            return false;
        SceneStreamingAuthoredState state;
        if (!CaptureState(scene, state, error))
            return false;
        for (const Guid &root_guid : normalized_roots)
        {
            if (settings.Policy() == EEntityStreamingPolicy::kInherit)
            {
                EntityStreamingSettings inherited;
                inherited._policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
                inherited._use_scene_distances = true;
                const auto existing = state._root_overrides.find(root_guid);
                if (existing != state._root_overrides.end() && existing->second._bounds_valid)
                {
                    inherited._world_bounds_min = existing->second._world_bounds_min;
                    inherited._world_bounds_max = existing->second._world_bounds_max;
                    inherited._bounds_valid = true;
                    state._root_overrides.insert_or_assign(root_guid, inherited);
                }
                else
                    state._root_overrides.erase(root_guid);
                continue;
            }
            EntityStreamingSettings candidate = settings;
            const auto existing = state._root_overrides.find(root_guid);
            if (existing != state._root_overrides.end())
            {
                candidate._world_bounds_min = existing->second._world_bounds_min;
                candidate._world_bounds_max = existing->second._world_bounds_max;
                candidate._bounds_valid = existing->second._bounds_valid;
            }
            if (candidate.Policy() == EEntityStreamingPolicy::kInherit && !candidate._bounds_valid)
            {
                state._root_overrides.erase(root_guid);
                continue;
            }
            state._root_overrides.insert_or_assign(root_guid, candidate);
        }
        return ApplyState(scene, state, error);
    }

    bool SceneStreamingAuthoring::ApplyPolicyPatch(Scene &scene, const Vector<Guid> &root_guids,
                                                    const SceneStreamingPolicyPatch &patch, String *error)
    {
        if (root_guids.empty())
            return SetError(error, "Select at least one streaming root");
        if (!patch._policy.has_value() && !patch._load_distance.has_value() && !patch._unload_distance.has_value() &&
            !patch._use_scene_distances.has_value())
            return SetError(error, "Streaming policy patch does not change any fields");
        Vector<Guid> normalized_roots;
        if (!ResolveSelectionRoots(scene, root_guids, normalized_roots, error))
            return false;
        if (patch._load_distance.has_value() && (!std::isfinite(*patch._load_distance) || *patch._load_distance < 0.0f))
            return SetError(error, "load_distance must be finite and nonnegative");
        if (patch._unload_distance.has_value() && (!std::isfinite(*patch._unload_distance) || *patch._unload_distance < 0.0f))
            return SetError(error, "unload_distance must be finite and nonnegative");

        SceneStreamingAuthoredState state;
        if (!CaptureState(scene, state, error))
            return false;
        for (const Guid &root_guid : normalized_roots)
        {
            auto found = state._root_overrides.find(root_guid);
            EntityStreamingSettings settings = found != state._root_overrides.end()
                ? found->second : EntityStreamingSettings{};
            if (patch._policy.has_value())
                settings._policy = static_cast<u8>(*patch._policy);
            if (patch._load_distance.has_value())
                settings._load_distance = *patch._load_distance;
            if (patch._unload_distance.has_value())
                settings._unload_distance = *patch._unload_distance;
            if (patch._use_scene_distances.has_value())
                settings._use_scene_distances = *patch._use_scene_distances;
            else if (patch._load_distance.has_value() || patch._unload_distance.has_value())
                settings._use_scene_distances = false;

            if (patch._policy.has_value() && *patch._policy == EEntityStreamingPolicy::kInherit &&
                !patch._load_distance.has_value() && !patch._unload_distance.has_value() && !patch._use_scene_distances.has_value())
            {
                if (settings._bounds_valid)
                {
                    EntityStreamingSettings inherited;
                    inherited._policy = static_cast<u8>(EEntityStreamingPolicy::kInherit);
                    inherited._use_scene_distances = true;
                    inherited._world_bounds_min = settings._world_bounds_min;
                    inherited._world_bounds_max = settings._world_bounds_max;
                    inherited._bounds_valid = true;
                    state._root_overrides.insert_or_assign(root_guid, inherited);
                }
                else
                    state._root_overrides.erase(root_guid);
                continue;
            }

            if (!patch._policy.has_value() && !patch._load_distance.has_value() && !patch._unload_distance.has_value() &&
                !patch._use_scene_distances.has_value())
                continue;
            if (!patch._policy.has_value() && (patch._load_distance.has_value() || patch._unload_distance.has_value()))
                settings._policy = static_cast<u8>(EEntityStreamingPolicy::kDistance);
            if (settings.Policy() == EEntityStreamingPolicy::kDistance)
            {
                const f32 load_distance = settings._use_scene_distances
                    ? scene.GetStreamingBudget()._default_load_distance : settings._load_distance;
                const f32 unload_distance = settings._use_scene_distances
                    ? scene.GetStreamingBudget()._default_unload_distance : settings._unload_distance;
                if (unload_distance <= load_distance)
                    return SetError(error, std::format("Root {} requires unload_distance > load_distance", root_guid.ToString()));
            }
            state._root_overrides.insert_or_assign(root_guid, settings);
        }
        return ApplyState(scene, state, error);
    }

    bool SceneStreamingAuthoring::ApplyGroupSettings(Scene &scene, const Guid &entity_guid,
                                                       const EntityStreamingSettings &settings, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        if (entity_guid.IsEmpty() || !scene.HasEntityGuid(entity_guid))
        {
            if (error != nullptr)
                *error = "Streaming group entity GUID is missing from the active Scene";
            return false;
        }

        const ECS::Entity entity = scene.FindEntity(entity_guid);
        const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
        if (!scene.IsValidEntity(entity) || hierarchy == nullptr || hierarchy->_parent != scene.SceneRoot())
        {
            if (error != nullptr)
                *error = "Streaming policy can only be authored on a group root; child entities inherit their group settings";
            return false;
        }
        const bool use_scene_distances = settings._use_scene_distances;
        const f32 load_distance = use_scene_distances ? scene.GetStreamingBudget()._default_load_distance : settings._load_distance;
        const f32 unload_distance = use_scene_distances ? scene.GetStreamingBudget()._default_unload_distance : settings._unload_distance;
        if (settings.Policy() > EEntityStreamingPolicy::kManual || !std::isfinite(settings._load_distance) ||
            !std::isfinite(settings._unload_distance) || settings._load_distance < 0.0f ||
            settings._unload_distance < 0.0f ||
            (settings.Policy() == EEntityStreamingPolicy::kDistance && unload_distance <= load_distance))
        {
            if (error != nullptr)
                *error = "Streaming policy or distance range is invalid";
            return false;
        }
        if (!scene.SetEntityStreamingSettings(entity_guid, settings))
        {
            if (error != nullptr)
                *error = "Scene rejected the streaming settings update";
            return false;
        }
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::ClearGroupSettings(Scene &scene, const Guid &entity_guid, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        const ECS::Entity entity = scene.FindEntity(entity_guid);
        const auto *hierarchy = scene.GetRegister().GetComponent<ECS::CHierarchy>(entity);
        if (!scene.IsValidEntity(entity) || hierarchy == nullptr || hierarchy->_parent != scene.SceneRoot())
        {
            if (error != nullptr)
                *error = "Streaming settings can only be cleared on a group root";
            return false;
        }
        if (!scene.ClearEntityStreamingSettings(entity_guid))
        {
            if (error != nullptr)
                *error = "Scene rejected the streaming settings clear";
            return false;
        }
        if (error != nullptr)
            error->clear();
        return true;
    }

    bool SceneStreamingAuthoring::ApplyGroupSnapshot(Scene &scene, const Guid &entity_guid,
                                                       const std::optional<EntityStreamingSettings> &settings, String *error)
    {
        return settings ? ApplyGroupSettings(scene, entity_guid, *settings, error) : ClearGroupSettings(scene, entity_guid, error);
    }

    bool SceneStreamingAuthoring::BuildBounds(const Scene &scene, const Guid &root_guid,
                                               HashMap<Guid, EntityStreamingSettings, GuidHasher> &out_settings, String *error)
    {
        if (!IsEditable(scene, error))
            return false;
        SceneAssetDocument document;
        if (!EntitySerializer::BuildSceneDocument(scene, document, error))
            return false;
        const bool bounds_were_baked = scene.StreamingEnabled();
        document._streaming_enabled = true;

        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> entity_to_root;
        if (!SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, error))
            return false;
        if (!bounds_were_baked || scene.IsEditorStreaming())
        {
            std::unordered_set<Guid, GuidHasher> skip_roots;
            bool has_bake_target = false;
            for (const auto &group : groups)
            {
                if (group._policy != EEntityStreamingPolicy::kDistance)
                    continue;
                if (!root_guid.IsEmpty() && group._root_guid != root_guid)
                {
                    skip_roots.insert(group._root_guid);
                    continue;
                }
                const bool loaded = scene.IsValidEntity(scene.FindEntity(group._root_guid));
                if (!loaded && scene.IsEditorStreaming() && group._root_guid == root_guid)
                    return SetError(error, "Load this Distance root in the Editor before rebuilding its bounds");
                if (!loaded && scene.IsEditorStreaming() && group._bounds_valid)
                {
                    skip_roots.insert(group._root_guid);
                    continue;
                }
                has_bake_target = true;
            }
            if (has_bake_target)
            {
                HashMap<Guid, AABB, GuidHasher> mesh_bounds;
                for (const auto &row : document._entities)
                {
                    if (!row._has_static_mesh_component || row._static_mesh_component._mesh_guid.empty())
                        continue;
                    const ECS::Entity entity = scene.FindEntity(row._entity_guid);
                    const auto *component = scene.GetRegister().GetComponent<ECS::StaticMeshComponent>(entity);
                    if (component == nullptr || !component->_p_mesh || component->_p_mesh->BoundBox().empty())
                        continue;
                    AABB bounds = AABB::Infinity();
                    for (const auto &submesh_bounds : component->_p_mesh->BoundBox())
                        AABB::Encapsulate(bounds, submesh_bounds);
                    mesh_bounds.emplace(Guid(row._static_mesh_component._mesh_guid), bounds);
                }
                SceneStreamingSystem::BakeBoundsOptions bake_options{};
                bake_options._skip_roots = &skip_roots;
                bake_options._stop_on_first_error = true;
                if (!SceneStreamingSystem::BakeGroupBounds(document, groups, mesh_bounds, bake_options, error))
                    return false;
            }
        }

        bool found_root = false;
        HashMap<Guid, EntityStreamingSettings, GuidHasher> candidate_settings;
        for (const auto &group : groups)
        {
            if (group._policy != EEntityStreamingPolicy::kDistance || (!root_guid.IsEmpty() && group._root_guid != root_guid))
                continue;
            found_root = true;
            EntityStreamingSettings settings;
            const auto settings_it = scene.StreamingSettings().find(group._root_guid);
            if (settings_it != scene.StreamingSettings().end())
                settings = settings_it->second;
            settings._world_bounds_min = group._world_bounds._min;
            settings._world_bounds_max = group._world_bounds._max;
            settings._bounds_valid = group._bounds_valid;
            candidate_settings.emplace(group._root_guid, settings);
        }
        if (!found_root && error != nullptr)
            *error = std::format("Streaming group {} is not a Distance group", root_guid.ToString());
        if (found_root)
        {
            out_settings = std::move(candidate_settings);
            if (error != nullptr)
                error->clear();
        }
        return found_root;
    }

    bool SceneStreamingAuthoring::RebuildBounds(Scene &scene, const Guid &root_guid, String *error)
    {
        HashMap<Guid, EntityStreamingSettings, GuidHasher> settings;
        if (!BuildBounds(scene, root_guid, settings, error))
            return false;
        for (const auto &[guid, value] : settings)
        {
            if (!scene.SetEntityStreamingSettings(guid, value))
            {
                if (error != nullptr)
                    *error = std::format("Scene rejected bounds update for group {}", guid.ToString());
                return false;
            }
        }
        return true;
    }
}
