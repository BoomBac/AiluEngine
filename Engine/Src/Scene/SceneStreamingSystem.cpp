#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/AnimationComponents.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "Scene/SceneStreamingSystem.h"
#include "Scene/Scene.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Framework/Math/Transform.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Objects/Object.h"
#include "Objects/Type.h"

#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

namespace Ailu::SceneManagement
{
    using Render::Material;
    using Render::Mesh;

    namespace
    {
        f32 DistanceSquared(const Vector3f &point, const AABB &bounds)
        {
            f32 result = 0.0f;
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                const f32 value = point.data[axis];
                const f32 delta = value < bounds._min.data[axis] ? bounds._min.data[axis] - value :
                                  value > bounds._max.data[axis] ? value - bounds._max.data[axis] : 0.0f;
                result += delta * delta;
            }
            return result;
        }
    }

    bool SceneStreamingSystem::ValidateBudget(const SceneStreamingBudget &budget, String *error)
    {
        const bool valid = budget._default_policy <= static_cast<u8>(EEntityStreamingPolicy::kManual) &&
                           budget._max_concurrent_groups > 0u && budget._max_entity_creations_per_frame > 0u &&
                           budget._max_entity_destructions_per_frame > 0u && std::isfinite(budget._integration_budget_ms) &&
                           budget._integration_budget_ms >= 0.0f && std::isfinite(budget._scan_interval_seconds) &&
                           budget._scan_interval_seconds >= 0.0f && std::isfinite(budget._default_load_distance) &&
                           std::isfinite(budget._default_unload_distance) && budget._default_load_distance >= 0.0f &&
                           budget._default_unload_distance > budget._default_load_distance;
        if (!valid && error)
            *error = "Streaming policy must be valid; counts must be positive; time/scan/load distance finite and nonnegative; unload distance must exceed load distance";
        return valid;
    }

    bool SceneStreamingSystem::SetBudget(const SceneStreamingBudget &budget)
    {
        CheckOwner();
        if (_stopped || !ValidateBudget(budget))
            return false;
        // Policy changes alter the resolved policy graph; only authoring/scene recreation may apply them.
        if (budget._default_policy != _budget._default_policy)
            return false;
        _budget = budget;
        for (auto &group : _groups)
        {
            if (group._descriptor._use_scene_distances)
            {
                group._descriptor._load_distance = budget._default_load_distance;
                group._descriptor._unload_distance = std::max(budget._default_unload_distance, _minimum_unload_distance);
                if (group._descriptor._unload_distance <= group._descriptor._load_distance)
                    group._descriptor._unload_distance = std::nextafter(group._descriptor._load_distance,
                                                                         std::numeric_limits<f32>::infinity());
            }
        }
        _scan_elapsed = budget._scan_interval_seconds;
        return true;
    }

    SceneStreamingSystem::SceneStreamingSystem(AssetSystem &assets, std::weak_ptr<SceneLifetimeReference> scene_lifetime,
                                               Vector<SceneStreamingGroupDescriptor> groups,
                                               HashMap<Guid, Guid, GuidHasher> entity_to_root, SceneStreamingBudget budget)
        : _assets(assets), _scene_lifetime(std::move(scene_lifetime)), _owner_thread(std::this_thread::get_id()),
          _entity_to_root(std::move(entity_to_root)), _budget(budget)
    {
        if (!ValidateBudget(_budget))
            throw std::invalid_argument("Invalid Scene streaming budget");
        _groups.reserve(groups.size());
        for (auto &descriptor : groups)
        {
            if (descriptor._root_guid.IsEmpty() || _root_to_index.contains(descriptor._root_guid))
                throw std::invalid_argument("SceneStreamingSystem requires unique non-empty group root GUIDs");
            const size_t index = _groups.size();
            _root_to_index.emplace(descriptor._root_guid, index);
            if (descriptor._document_indices.empty())
                throw std::invalid_argument("SceneStreamingSystem group has no document entities");
            if (descriptor._policy == EEntityStreamingPolicy::kDistance &&
                (!descriptor._bounds_valid || !std::isfinite(descriptor._load_distance) || !std::isfinite(descriptor._unload_distance) ||
                 descriptor._load_distance < 0.0f || descriptor._unload_distance <= descriptor._load_distance))
                throw std::invalid_argument("Distance streaming group has invalid baked bounds or hysteresis distances");
            GroupState state;
            state._descriptor = std::move(descriptor);
            for (const Guid &entity_guid : state._descriptor._entity_guids)
                _entity_to_root.emplace(entity_guid, state._descriptor._root_guid);
            if (state._descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded)
            {
                state._state = EEntityStreamingState::kQueued;
                state._request_generation = 1u;
                ++_generation;
            }
            _groups.push_back(std::move(state));
        }
        for (const auto &group : _groups)
            _entity_to_root.emplace(group._descriptor._root_guid, group._descriptor._root_guid);
    }

    SceneStreamingSystem::~SceneStreamingSystem()
    {
        Stop();
    }

    void SceneStreamingSystem::CheckOwner() const
    {
        if (std::this_thread::get_id() != _owner_thread)
            throw std::logic_error("SceneStreamingSystem is owner-thread-only");
    }

    bool SceneStreamingSystem::IsSceneAlive() const
    {
        const auto lifetime = _scene_lifetime.lock();
        return lifetime && lifetime->_scene != nullptr;
    }

    SceneStreamingSystem::GroupState *SceneStreamingSystem::FindGroup(const Guid &entity_guid)
    {
        auto root = _entity_to_root.find(entity_guid);
        const Guid &root_guid = root == _entity_to_root.end() ? entity_guid : root->second;
        const auto found = _root_to_index.find(root_guid);
        return found == _root_to_index.end() ? nullptr : &_groups[found->second];
    }

    const SceneStreamingSystem::GroupState *SceneStreamingSystem::FindGroup(const Guid &entity_guid) const
    {
        auto root = _entity_to_root.find(entity_guid);
        const Guid &root_guid = root == _entity_to_root.end() ? entity_guid : root->second;
        const auto found = _root_to_index.find(root_guid);
        return found == _root_to_index.end() ? nullptr : &_groups[found->second];
    }

    StreamingRequest SceneStreamingSystem::RequestLoad(const Guid &entity_guid)
    {
        CheckOwner();
        if (_stopped || !IsSceneAlive())
            return {};
        GroupState *group = FindGroup(entity_guid);
        if (group == nullptr || group->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded)
            return {};
        if (_next_request_id == 0u || _next_request_id == std::numeric_limits<u64>::max())
            throw std::overflow_error("Scene streaming request token exhausted");
        const u64 id = _next_request_id++;
        _requests.emplace(id, RequestOwner{group->_descriptor._root_guid});
        ++group->_manual_request_count;
        group->_error.clear();
        if (group->_state == EEntityStreamingState::kFailed)
        {
            group->_state = EEntityStreamingState::kUnloaded;
            ++_generation;
        }
        UpdateDesired(*group);
        return {id, _request_owner};
    }

    void SceneStreamingSystem::ReleaseRequest(StreamingRequest request)
    {
        CheckOwner();
        const bool same_owner = !request._owner.owner_before(_request_owner) && !_request_owner.owner_before(request._owner);
        if (!same_owner)
            return;
        const auto owner = _requests.find(request._id);
        if (!request || owner == _requests.end())
            return;
        GroupState *group = FindGroup(owner->second._root_guid);
        if (group != nullptr && group->_manual_request_count > 0u)
        {
            --group->_manual_request_count;
            UpdateDesired(*group);
        }
        _requests.erase(owner);
    }

    bool SceneStreamingSystem::Retry(const Guid &entity_guid)
    {
        CheckOwner();
        GroupState *group = FindGroup(entity_guid);
        if (_stopped || group == nullptr || group->_state != EEntityStreamingState::kFailed)
            return false;
        group->_error.clear();
        group->_state = EEntityStreamingState::kUnloaded;
        ++_generation;
        UpdateDesired(*group);
        return group->_state != EEntityStreamingState::kFailed;
    }

    void SceneStreamingSystem::SetSourcePosition(const Vector3f &position)
    {
        CheckOwner();
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
            return;
        const bool had_source = _has_source;
        _source_position = position;
        _has_source = true;
        if (!had_source)
            _scan_elapsed = _budget._scan_interval_seconds;
    }

    void SceneStreamingSystem::SetMinimumUnloadDistance(f32 distance)
    {
        CheckOwner();
        if (!std::isfinite(distance) || distance < 0.0f)
            throw std::invalid_argument("Editor streaming unload distance must be finite and nonnegative");
        _minimum_unload_distance = distance;
        for (auto &group : _groups)
        {
            if (group._descriptor._policy != EEntityStreamingPolicy::kDistance)
                continue;
            group._descriptor._unload_distance = std::max(group._descriptor._unload_distance, distance);
            if (group._descriptor._unload_distance <= group._descriptor._load_distance)
                group._descriptor._unload_distance = std::nextafter(group._descriptor._load_distance,
                                                                     std::numeric_limits<f32>::infinity());
        }
    }

    void SceneStreamingSystem::ClearSource()
    {
        CheckOwner();
        _has_source = false;
        if (_has_source_override)
            return;
        for (auto &group : _groups)
        {
            if (group._descriptor._policy == EEntityStreamingPolicy::kDistance)
            {
                group._distance_desired = false;
                UpdateDesired(group);
            }
        }
    }

    void SceneStreamingSystem::SetSourceOverride(const Vector3f &position)
    {
        CheckOwner();
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
            return;
        _source_override = position;
        _has_source_override = true;
        ++_source_override_revision;
        _scan_elapsed = _budget._scan_interval_seconds;
    }

    void SceneStreamingSystem::ClearSourceOverride()
    {
        CheckOwner();
        _has_source_override = false;
        ++_source_override_revision;
        _scan_elapsed = _budget._scan_interval_seconds;
        if (!_has_source)
            ClearSource();
    }

    void SceneStreamingSystem::UpdateDesired(GroupState &group)
    {
        const bool desired = group._descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || group._manual_request_count > 0u ||
                             (group._descriptor._policy == EEntityStreamingPolicy::kDistance && group._distance_desired);
        if (desired)
        {
            if (group._state == EEntityStreamingState::kUnloaded)
            {
                group._state = EEntityStreamingState::kQueued;
                group._error.clear();
                ++group._request_generation;
                ++_generation;
            }
            else if (group._state == EEntityStreamingState::kUnloading)
            {
                // A submitted Scene::RemoveObject is irrevocable. Wait for actual deletion, then queue a new generation.
            }
            return;
        }
        if (group._state == EEntityStreamingState::kQueued || group._state == EEntityStreamingState::kLoading ||
            group._state == EEntityStreamingState::kReady)
        {
            ++group._request_generation;
            CancelPending(group);
            group._state = EEntityStreamingState::kUnloaded;
            ++_generation;
        }
    }

    void SceneStreamingSystem::CancelPending(GroupState &group)
    {
        for (const auto &dependency : group._tickets)
        {
            const AssetLoadTicket ticket = dependency._ticket;
            const AssetLoadStatus status = _assets.QueryLoad(ticket);
            if (!status.IsTerminal())
                _assets.CancelLoad(ticket);
            _assets.ReleaseLoad(ticket);
        }
        group._tickets.clear();
        group._prepared_assets.reset();
        group._asset_revisions.clear();
    }

    bool SceneStreamingSystem::BeginLoading(GroupState &group)
    {
        group._asset_revisions.clear();
        auto prepared = MakeRef<ResolvedAssetSet>();
        std::unordered_set<Guid, GuidHasher> seen;
        auto add_dependency = [&](const Guid &authored_guid, StringView expected_type, bool allow_unresolved, StringView origin) -> bool
        {
            if (authored_guid.IsEmpty())
                return true;
            const auto authored_record = _assets.Database().Find(authored_guid);
            if (!authored_record)
            {
                if (allow_unresolved)
                {
                    prepared->_allowed_unresolved.push_back(authored_guid);
                    return true;
                }
                group._error = "Required entity dependency is unavailable at " + String(origin) + ": " + authored_guid.ToString();
                return false;
            }
            const Guid canonical_guid = authored_record->_guid;
            if (canonical_guid.IsEmpty())
            {
                if (allow_unresolved)
                    prepared->_allowed_unresolved.push_back(authored_guid);
                return true;
            }
            if (authored_guid != canonical_guid)
                prepared->_binding_aliases.emplace(authored_guid, canonical_guid);
            if (!seen.insert(canonical_guid).second)
            {
                for (auto &dependency : group._tickets)
                {
                    if (dependency._ticket._guid == canonical_guid)
                        dependency._allow_unresolved = dependency._allow_unresolved && allow_unresolved;
                }
                const auto canonical_snapshot = std::find_if(prepared->_snapshots.begin(), prepared->_snapshots.end(),
                    [&](const AssetDependencySnapshot &entry) { return entry._guid == canonical_guid; });
                if (canonical_snapshot != prepared->_snapshots.end() && authored_guid != canonical_guid)
                    prepared->_snapshots.push_back({authored_guid, canonical_snapshot->_object});
                return true;
            }
            const auto record = _assets.Database().Find(canonical_guid);
            if (!record || record->_type == nullptr)
            {
                if (allow_unresolved)
                {
                    prepared->_allowed_unresolved.push_back(authored_guid);
                    return true;
                }
                group._error = "Required entity dependency type is unavailable at " + String(origin);
                return false;
            }
            bool compatible = expected_type.empty();
            for (const Type *type = record->_type; type; type = type->BaseType())
            {
                const String type_name = type->FullName();
                compatible = compatible || type_name == expected_type || type_name.ends_with("::" + String(expected_type));
            }
            if (!compatible)
            {
                if (allow_unresolved)
                {
                    prepared->_allowed_unresolved.push_back(authored_guid);
                    return true;
                }
                group._error = "Required entity dependency type mismatch at " + String(origin) + ": " + authored_guid.ToString();
                return false;
            }
            AssetReferenceBinding binding = _assets.BindAssetReference(canonical_guid, EAssetPinReason::kDependency);
            if (!binding._pin || !binding._handle.IsValid())
            {
                if (allow_unresolved)
                {
                    prepared->_allowed_unresolved.push_back(authored_guid);
                    return true;
                }
                group._error = "Could not pin required entity dependency at " + String(origin) + ": " + authored_guid.ToString();
                return false;
            }
            prepared->_bindings.push_back(binding);
            auto current = _assets.GetHandle<Object>(canonical_guid).ResolveMutableSnapshot();
            if (current)
            {
                group._asset_revisions[canonical_guid] = binding._handle.GetRevision();
                AddSnapshot(*prepared, authored_guid, canonical_guid, std::move(current));
                return true;
            }
            const AssetLoadTicket ticket = _assets.RequestLoad(canonical_guid, record->_type);
            if (!ticket)
            {
                if (allow_unresolved)
                {
                    prepared->_allowed_unresolved.push_back(authored_guid);
                    return true;
                }
                group._error = "Could not request required entity dependency at " + String(origin) + ": " + authored_guid.ToString();
                return false;
            }
            group._tickets.push_back({ticket, authored_guid, allow_unresolved});
            return true;
        };
        if (!group._descriptor._required_references.empty())
        {
            for (const AssetReference &reference : group._descriptor._required_references)
            {
                if (reference._kind != EAssetReferenceKind::kRuntimeRequired)
                    continue;
                if (!add_dependency(reference._guid, reference._expected_type, reference._allow_unresolved, reference._origin_field))
                {
                    CancelPending(group);
                    group._state = EEntityStreamingState::kFailed;
                    ++_generation;
                    return false;
                }
            }
        }
        else
        {
            for (const Guid &dependency : group._descriptor._required_dependencies)
            {
                if (!add_dependency(dependency, {}, false, "entity document"))
                {
                    CancelPending(group);
                    group._state = EEntityStreamingState::kFailed;
                    ++_generation;
                    return false;
                }
            }
        }
        group._prepared_assets = std::move(prepared);
        group._state = EEntityStreamingState::kLoading;
        group._error.clear();
        return true;
    }

    void SceneStreamingSystem::AddSnapshot(ResolvedAssetSet &assets, const Guid &authored_guid, const Guid &canonical_guid,
                                           Ref<Object> object)
    {
        if (!object)
            return;
        auto upsert = [&](const Guid &guid)
        {
            auto found = std::find_if(assets._snapshots.begin(), assets._snapshots.end(),
                                      [&](const AssetDependencySnapshot &entry) { return entry._guid == guid; });
            if (found == assets._snapshots.end())
                assets._snapshots.push_back({guid, object});
            else
                found->_object = object;
        };
        upsert(authored_guid);
        if (authored_guid != canonical_guid)
            upsert(canonical_guid);
        if (const auto mesh = std::dynamic_pointer_cast<Mesh>(object))
        {
            auto &materials = assets._embedded_materials[authored_guid];
            for (const auto &imported : mesh->GetCacheMaterials())
            {
                if (materials.size() <= imported._slot)
                    materials.resize(imported._slot + 1u);
                const String local_id = Render::GetImportedMaterialLocalId(imported);
                for (const auto &child_guid : _assets.Database().Children(canonical_guid))
                {
                    const auto child = _assets.Database().Find(child_guid);
                    if (child && child->_sub_asset && child->_type == Material::StaticType() && child->_sub_asset->_local_id == local_id)
                    {
                        materials[imported._slot] = _assets.GetHandle<Material>(child_guid).ResolveMutableSnapshot();
                        break;
                    }
                }
            }
        }
    }

    void SceneStreamingSystem::UpdateGroup(GroupState &group)
    {
        if (group._state == EEntityStreamingState::kQueued)
        {
            if (BeginLoading(group))
                ++_generation;
            return;
        }
        if (group._state != EEntityStreamingState::kLoading)
            return;
        if (!group._prepared_assets)
        {
            group._error = "Streaming group lost its prepared asset ownership";
            group._state = EEntityStreamingState::kFailed;
            ++_generation;
            return;
        }
        bool all_ready = true;
        for (const auto &dependency : group._tickets)
        {
            const AssetLoadTicket ticket = dependency._ticket;
            const AssetLoadStatus status = _assets.QueryLoad(ticket);
            if (status._state == EAssetRequestState::kFailed || status._state == EAssetRequestState::kCancelled)
            {
                if (dependency._allow_unresolved)
                {
                    group._prepared_assets->_allowed_unresolved.push_back(dependency._authored_guid);
                    std::erase_if(group._prepared_assets->_bindings, [&](const AssetReferenceBinding &binding)
                    { return binding._guid == ticket._guid; });
                    group._asset_revisions.erase(ticket._guid);
                    continue;
                }
                group._error = status._error.empty() ? "Required entity dependency load was cancelled" : status._error;
                CancelPending(group);
                group._state = EEntityStreamingState::kFailed;
                ++_generation;
                return;
            }
            if (status._state != EAssetRequestState::kReady)
            {
                all_ready = false;
                continue;
            }
            group._asset_revisions[ticket._guid] = status._revision;
            AddSnapshot(*group._prepared_assets, dependency._authored_guid, ticket._guid, status._object);
            for (const auto &[alias_guid, canonical_guid] : group._prepared_assets->_binding_aliases)
                if (canonical_guid == ticket._guid)
                    AddSnapshot(*group._prepared_assets, alias_guid, canonical_guid, status._object);
        }
        if (!all_ready)
            return;
        for (const auto &binding : group._prepared_assets->_bindings)
        {
            const auto revision = group._asset_revisions.find(binding._guid);
            if (!binding._pin.IsActive() || !binding._handle.IsValid() || revision == group._asset_revisions.end() ||
                binding._handle.GetRevision() != revision->second)
            {
                group._error = "Required entity dependency identity changed while loading";
                CancelPending(group);
                group._state = EEntityStreamingState::kFailed;
                ++_generation;
                return;
            }
        }
        for (const auto &dependency : group._tickets)
            _assets.ReleaseLoad(dependency._ticket);
        group._tickets.clear();
        group._state = EEntityStreamingState::kReady;
        ++_generation;
    }

    void SceneStreamingSystem::Tick(f32 delta_time)
    {
        CheckOwner();
        if (_stopped)
            return;
        _last_created_entities = 0u;
        _last_destroyed_entities = 0u;
        _last_creation_ms = 0.0;
        _last_destruction_ms = 0.0;
        _last_deferred_updates_ms = 0.0;
        const auto start_time = std::chrono::steady_clock::now();
        if (!IsSceneAlive())
        {
            Stop();
            return;
        }
        if (std::isfinite(delta_time) && delta_time > 0.0f)
            _scan_elapsed += delta_time;
        if (_scan_elapsed >= _budget._scan_interval_seconds)
        {
            _scan_elapsed = 0.0f;
            for (auto &group : _groups)
            {
                if (group._descriptor._policy != EEntityStreamingPolicy::kDistance)
                    continue;
                const bool previous = group._distance_desired;
                if (!HasSource())
                    group._distance_desired = false;
                else
                {
                    const f32 distance_squared = DistanceSquared(SourcePosition(), group._descriptor._world_bounds);
                    const f32 load_squared = group._descriptor._load_distance * group._descriptor._load_distance;
                    const f32 unload_squared = group._descriptor._unload_distance * group._descriptor._unload_distance;
                    if (distance_squared <= load_squared)
                        group._distance_desired = true;
                    else if (distance_squared >= unload_squared)
                        group._distance_desired = false;
                }
                if (previous != group._distance_desired)
                {
                    if (!previous && group._distance_desired && group._state == EEntityStreamingState::kFailed)
                        group._state = EEntityStreamingState::kUnloaded;
                    UpdateDesired(group);
                }
            }
        }
        u32 loading_count = 0u;
        u32 pending_group_count = 0u;
        for (auto &group : _groups)
        {
            if (group._state == EEntityStreamingState::kLoading || group._state == EEntityStreamingState::kReady)
                ++pending_group_count;
            if (group._state == EEntityStreamingState::kLoading)
            {
                UpdateGroup(group);
                if (group._state == EEntityStreamingState::kLoading)
                    ++loading_count;
            }
        }
        Vector<GroupState *> queued_groups;
        for (auto &group : _groups)
            if (group._state == EEntityStreamingState::kQueued)
                queued_groups.push_back(&group);
        auto priority_distance = [&](const GroupState *group)
        {
            return HasSource() && group->_descriptor._bounds_valid ? DistanceSquared(SourcePosition(), group->_descriptor._world_bounds) : 0.0f;
        };
        std::sort(queued_groups.begin(), queued_groups.end(), [&](const GroupState *a, const GroupState *b)
        {
            const bool a_priority = a->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || a->_manual_request_count > 0u;
            const bool b_priority = b->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || b->_manual_request_count > 0u;
            if (a_priority != b_priority)
                return a_priority;
            const f32 a_distance = priority_distance(a);
            const f32 b_distance = priority_distance(b);
            if (a_distance != b_distance)
                return a_distance < b_distance;
            return a->_descriptor._root_guid.ToString() < b->_descriptor._root_guid.ToString();
        });
        for (GroupState *group : queued_groups)
        {
            if (pending_group_count >= _budget._max_concurrent_groups)
                break;
            UpdateGroup(*group);
            if (group->_state == EEntityStreamingState::kLoading)
            {
                ++loading_count;
                ++pending_group_count;
            }
            else if (group->_state == EEntityStreamingState::kReady)
                ++pending_group_count;
        }
        u32 loading_after = 0u;
        u32 pending_after = 0u;
        for (const auto &group : _groups)
        {
            if (group._state == EEntityStreamingState::kLoading || group._state == EEntityStreamingState::kReady)
                ++pending_after;
            if (group._state == EEntityStreamingState::kLoading)
                ++loading_after;
        }
        _peak_loading_count = std::max(_peak_loading_count, loading_after);
        _peak_pending_group_count = std::max(_peak_pending_group_count, pending_after);
        _last_tick_ms = std::chrono::duration<f64, std::milli>(std::chrono::steady_clock::now() - start_time).count();
    }

    Vector<StreamingReadyGroup> SceneStreamingSystem::ReadyGroups()
    {
        CheckOwner();
        Vector<StreamingReadyGroup> result;
        for (auto &group : _groups)
        {
            if (group._state != EEntityStreamingState::kReady || !group._prepared_assets)
                continue;
            bool valid = true;
            for (const auto &binding : group._prepared_assets->_bindings)
            {
                const auto revision = group._asset_revisions.find(binding._guid);
                if (!binding._pin.IsActive() || !binding._handle.IsValid() || revision == group._asset_revisions.end() ||
                    binding._handle.GetRevision() != revision->second)
                {
                    valid = false;
                    break;
                }
                const auto snapshot = std::find_if(group._prepared_assets->_snapshots.begin(), group._prepared_assets->_snapshots.end(),
                    [&](const AssetDependencySnapshot &entry) { return entry._guid == binding._guid && entry._object != nullptr; });
                if (snapshot == group._prepared_assets->_snapshots.end() || binding._handle.ResolveMutableSnapshot() != snapshot->_object)
                {
                    valid = false;
                    break;
                }
            }
            if (!valid)
            {
                MarkFailed(group._descriptor._root_guid, "Required entity dependency changed before Scene integration");
                continue;
            }
            result.push_back({group._descriptor._root_guid, group._descriptor._document_indices, group._prepared_assets});
        }
        auto priority_distance = [&](const StreamingReadyGroup &ready)
        {
            const GroupState *group = FindGroup(ready._root_guid);
            return HasSource() && group != nullptr && group->_descriptor._bounds_valid
                ? DistanceSquared(SourcePosition(), group->_descriptor._world_bounds) : 0.0f;
        };
        std::sort(result.begin(), result.end(), [&](const StreamingReadyGroup &a, const StreamingReadyGroup &b)
        {
            const GroupState *a_group = FindGroup(a._root_guid);
            const GroupState *b_group = FindGroup(b._root_guid);
            const bool a_priority = a_group != nullptr &&
                (a_group->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || a_group->_manual_request_count > 0u);
            const bool b_priority = b_group != nullptr &&
                (b_group->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || b_group->_manual_request_count > 0u);
            if (a_priority != b_priority)
                return a_priority;
            const f32 a_distance = priority_distance(a);
            const f32 b_distance = priority_distance(b);
            if (a_distance != b_distance)
                return a_distance < b_distance;
            return a._root_guid.ToString() < b._root_guid.ToString();
        });
        return result;
    }

    Vector<Guid> SceneStreamingSystem::UnloadGroups() const
    {
        CheckOwner();
        Vector<Guid> result;
        for (const auto &group : _groups)
            if (group._state == EEntityStreamingState::kLoaded && group._descriptor._policy != EEntityStreamingPolicy::kAlwaysLoaded &&
                group._manual_request_count == 0u &&
                !(group._descriptor._policy == EEntityStreamingPolicy::kDistance && group._distance_desired))
                result.push_back(group._descriptor._root_guid);
        return result;
    }

    bool SceneStreamingSystem::AdoptLoaded(const Guid &root_guid)
    {
        CheckOwner();
        GroupState *group = FindGroup(root_guid);
        if (group == nullptr || group->_descriptor._root_guid != root_guid || !IsSceneAlive())
            return false;
        CancelPending(*group);
        group->_state = EEntityStreamingState::kLoaded;
        group->_error.clear();
        ++group->_request_generation;
        ++_generation;
        UpdateDesired(*group);
        return true;
    }

    bool SceneStreamingSystem::MarkLoaded(const Guid &root_guid)
    {
        CheckOwner();
        GroupState *group = FindGroup(root_guid);
        if (group == nullptr || group->_descriptor._root_guid != root_guid || group->_state != EEntityStreamingState::kReady ||
            !IsSceneAlive())
            return false;
        // Scene::RetainAssets must own the same ResolvedAssetSet before this acknowledgement.
        group->_prepared_assets.reset();
        group->_state = EEntityStreamingState::kLoaded;
        ++_generation;
        return true;
    }

    bool SceneStreamingSystem::MarkFailed(const Guid &root_guid, String error)
    {
        CheckOwner();
        GroupState *group = FindGroup(root_guid);
        if (group == nullptr || group->_descriptor._root_guid != root_guid ||
            (group->_state != EEntityStreamingState::kReady && group->_state != EEntityStreamingState::kLoading))
            return false;
        CancelPending(*group);
        group->_error = error.empty() ? "Scene group integration failed" : std::move(error);
        group->_state = EEntityStreamingState::kFailed;
        ++_generation;
        return true;
    }

    bool SceneStreamingSystem::MarkUnloading(const Guid &root_guid)
    {
        CheckOwner();
        GroupState *group = FindGroup(root_guid);
        if (group == nullptr || group->_descriptor._root_guid != root_guid || group->_state != EEntityStreamingState::kLoaded ||
            group->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || group->_manual_request_count > 0u ||
            (group->_descriptor._policy == EEntityStreamingPolicy::kDistance && group->_distance_desired))
            return false;
        group->_state = EEntityStreamingState::kUnloading;
        ++group->_request_generation;
        ++_generation;
        return true;
    }

    bool SceneStreamingSystem::MarkUnloaded(const Guid &root_guid)
    {
        CheckOwner();
        GroupState *group = FindGroup(root_guid);
        if (group == nullptr || group->_descriptor._root_guid != root_guid || group->_state != EEntityStreamingState::kUnloading)
            return false;
        const auto lifetime = _scene_lifetime.lock();
        if (!lifetime || lifetime->_scene == nullptr)
            return false;
        for (const auto &[entity_guid, indexed_root] : _entity_to_root)
        {
            if (indexed_root == root_guid && lifetime->_scene->HasEntityGuid(entity_guid))
                return false;
        }
        for (const Guid &entity_guid : group->_descriptor._entity_guids)
            if (lifetime->_scene->HasEntityGuid(entity_guid))
                return false;
        if (lifetime->_scene->HasEntityGuid(root_guid))
            return false;
        group->_state = EEntityStreamingState::kUnloaded;
        ++_generation;
        UpdateDesired(*group);
        return true;
    }

    void SceneStreamingSystem::RecordIntegration(u32 created, u32 destroyed, f64 creation_ms, f64 destruction_ms, bool overrun)
    {
        CheckOwner();
        _last_created_entities = created;
        _last_destroyed_entities = destroyed;
        _last_creation_ms = std::max(0.0, creation_ms);
        _last_destruction_ms = std::max(0.0, destruction_ms);
        if (overrun)
            ++_integration_overruns;
    }

    void SceneStreamingSystem::RecordDeferredUpdates(f64 elapsed_ms)
    {
        CheckOwner();
        _last_deferred_updates_ms = std::max(0.0, elapsed_ms);
    }

    void SceneStreamingSystem::RecordGroupBudgetOverrun(bool loading)
    {
        CheckOwner();
        if (loading)
            ++_oversized_load_groups;
        else
            ++_oversized_unload_groups;
    }

    StreamingGroupSnapshot SceneStreamingSystem::Query(const Guid &entity_guid) const
    {
        CheckOwner();
        const GroupState *group = FindGroup(entity_guid);
        if (group == nullptr)
            return {};
        const bool desired = group->_descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || group->_manual_request_count > 0u ||
                             (group->_descriptor._policy == EEntityStreamingPolicy::kDistance && group->_distance_desired);
        StreamingGroupSnapshot snapshot;
        snapshot._root_guid = group->_descriptor._root_guid;
        snapshot._state = group->_state;
        snapshot._entity_count = static_cast<u32>(group->_descriptor._document_indices.size());
        snapshot._manual_request_count = group->_manual_request_count;
        snapshot._desired = desired;
        snapshot._distance_desired = group->_distance_desired;
        snapshot._error = group->_error;
        snapshot._name = group->_descriptor._name;
        snapshot._policy = group->_descriptor._policy;
        snapshot._request_generation = group->_request_generation;
        snapshot._bounds_valid = group->_descriptor._bounds_valid;
        snapshot._world_bounds = group->_descriptor._world_bounds;
        snapshot._load_distance = group->_descriptor._load_distance;
        snapshot._unload_distance = group->_descriptor._unload_distance;
        snapshot._entity_guids = group->_descriptor._entity_guids;
        snapshot._required_dependencies = group->_descriptor._required_dependencies;
        if (HasSource() && snapshot._bounds_valid)
            snapshot._distance = std::sqrt(DistanceSquared(SourcePosition(), snapshot._world_bounds));
        snapshot._configuration_group_guid = group->_descriptor._configuration_group_guid;
        snapshot._configuration_group_name = group->_descriptor._configuration_group_name;
        snapshot._policy_source = group->_descriptor._policy_source;
        snapshot._policy_reason = group->_descriptor._policy_reason;
        return snapshot;
    }

    Vector<StreamingGroupSnapshot> SceneStreamingSystem::GetGroups() const
    {
        CheckOwner();
        Vector<StreamingGroupSnapshot> result;
        result.reserve(_groups.size());
        for (const auto &group : _groups)
            result.push_back(Query(group._descriptor._root_guid));
        return result;
    }

    bool SceneStreamingSystem::HasFailure() const
    {
        CheckOwner();
        return std::any_of(_groups.begin(), _groups.end(), [](const GroupState &group)
        { return group._state == EEntityStreamingState::kFailed; });
    }

    bool SceneStreamingSystem::IsSettled() const
    {
        CheckOwner();
        for (const auto &group : _groups)
        {
            const bool desired = group._descriptor._policy == EEntityStreamingPolicy::kAlwaysLoaded || group._manual_request_count > 0u ||
                                 (group._descriptor._policy == EEntityStreamingPolicy::kDistance && group._distance_desired);
            if (desired && group._state != EEntityStreamingState::kLoaded && group._state != EEntityStreamingState::kFailed)
                return false;
            if (!desired && group._state != EEntityStreamingState::kUnloaded && group._state != EEntityStreamingState::kFailed)
                return false;
        }
        return true;
    }

    SceneStreamingStats SceneStreamingSystem::GetStats() const
    {
        CheckOwner();
        SceneStreamingStats stats;
        stats._group_count = static_cast<u32>(_groups.size());
        stats._active_requests = static_cast<u32>(_requests.size());
        stats._oversized_load_groups = _oversized_load_groups;
        stats._oversized_unload_groups = _oversized_unload_groups;
        stats._integration_overruns = _integration_overruns;
        stats._peak_loading_count = _peak_loading_count;
        stats._peak_pending_group_count = _peak_pending_group_count;
        stats._last_created_entities = _last_created_entities;
        stats._last_destroyed_entities = _last_destroyed_entities;
        stats._last_tick_ms = _last_tick_ms;
        stats._last_creation_ms = _last_creation_ms;
        stats._last_destruction_ms = _last_destruction_ms;
        stats._last_deferred_updates_ms = _last_deferred_updates_ms;
        stats._generation = _generation;
        const auto lifetime = _scene_lifetime.lock();
        if (lifetime && lifetime->_scene)
            stats._active_entity_count = lifetime->_scene->EntityNum();
        std::unordered_set<Guid, GuidHasher> loaded_dependencies;
        for (const auto &group : _groups)
        {
            stats._document_entity_count += static_cast<u32>(group._descriptor._document_indices.size());
            if (group._state == EEntityStreamingState::kLoaded || group._state == EEntityStreamingState::kUnloading)
                loaded_dependencies.insert(group._descriptor._required_dependencies.begin(), group._descriptor._required_dependencies.end());
            switch (group._state)
            {
            case EEntityStreamingState::kQueued: ++stats._queued_count; break;
            case EEntityStreamingState::kLoading: ++stats._loading_count; break;
            case EEntityStreamingState::kReady: ++stats._ready_count; break;
            case EEntityStreamingState::kLoaded: ++stats._loaded_count; break;
            case EEntityStreamingState::kUnloading: ++stats._unloading_count; break;
            case EEntityStreamingState::kFailed: ++stats._failed_count; break;
            default: break;
            }
        }
        stats._loaded_dependency_count = static_cast<u32>(loaded_dependencies.size());
        return stats;
    }

    void SceneStreamingSystem::Stop()
    {
        if (_stopped)
            return;
        CheckOwner();
        _stopped = true;
        for (auto &group : _groups)
        {
            ++group._request_generation;
            CancelPending(group);
        }
        _requests.clear();
        ++_generation;
    }

    namespace
    {
        bool SetError(String *error, const String &message)
        {
            if (error != nullptr)
                *error = message;
            return false;
        }

        Matrix4x4f LocalTransformMatrix(const SceneEntityDocument &entity)
        {
            if (!entity._has_transform_component)
                return Transform::ToMatrix(Transform{});
            const Transform local_transform(entity._transform_component._position, entity._transform_component._rotation,
                                            entity._transform_component._scale);
            return Transform::ToMatrix(local_transform);
        }

        bool IsFiniteBounds(const AABB &bounds)
        {
            return std::isfinite(bounds._min.x) && std::isfinite(bounds._min.y) && std::isfinite(bounds._min.z) &&
                   std::isfinite(bounds._max.x) && std::isfinite(bounds._max.y) && std::isfinite(bounds._max.z) &&
                   bounds._min.x <= bounds._max.x && bounds._min.y <= bounds._max.y && bounds._min.z <= bounds._max.z;
        }

        bool IsDefaultSettings(const EntityStreamingSettings &settings)
        {
            return settings.Policy() == EEntityStreamingPolicy::kInherit && !settings._bounds_valid && settings._use_scene_distances;
        }

        const SceneStreamingConfigurationGroup *FindConfigurationGroup(
            const SceneAssetDocument &document, const Guid &root_guid)
        {
            const auto found = std::find_if(document._streaming_groups.begin(), document._streaming_groups.end(),
                [&](const SceneStreamingConfigurationGroup &group)
                {
                    return std::find(group._root_guids.begin(), group._root_guids.end(), root_guid) != group._root_guids.end();
                });
            return found != document._streaming_groups.end() ? &*found : nullptr;
        }

        bool HasStaticMeshGeometry(const SceneEntityDocument &entity)
        {
            return entity._has_static_mesh_component && !entity._static_mesh_component._mesh_guid.empty();
        }

        bool TryGetEntityIndex(StringView origin, u32 &out_index)
        {
            constexpr StringView kPrefix = "Entities[";
            if (!origin.starts_with(kPrefix))
                return false;
            const size_t close = origin.find(']', kPrefix.size());
            if (close == StringView::npos)
                return false;
            const char *begin = origin.data() + kPrefix.size();
            const char *end = origin.data() + close;
            const auto result = std::from_chars(begin, end, out_index);
            return result.ec == std::errc{} && result.ptr == end;
        }

        // Explicit Manual VFX group support is safe with entity-document VfxAsset
        // dependency pins and owner-thread VfxSystem reconciliation. Preserve the
        // legacy inherited residency rule and distance-bound policy.
        bool HasUnsupportedComponents(const SceneEntityDocument &entity, String &component_name, bool allow_manual_vfx = false)
        {
            if (!entity._unknown_component_fields.empty())
            {
                component_name = entity._unknown_component_fields.front();
                return true;
            }
            for (const auto &disabled_component : entity._disabled_components)
            {
                if (disabled_component != "StaticMeshComponent" && disabled_component != "TransformComponent" &&
                    disabled_component != "CHierarchy" && disabled_component != "HierarchyComponent" &&
                    disabled_component != "TagComponent" && disabled_component != "PersistentIdComponent" &&
                    !(allow_manual_vfx && disabled_component == "VfxComponent"))
                {
                    component_name = disabled_component;
                    return true;
                }
            }
            if (entity._has_script_component)
                component_name = "ScriptComponent";
            else if (entity._has_light_component)
                component_name = "LightComponent";
            else if (entity._has_camera_component)
                component_name = "CameraComponent";
            else if (entity._has_lightprobe_component)
                component_name = "LightProbeComponent";
            else if (entity._has_light_probe_group_component)
                component_name = "LightProbeGroupComponent";
            else if (entity._has_ddgi_volume_component)
                component_name = "DDGIVolumeComponent";
            else if (entity._has_surfel_gi_component)
                component_name = "SurfelGIComponent";
            else if (entity._has_environment_component)
                component_name = "EnvironmentComponent";
            else if (entity._has_wind_global_component)
                component_name = "WindGlobalComponent";
            else if (entity._has_character_controller_3d_component)
                component_name = "CharacterController3DComponent";
            else if (entity._has_rigidbody_component)
                component_name = "RigidBodyComponent";
            else if (entity._has_collider_component)
                component_name = "ColliderComponent";
            else if (entity._has_rigidbody_2d_component)
                component_name = "RigidBody2DComponent";
            else if (entity._has_collider_2d_component)
                component_name = "Collider2DComponent";
            else if (entity._has_skeleton_mesh_component)
                component_name = "SkeletonMeshComponent";
            else if (entity._has_animator_component)
                component_name = "AnimatorComponent";
            else if (entity._has_vxgi_component)
                component_name = "VXGIComponent";
            else if (entity._has_local_fog_volume_component)
                component_name = "LocalFogVolumeComponent";
            else if (entity._has_postprocess_volume_component)
                component_name = "PostprocessVolumeComponent";
            else if (entity._has_sprite_renderer_component)
                component_name = "SpriteRendererComponent";
            else if (entity._has_vfx_component && !allow_manual_vfx)
                component_name = "VfxComponent";
            else
                return false;
            return true;
        }
    }

    bool SceneStreamingSystem::ValidateConfigurationGroups(const SceneAssetDocument &document, String *error)
    {
        if (!ValidateBudget(document._streaming_budget, error))
            return false;

        HashMap<Guid, bool, GuidHasher> root_guids;
        HashMap<Guid, bool, GuidHasher> config_guids;
        HashMap<String, bool> config_names;
        HashMap<Guid, Guid, GuidHasher> assigned_roots;
        for (const auto &entity : document._entities)
        {
            if (!entity._has_hierarchy_component || entity._hierarchy_component._parent_guid.IsEmpty())
                root_guids.emplace(entity._entity_guid, true);
        }
        for (const auto &config : document._streaming_groups)
        {
            if (config._guid.IsEmpty() || !config_guids.emplace(config._guid, true).second)
                return SetError(error, "Streaming configuration groups require unique nonempty GUIDs");
            if (config._name.empty() || !config_names.emplace(config._name, true).second)
                return SetError(error, "Streaming configuration group names must be nonempty and unique");
            if (config._settings.Policy() > EEntityStreamingPolicy::kInherit ||
                !std::isfinite(config._settings._load_distance) || !std::isfinite(config._settings._unload_distance) ||
                config._settings._load_distance < 0.0f || config._settings._unload_distance < 0.0f)
                return SetError(error, std::format("Streaming configuration group {} has invalid policy or distances", config._name));
            const bool distance_policy = config._settings.Policy() == EEntityStreamingPolicy::kDistance ||
                (config._settings.Policy() == EEntityStreamingPolicy::kInherit &&
                 document._streaming_budget._default_policy == static_cast<u8>(EEntityStreamingPolicy::kDistance));
            const f32 load_distance = config._settings._use_scene_distances ? document._streaming_budget._default_load_distance :
                config._settings._load_distance;
            const f32 unload_distance = config._settings._use_scene_distances ? document._streaming_budget._default_unload_distance :
                config._settings._unload_distance;
            if (distance_policy && unload_distance <= load_distance)
                return SetError(error, std::format("Streaming configuration group {} requires unload distance greater than load distance",
                                                   config._name));
            for (const Guid &root_guid : config._root_guids)
            {
                if (!root_guids.contains(root_guid))
                    return SetError(error, std::format("Streaming configuration group {} references missing or non-root entity {}",
                                                       config._name, root_guid.ToString()));
                if (!assigned_roots.emplace(root_guid, config._guid).second)
                    return SetError(error, std::format("Streaming root {} is assigned to more than one configuration group",
                                                       root_guid.ToString()));
            }
        }
        return true;
    }

    bool SceneStreamingSystem::BuildGroupIndex(const SceneAssetDocument &document, Vector<SceneStreamingGroupDescriptor> &out_groups,
                                            HashMap<Guid, Guid, GuidHasher> &out_entity_to_root, String *error)
    {
        out_groups.clear();
        out_entity_to_root.clear();
        if (!ValidateConfigurationGroups(document, error))
            return false;
        const u32 entity_count = static_cast<u32>(document._entities.size());
        HashMap<Guid, u32, GuidHasher> entity_indices;
        HashMap<Guid, Vector<u32>, GuidHasher> children;
        Vector<u32> roots;
        entity_indices.reserve(entity_count);

        for (u32 index = 0u; index < entity_count; ++index)
        {
            const auto &entity = document._entities[index];
            if (entity._entity_guid.IsEmpty())
                return SetError(error, std::format("Scene entity at index {} has no persistent GUID", index));
            if (!entity_indices.emplace(entity._entity_guid, index).second)
                return SetError(error, std::format("Duplicate scene entity GUID {}", entity._entity_guid.ToString()));
            if (!entity._has_hierarchy_component || entity._hierarchy_component._parent_guid.IsEmpty())
                roots.emplace_back(index);
            else
                children[entity._hierarchy_component._parent_guid].emplace_back(index);
        }

        for (const auto &entity : document._entities)
        {
            if (!entity._has_hierarchy_component || entity._hierarchy_component._parent_guid.IsEmpty())
                continue;
            if (entity_indices.find(entity._hierarchy_component._parent_guid) == entity_indices.end())
                return SetError(error, std::format("Entity {} has missing parent {}", entity._entity_guid.ToString(),
                                                    entity._hierarchy_component._parent_guid.ToString()));
        }

        Vector<u8> visited(entity_count, 0u);
        Vector<size_t> entity_group_indices(entity_count, std::numeric_limits<size_t>::max());
        for (const u32 root_index : roots)
        {
            SceneStreamingGroupDescriptor group;
            group._root_guid = document._entities[root_index]._entity_guid;
            group._name = document._entities[root_index]._tag_component._name;
            const auto &settings = document._entities[root_index]._streaming_settings;
            if (settings._policy > static_cast<u8>(EEntityStreamingPolicy::kInherit))
                return SetError(error, std::format("Entity {} has invalid streaming policy {}", group._root_guid.ToString(),
                                                    settings._policy));
            const auto *configuration = FindConfigurationGroup(document, group._root_guid);
            if (configuration != nullptr)
            {
                group._configuration_group_guid = configuration->_guid;
                group._configuration_group_name = configuration->_name;
            }
            group._has_entity_override = settings.Policy() != EEntityStreamingPolicy::kInherit || !settings._use_scene_distances;
            const EntityStreamingSettings *policy_settings = nullptr;
            if (settings.Policy() != EEntityStreamingPolicy::kInherit)
            {
                policy_settings = &settings;
                group._policy_source = EStreamingPolicySource::kEntityOverride;
            }
            else if (configuration != nullptr && configuration->_settings.Policy() != EEntityStreamingPolicy::kInherit)
            {
                policy_settings = &configuration->_settings;
                group._policy_source = EStreamingPolicySource::kConfigurationGroup;
            }
            else
                group._policy_source = EStreamingPolicySource::kScene;
            const u8 effective_policy = policy_settings != nullptr ? static_cast<u8>(policy_settings->Policy()) :
                document._streaming_budget._default_policy;
            if (effective_policy > static_cast<u8>(EEntityStreamingPolicy::kManual))
                return SetError(error, std::format("Entity {} resolves to an invalid scene streaming policy {}",
                                                   group._root_guid.ToString(), effective_policy));
            group._policy = static_cast<EEntityStreamingPolicy>(effective_policy);
            const EntityStreamingSettings *distance_settings = &settings;
            if (settings.Policy() == EEntityStreamingPolicy::kInherit && settings._use_scene_distances && configuration != nullptr)
                distance_settings = &configuration->_settings;
            group._use_scene_distances = distance_settings->_use_scene_distances;
            group._load_distance = group._use_scene_distances ? document._streaming_budget._default_load_distance :
                distance_settings->_load_distance;
            group._unload_distance = group._use_scene_distances ? document._streaming_budget._default_unload_distance :
                distance_settings->_unload_distance;
            group._bounds_valid = settings._bounds_valid;
            if (group._bounds_valid)
                group._world_bounds = AABB(settings._world_bounds_min, settings._world_bounds_max);

            Vector<u32> stack{root_index};
            while (!stack.empty())
            {
                const u32 index = stack.back();
                stack.pop_back();
                if (visited[index] != 0u)
                    return SetError(error, std::format("Scene hierarchy cycle or duplicate parent at entity {}",
                                                        document._entities[index]._entity_guid.ToString()));
                visited[index] = 1u;
                group._document_indices.emplace_back(index);
                group._entity_guids.emplace_back(document._entities[index]._entity_guid);
                entity_group_indices[index] = out_groups.size();
                out_entity_to_root.emplace(document._entities[index]._entity_guid, group._root_guid);
                const auto child_it = children.find(document._entities[index]._entity_guid);
                if (child_it != children.end())
                {
                    for (auto child = child_it->second.rbegin(); child != child_it->second.rend(); ++child)
                        stack.emplace_back(*child);
                }
            }
            if (group._policy_source == EStreamingPolicySource::kScene && group._policy != EEntityStreamingPolicy::kAlwaysLoaded)
            {
                for (const u32 index : group._document_indices)
                {
                    String component_name;
                    if (HasUnsupportedComponents(document._entities[index], component_name))
                    {
                        group._policy_reason = std::format("Inherited scene policy keeps this subtree resident because entity {} contains {}",
                            document._entities[index]._entity_guid.ToString(), component_name);
                        break;
                    }
                }
                if (group._policy_reason.empty() && group._policy == EEntityStreamingPolicy::kDistance &&
                    std::none_of(group._document_indices.begin(), group._document_indices.end(),
                        [&](u32 index) { return HasStaticMeshGeometry(document._entities[index]); }))
                    group._policy_reason = "Inherited scene Distance policy keeps this subtree resident because it has no static mesh bounds";
                if (!group._policy_reason.empty())
                {
                    group._policy = EEntityStreamingPolicy::kAlwaysLoaded;
                    group._policy_source = EStreamingPolicySource::kRequiredResident;
                }
            }
            out_groups.emplace_back(std::move(group));
        }

        if (std::find(visited.begin(), visited.end(), 0u) != visited.end())
            return SetError(error, "Scene hierarchy contains a cycle without a root");

        const auto references = ExtractSceneAssetReferences(document);
        for (const auto &reference : references)
        {
            if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._guid.IsEmpty())
                continue;
            u32 entity_index = 0u;
            if (!TryGetEntityIndex(reference._origin_field, entity_index) || entity_index >= entity_group_indices.size())
                continue;
            const size_t group_index = entity_group_indices[entity_index];
            if (group_index >= out_groups.size())
                continue;
            auto &group = out_groups[group_index];
            group._required_references.emplace_back(reference);
            if (std::find(group._required_dependencies.begin(), group._required_dependencies.end(), reference._guid) ==
                group._required_dependencies.end())
                group._required_dependencies.emplace_back(reference._guid);
        }
        for (size_t index = 0u; index < document._prefab_instances.size(); ++index)
        {
            const auto &instance = document._prefab_instances[index];
            const auto root = out_entity_to_root.find(instance._root_entity);
            if (root == out_entity_to_root.end() || instance._prefab_asset.IsEmpty())
                continue;
            const auto group = std::find_if(out_groups.begin(), out_groups.end(), [&](const SceneStreamingGroupDescriptor &entry)
                                             { return entry._root_guid == root->second; });
            if (group == out_groups.end())
                continue;
            AssetReference reference;
            reference._guid = instance._prefab_asset;
            reference._origin_field = std::format("PrefabInstances[{}].Prefab", index);
            group->_required_references.push_back(std::move(reference));
            if (std::find(group->_required_dependencies.begin(), group->_required_dependencies.end(), instance._prefab_asset) ==
                group->_required_dependencies.end())
                group->_required_dependencies.push_back(instance._prefab_asset);
        }
        return true;
    }

    bool SceneStreamingSystem::ValidateDocument(const SceneAssetDocument &document, const Vector<SceneStreamingGroupDescriptor> &groups,
                                   const HashMap<Guid, Guid, GuidHasher> &entity_to_root, String *error)
    {
        if (!ValidateConfigurationGroups(document, error))
            return false;
        if (!document._streaming_enabled)
        {
            // Disabling streaming selects eager loading without discarding authored group settings.
            return true;
        }

        for (const auto &group : groups)
        {
            for (const u32 index : group._document_indices)
            {
                const auto &entity = document._entities[index];
                if (index != group._document_indices.front() && !IsDefaultSettings(entity._streaming_settings))
                    return SetError(error, std::format("Only group root {} may define streaming settings (entity {})",
                                                        group._root_guid.ToString(), entity._entity_guid.ToString()));
            }
            if (group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                continue;
            if (group._policy == EEntityStreamingPolicy::kDistance)
            {
                if (!std::isfinite(group._load_distance) || !std::isfinite(group._unload_distance) ||
                    group._load_distance < 0.0f || group._unload_distance <= group._load_distance)
                    return SetError(error, std::format("Distance group {} has invalid load/unload distances", group._root_guid.ToString()));
                if (!group._bounds_valid || !IsFiniteBounds(group._world_bounds))
                    return SetError(error, std::format("Distance group {} has no valid baked bounds", group._root_guid.ToString()));
            }
            if (group._policy_source == EStreamingPolicySource::kScene)
                continue;
            for (const u32 index : group._document_indices)
            {
                const auto &entity = document._entities[index];
                String component_name;
                if (HasUnsupportedComponents(entity, component_name, group._policy == EEntityStreamingPolicy::kManual))
                    return SetError(error, std::format("Streaming group {} contains unsupported component {} on entity {}",
                                                        group._root_guid.ToString(), component_name, entity._entity_guid.ToString()));
            }
        }

        HashMap<Guid, u32, GuidHasher> entity_indices;
        entity_indices.reserve(document._entities.size());
        for (u32 index = 0u; index < document._entities.size(); ++index)
            entity_indices.emplace(document._entities[index]._entity_guid, index);

        HashMap<Guid, Guid, GuidHasher> prefab_root_to_group;
        Vector<Guid> ambiguous_prefab_roots;
        for (const auto &instance : document._prefab_instances)
        {
            if (instance._root_entity.IsEmpty())
                continue;
            const auto root_it = entity_to_root.find(instance._root_entity);
            if (root_it == entity_to_root.end())
                continue;
            const bool inserted = prefab_root_to_group.emplace(instance._root_entity, root_it->second).second;
            if (!inserted && std::find(ambiguous_prefab_roots.begin(), ambiguous_prefab_roots.end(), instance._root_entity) ==
                                 ambiguous_prefab_roots.end())
                ambiguous_prefab_roots.emplace_back(instance._root_entity);
        }

        for (const auto &group : groups)
        {
            if (group._policy == EEntityStreamingPolicy::kAlwaysLoaded)
                continue;
            for (const u32 index : group._document_indices)
            {
                const auto &entity = document._entities[index];
                if (entity._tag_component._prefab_entity.IsEmpty())
                    continue;
                Guid ancestor = entity._entity_guid;
                Guid instance_root = Guid::EmptyGuid();
                while (!ancestor.IsEmpty())
                {
                    if (prefab_root_to_group.find(ancestor) != prefab_root_to_group.end())
                    {
                        instance_root = ancestor;
                        break;
                    }
                    const auto ancestor_it = entity_indices.find(ancestor);
                    if (ancestor_it == entity_indices.end())
                        break;
                    const auto &ancestor_document = document._entities[ancestor_it->second];
                    if (!ancestor_document._has_hierarchy_component)
                        break;
                    ancestor = ancestor_document._hierarchy_component._parent_guid;
                }
                if (instance_root.IsEmpty())
                    return SetError(error, std::format("Streaming Prefab member {} has no owning Prefab instance root",
                                                        entity._entity_guid.ToString()));
                if (std::find(ambiguous_prefab_roots.begin(), ambiguous_prefab_roots.end(), instance_root) !=
                    ambiguous_prefab_roots.end())
                    return SetError(error, std::format("Streaming Prefab member {} has ambiguous instance root {}",
                                                        entity._entity_guid.ToString(), instance_root.ToString()));
                const auto instance_group = prefab_root_to_group.find(instance_root);
                if (instance_group == prefab_root_to_group.end() || instance_group->second != group._root_guid)
                    return SetError(error, std::format("Streaming Prefab member {} crosses group boundary from root {}",
                                                        entity._entity_guid.ToString(), instance_root.ToString()));
            }
        }
        return true;
    }

    bool SceneStreamingSystem::BakeGroupBounds(const SceneAssetDocument &document, Vector<SceneStreamingGroupDescriptor> &groups,
                                  const HashMap<Guid, AABB, GuidHasher> &mesh_local_bounds, String *error)
    {
        return BakeGroupBounds(document, groups, mesh_local_bounds, BakeBoundsOptions{}, error);
    }

    bool SceneStreamingSystem::BakeGroupBounds(const SceneAssetDocument &document, Vector<SceneStreamingGroupDescriptor> &groups,
                                  const HashMap<Guid, AABB, GuidHasher> &mesh_local_bounds,
                                  const BakeBoundsOptions &options, String *error)
    {
        HashMap<Guid, u32, GuidHasher> indices;
        HashMap<Guid, Vector<u32>, GuidHasher> children;
        indices.reserve(document._entities.size());
        for (u32 index = 0u; index < document._entities.size(); ++index)
        {
            const auto &entity = document._entities[index];
            indices.emplace(entity._entity_guid, index);
            if (entity._has_hierarchy_component && !entity._hierarchy_component._parent_guid.IsEmpty())
                children[entity._hierarchy_component._parent_guid].emplace_back(index);
        }

        if (error != nullptr)
            error->clear();
        String first_error;
        for (auto &group : groups)
        {
            if (group._policy != EEntityStreamingPolicy::kDistance)
                continue;
            if (options._skip_roots != nullptr && options._skip_roots->contains(group._root_guid))
                continue;
            String group_error;
            bool has_bounds = false;
            AABB bounds;
            Vector<std::pair<u32, Matrix4x4f>> stack;
            const auto root_it = indices.find(group._root_guid);
            if (root_it == indices.end())
            {
                group_error = std::format("Streaming group root {} is missing", group._root_guid.ToString());
                if (options._stop_on_first_error)
                    return SetError(error, std::move(group_error));
                if (first_error.empty())
                    first_error = std::move(group_error);
                continue;
            }
            stack.emplace_back(root_it->second, LocalTransformMatrix(document._entities[root_it->second]));
            bool group_failed = false;
            while (!stack.empty())
            {
                const auto [index, world_transform] = stack.back();
                stack.pop_back();
                const auto &entity = document._entities[index];
                if (entity._has_static_mesh_component && !entity._static_mesh_component._mesh_guid.empty())
                {
                    const Guid mesh_guid(std::string(entity._static_mesh_component._mesh_guid));
                    const auto mesh_bounds = mesh_local_bounds.find(mesh_guid);
                    if (mesh_bounds == mesh_local_bounds.end() || !IsFiniteBounds(mesh_bounds->second))
                    {
                        group_error = std::format("Distance group {} cannot bake mesh bounds for entity {} (mesh {})",
                                                  group._root_guid.ToString(), entity._entity_guid.ToString(),
                                                  mesh_guid.ToString());
                        if (options._stop_on_first_error)
                            return SetError(error, std::move(group_error));
                        if (first_error.empty())
                            first_error = std::move(group_error);
                        group_failed = true;
                        break;
                    }
                    // TransformSystem composes matrices as local * parent; keep the same exact matrix order here.
                    const AABB world_bounds = mesh_bounds->second * world_transform;
                    if (!IsFiniteBounds(world_bounds))
                    {
                        group_error = std::format("Mesh bounds produced invalid world bounds for entity {}",
                                                  entity._entity_guid.ToString());
                        if (options._stop_on_first_error)
                            return SetError(error, std::move(group_error));
                        if (first_error.empty())
                            first_error = std::move(group_error);
                        group_failed = true;
                        break;
                    }
                    if (!has_bounds)
                    {
                        bounds = world_bounds;
                        has_bounds = true;
                    }
                    else
                        AABB::Encapsulate(bounds, world_bounds);
                }
                const auto child_it = children.find(entity._entity_guid);
                if (child_it != children.end())
                {
                    for (const u32 child_index : child_it->second)
                    {
                        const Matrix4x4f child_world = LocalTransformMatrix(document._entities[child_index]) * world_transform;
                        stack.emplace_back(child_index, child_world);
                    }
                }
            }
            if (group_failed)
                continue;
            if (!has_bounds)
            {
                group_error = std::format("Distance group {} has no mesh geometry to bound", group._root_guid.ToString());
                if (options._stop_on_first_error)
                    return SetError(error, std::move(group_error));
                if (first_error.empty())
                    first_error = std::move(group_error);
                continue;
            }
            group._world_bounds = bounds;
            group._bounds_valid = true;
        }
        if (!first_error.empty() && error != nullptr)
            *error = std::move(first_error);
        return first_error.empty();
    }
}
