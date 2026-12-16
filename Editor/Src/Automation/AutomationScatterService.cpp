#include "Automation/AutomationScatterService.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Guid.h"
#include "Scene/Components/ScriptComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Assets/AssetDocumentHeader.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetDatabase.h"
#include "Automation/AutomationTerrainAnalysis.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationTransaction.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/AssetSystem.h"
#include "Objects/JsonArchive.h"
#include "Render/Mesh.h"
#include "Scene/EntitySerializer.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Terrain/TerrainScatter.h"
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <set>

namespace Ailu::Editor
{
    namespace
    {
        using Type = EAutomationValueType;
        using namespace SceneManagement;
        String Hex(u64 value) { return std::format("{:016x}", value); }
        const AutomationValue *Member(const AutomationObject &object, const char *key)
        {
            const auto it = object.find(key);
            return it == object.end() ? nullptr : &it->second;
        }
        f32 Float(const AutomationObject &object, const char *key, f32 fallback)
        {
            const auto *value = Member(object, key);
            return value ? static_cast<f32>(value->AsFloat()) : fallback;
        }
        String StringMember(const AutomationObject &object, const char *key, const String &fallback = {})
        {
            const auto *value = Member(object, key);
            return value ? value->AsString() : fallback;
        }
        bool ReadU64(const AutomationObject &object, const char *key, u64 &output, int base = 10)
        {
            const auto *value = Member(object, key);
            if (!value || !value->IsString())
                return false;
            const auto string = value->AsString();
            if (string.empty() || (base == 16 && string.size() != 16u))
                return false;
            const auto [end, error] = std::from_chars(string.data(), string.data() + string.size(), output, base);
            return error == std::errc{} && end == string.data() + string.size();
        }
        bool ValidGuid(const Guid &guid)
        {
            const auto &text = guid.ToString();
            if (text.size() != 36u)
                return false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                if ((separator && text[index] != '-') || (!separator && !std::isxdigit(static_cast<unsigned char>(text[index]))))
                    return false;
            }
            return true;
        }
        AutomationResult Fail(const char *code, const String &message) { return AutomationResult::Fail(code, message); }
        String Canonical(const AutomationValue &value)
        {
            if (value.IsObject())
            {
                std::map<String, const AutomationValue *> ordered;
                for (const auto &[key, member] : value.AsObject())
                    ordered.emplace(key, &member);
                String output = "{";
                for (const auto &[key, member] : ordered)
                {
                    if (output.size() > 1u)
                        output += ',';
                    output += AutomationJson::Write(AutomationValue(key)) + ':' + Canonical(*member);
                }
                return output + '}';
            }
            if (value.IsArray())
            {
                String output = "[";
                for (const auto &member : value.AsArray())
                {
                    if (output.size() > 1u)
                        output += ',';
                    output += Canonical(member);
                }
                return output + ']';
            }
            return AutomationJson::Write(value);
        }
        u64 TextHash(const String &text)
        {
            return TerrainPayloadHash(std::span(reinterpret_cast<const u8 *>(text.data()), text.size()));
        }
        String PrefabHash(const PrefabAssetDocument &prefab)
        {
            // Registry identity is recorded separately. Header GUID/name/dependencies are save-derived and can differ before/after restart;
            // schema version, root identity and every authored entity field remain exact content inputs.
            PrefabAssetDocument content(prefab);
            content._header = AssetDocumentHeader{};
            content._header._format_version = prefab._header._format_version;
            JsonArchive archive;
            archive << content;
            return Hex(TextHash(archive.SaveToString()));
        }
        bool Bounds(const PrefabAssetDocument &prefab, ScatterSource &source, String &error)
        {
            if (prefab._entities.empty() || prefab._entities.size() > 64u)
            {
                error = "Scatter source Prefab must contain 1..64 entities";
                return false;
            }
            const auto root = std::find_if(prefab._entities.begin(), prefab._entities.end(), [&](const auto &row) { return row._guid == prefab._root; });
            if (root == prefab._entities.end() || root->_entity._transform_component._rotation != Math::Quaternion() ||
                root->_entity._transform_component._scale != Vector3f::kOne)
            {
                error = "Scatter v1 requires identity Prefab root rotation/scale; author scaled/rotated geometry on child entities";
                return false;
            }
            std::map<Guid, Math::Matrix4x4f> transforms;
            std::set<Guid> visiting;
            const auto transform = [&](auto &&self, const Guid &guid, Math::Matrix4x4f &output) -> bool
            {
                if (const auto cached = transforms.find(guid); cached != transforms.end())
                {
                    output = cached->second;
                    return true;
                }
                if (!visiting.insert(guid).second)
                    return false;
                const auto it = std::find_if(prefab._entities.begin(), prefab._entities.end(), [&](const auto &row) { return row._guid == guid; });
                if (it == prefab._entities.end())
                    return false;
                output = Math::Matrix4x4f::Identity();
                if (guid != prefab._root)
                {
                    Math::Matrix4x4f parent;
                    if (!self(self, it->_parent, parent))
                        return false;
                    const auto &local = it->_entity._transform_component;
                    output = Math::MatrixScale(local._scale) * Math::QuaternionToMatrix(local._rotation) *
                        Math::MatrixTranslation(local._position) * parent;
                }
                visiting.erase(guid);
                transforms.emplace(guid, output);
                return true;
            };
            source._bounds_min = Vector3f(std::numeric_limits<f32>::max());
            source._bounds_max = Vector3f(-std::numeric_limits<f32>::max());
            bool has_mesh = false;
            for (const auto &row : prefab._entities)
            {
                const auto &document = row._entity;
                if (document._has_skeleton_mesh_component || document._has_terrain_component || document._has_sprite_renderer_component ||
                    document._has_script_component || document._has_rigidbody_component || document._has_rigidbody_2d_component)
                {
                    error = "Scatter v1 supports static Prefab geometry; animated, scripted, Terrain or dynamic body sources are unsupported";
                    return false;
                }
                Math::Matrix4x4f relative;
                if (!transform(transform, row._guid, relative))
                {
                    error = "Scatter Prefab hierarchy is invalid";
                    return false;
                }
                if (!document._has_static_mesh_component)
                    continue;
                const Guid mesh_guid(document._static_mesh_component._mesh_guid);
                const auto mesh_record = AssetSystem::Get().Database().Find(mesh_guid);
                if (!ValidGuid(mesh_guid) || !mesh_record || mesh_record->_type != Render::Mesh::StaticType())
                {
                    error = "Scatter Prefab mesh metadata is missing or unsupported; no resource load was attempted";
                    return false;
                }
                const auto mesh = AssetSystem::Get().LoadSnapshot<Render::Mesh>(mesh_guid);
                if (!mesh || mesh->BoundBox().empty())
                {
                    error = "Scatter Prefab static mesh or its authoritative bounds could not be loaded";
                    return false;
                }
                const auto &bounds = mesh->GetBoundBox();
                for (u32 corner = 0u; corner < 8u; ++corner)
                {
                    const Vector3f local{corner & 1u ? bounds._max.x : bounds._min.x, corner & 2u ? bounds._max.y : bounds._min.y,
                                         corner & 4u ? bounds._max.z : bounds._min.z};
                    const auto point = Math::TransformCoord(relative, local);
                    for (u32 axis = 0u; axis < 3u; ++axis)
                    {
                        source._bounds_min[axis] = std::min(source._bounds_min[axis], point[axis]);
                        source._bounds_max[axis] = std::max(source._bounds_max[axis], point[axis]);
                    }
                }
                has_mesh = true;
            }
            if (!has_mesh)
                error = "Scatter source requires real static mesh bounds; no implicit tiny footprint is assumed";
            return has_mesh;
        }
        struct Plan
        {
            Scene *_scene = nullptr;
            Guid _asset_guid;
            ECS::Entity _terrain_entity = ECS::kInvalidEntity;
            Ref<const TerrainAsset> _snapshot;
            u64 _revision = 0u;
            u64 _scene_revision = 0u;
            Vector3f _translation;
            Vector3f _marker_translation;
            ScatterParams _params;
            Vector<Ref<const PrefabAssetDocument>> _prefabs;
            Vector<u64> _prefab_revisions;
            ScatterResult _result;
            String _config;
            String _marker_prefix;
            String _marker_tag;
            String _owner_prefix;
            Guid _marker_guid = Guid::EmptyGuid();
            std::map<String, ECS::Entity> _existing;
            AutomationArray _conflicts;
            u64 _conflict_count = 0u;
            void Conflict(String message)
            {
                ++_conflict_count;
                if (_conflicts.size() < 256u)
                    _conflicts.emplace_back(std::move(message));
            }
            u32 _create_count = 0u;
            u32 _unchanged_count = 0u;
        };
        String PlacementTag(const Plan &plan, const ScatterPlacement &placement)
        {
            return plan._owner_prefix + Hex(placement._stable_id);
        }
        String DocumentString(SceneEntityDocument document)
        {
            document._entity_id = 0u;
            document._hierarchy_component._sibling_index = 0u;
            JsonArchive archive;
            document.Serialize(archive);
            return archive.SaveToString();
        }
        bool Matches(const Plan &plan, ECS::Entity root, const ScatterPlacement &placement, String &reason)
        {
            const auto reject = [&](const char *message)
            {
                reason = message;
                return false;
            };
            const auto &prefab = *plan._prefabs[placement._source_index];
            const auto root_guid = plan._scene->GetEntityGuid(root);
            const auto instance = std::find_if(plan._scene->PrefabInstances().begin(), plan._scene->PrefabInstances().end(),
                [&](const auto &item) { return item._root_entity == root_guid && item._prefab_asset == placement._prefab_guid; });
            if (instance == plan._scene->PrefabInstances().end())
            {
                reason = "Prefab instance identity differs; expected asset=" + placement._prefab_guid.ToString();
                for (const auto &candidate : plan._scene->PrefabInstances())
                {
                    if (candidate._root_entity == root_guid)
                    {
                        reason += "; observed asset=" + candidate._prefab_asset.ToString();
                        break;
                    }
                }
                return false;
            }
            std::map<Guid, ECS::Entity> by_local;
            std::map<Guid, Guid> to_local;
            for (const auto entity : plan._scene->EntityView())
            {
                if (entity != root && !plan._scene->IsDescendantOf(entity, root))
                    continue;
                const auto *tag = plan._scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                if (!tag || tag->_prefab_entity.IsEmpty() || !by_local.emplace(tag->_prefab_entity, entity).second)
                    return reject("Prefab subtree has missing, duplicate or foreign local identity");
                to_local.emplace(plan._scene->GetEntityGuid(entity), tag->_prefab_entity);
            }
            if (by_local.size() != prefab._entities.size())
                return reject("Prefab subtree member count differs");
            for (const auto &row : prefab._entities)
            {
                const auto found = by_local.find(row._guid);
                if (found == by_local.end())
                    return reject("expected Prefab member is missing");
                if (row._guid != prefab._root)
                {
                    const auto *hierarchy = plan._scene->GetRegister().GetComponent<ECS::CHierarchy>(found->second);
                    const auto *parent_tag = hierarchy ? plan._scene->GetRegister().GetComponent<ECS::TagComponent>(hierarchy->_parent) : nullptr;
                    if (!parent_tag || parent_tag->_prefab_entity != row._parent)
                        return reject("Prefab child parent was modified");
                }
                auto actual = EntitySerializer::BuildEntityDocument(*plan._scene, found->second);
                actual._entity_guid = row._guid;
                actual._hierarchy_component._parent_guid = row._parent;
                for (auto &property : actual._script_component._properties)
                {
                    if (property._type == ECS::EScriptPropertyType::kEntity && to_local.contains(property._guid_value))
                        property._guid_value = to_local.at(property._guid_value);
                }
                auto expected = row._entity;
                expected._entity_guid = row._guid;
                expected._tag_component._prefab_entity = row._guid;
                if (expected._tag_component._name.empty())
                    expected._tag_component._name = row._name;
                expected._has_hierarchy_component = true;
                expected._hierarchy_component._parent_guid = row._parent;
                expected._hierarchy_component._enabled = row._enabled;
                if (row._guid == prefab._root)
                {
                    expected._has_transform_component = true;
                    expected._transform_component._position = placement._position - plan._marker_translation;
                    expected._transform_component._rotation = placement._rotation;
                    expected._transform_component._scale = placement._scale;
                    expected._tag_component._tag = PlacementTag(plan, placement);
                    expected._hierarchy_component._parent_guid = Guid::EmptyGuid();
                    actual._hierarchy_component._parent_guid = Guid::EmptyGuid();
                    // Attach matrix is derived legacy hierarchy bookkeeping, not an authored transform.
                    actual._hierarchy_component._inv_matrix_attach = expected._hierarchy_component._inv_matrix_attach;
                    const auto *hierarchy = plan._scene->GetRegister().GetComponent<ECS::CHierarchy>(root);
                    if (!hierarchy || plan._marker_guid.IsEmpty() || hierarchy->_parent != plan._scene->FindEntity(plan._marker_guid))
                        return reject("Scatter root parent differs from recipe marker");
                }
                const auto actual_text = DocumentString(actual), expected_text = DocumentString(expected);
                if (actual_text != expected_text)
                {
                    AutomationValue actual_value, expected_value;
                    if (AutomationJson::Read(actual_text, actual_value) && AutomationJson::Read(expected_text, expected_value))
                    {
                        const auto difference = [&](auto &&self, const AutomationValue &a, const AutomationValue &e, const String &path) -> String
                        {
                            if (a == e)
                                return {};
                            if (a.IsObject() && e.IsObject())
                            {
                                std::set<String> keys;
                                for (const auto &[key, ignored] : a.AsObject())
                                    keys.insert(key);
                                for (const auto &[key, ignored] : e.AsObject())
                                    keys.insert(key);
                                for (const auto &key : keys)
                                {
                                    const auto ai = a.AsObject().find(key), ei = e.AsObject().find(key);
                                    if (ai == a.AsObject().end() || ei == e.AsObject().end())
                                        return path + '.' + key + ": field presence differs";
                                    auto found = self(self, ai->second, ei->second, path + '.' + key);
                                    if (!found.empty())
                                        return found;
                                }
                            }
                            else if (a.IsArray() && e.IsArray())
                            {
                                if (a.AsArray().size() != e.AsArray().size())
                                    return path + ": array length differs";
                                for (size_t index = 0u; index < a.AsArray().size(); ++index)
                                {
                                    auto found = self(self, a.AsArray()[index], e.AsArray()[index], path + '[' + std::to_string(index) + ']');
                                    if (!found.empty())
                                        return found;
                                }
                            }
                            return path + ": expected=" + AutomationJson::Write(e).substr(0u, 128u) + " actual=" +
                                AutomationJson::Write(a).substr(0u, 128u);
                        };
                        reason = "Prefab member " + row._guid.ToString() + difference(difference, actual_value, expected_value, "document");
                    }
                    else
                        reason = "Prefab member serialized document differs: " + row._guid.ToString();
                    return false;
                }
            }
            return true;
        }
        AutomationResult Prepare(const AutomationObject &arguments, Plan &plan)
        {
            auto *resources = AssetSystem::TryGet();
            if (!resources || !resources->Database().IsOwnerThread())
                return Fail("unsupported_mode", "Scatter planning requires the existing main asset owner thread");
            plan._scene = SceneMgr::Get().ActiveScene();
            const Guid scene_guid(StringMember(arguments, "scene_guid"));
            if (!plan._scene || !ValidGuid(scene_guid) || plan._scene->AssetGuid() != scene_guid)
                return Fail(AutomationErrors::kSceneNotFound, "scene_guid must select the active scene");
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                return Fail(AutomationErrors::kEditorInPlayMode, "Scatter authoring requires Edit mode");
            plan._scene_revision = plan._scene->EditRevision();
            const auto *expected_scene = Member(arguments, "expected_scene_revision");
            if (!expected_scene || !expected_scene->IsInt() || expected_scene->AsInt(-1) < 0 || expected_scene->AsUInt() != plan._scene_revision)
                return Fail(AutomationErrors::kSceneRevisionConflict, "expected_scene_revision must equal the current scene integer edit revision");
            const Guid entity_guid(StringMember(arguments, "entity_guid"));
            plan._asset_guid = Guid(StringMember(arguments, "asset_guid"));
            plan._terrain_entity = plan._scene->FindEntity(entity_guid);
            const auto *component = plan._scene->IsValidEntity(plan._terrain_entity)
                ? plan._scene->GetRegister().GetComponent<ECS::TerrainComponent>(plan._terrain_entity) : nullptr;
            if (!ValidGuid(entity_guid) || !ValidGuid(plan._asset_guid) || !component || component->_terrain.GetGuid() != plan._asset_guid ||
                plan._scene->IsEntityPendingDelete(plan._terrain_entity) || !plan._scene->IsEntityEnabled(plan._terrain_entity) ||
                !plan._scene->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(plan._terrain_entity))
                return Fail(AutomationErrors::kEntityNotFound, "entity_guid must select an enabled live Terrain instance bound to asset_guid");
            String error;
            if (!ResolveTerrainTranslation(*plan._scene, plan._terrain_entity, plan._translation, &error) ||
                !ResolveTerrainTranslation(*plan._scene, plan._scene->SceneRoot(), plan._marker_translation, &error))
                return Fail("invalid_transform", error);
            plan._snapshot = resources->LoadSnapshot<TerrainAsset>(plan._asset_guid);
            plan._revision = resources->GetHandle<TerrainAsset>(plan._asset_guid).GetRevision();
            u64 expected_revision = 0u;
            if (!plan._snapshot || !ReadU64(arguments, "expected_revision", expected_revision) || expected_revision != plan._revision)
                return Fail("asset_revision_conflict", "expected_revision must equal the current Terrain decimal snapshot revision string");
            auto &params = plan._params;
            params._recipe_id = StringMember(arguments, "recipe_id");
            params._seed = static_cast<u32>(Member(arguments, "seed") ? Member(arguments, "seed")->AsUInt() : 0u);
            if (!TerrainAutomationAnalysis::ParseRegion(arguments, params._region, Vector3f(0), error))
                return Fail(AutomationErrors::kInvalidArgument, error);
            params._density = Float(arguments, "density", params._density);
            params._min_distance = Float(arguments, "min_distance", params._min_distance);
            params._max_instances = static_cast<u32>(Member(arguments, "max_instances") ? Member(arguments, "max_instances")->AsUInt() : 256u);
            params._candidate_budget = static_cast<u32>(Member(arguments, "candidate_budget") ? Member(arguments, "candidate_budget")->AsUInt() : 65536u);
            params._min_height = Float(arguments, "min_height", params._min_height);
            params._max_height = Float(arguments, "max_height", params._max_height);
            params._max_slope_deg = Float(arguments, "max_slope_deg", params._max_slope_deg);
            params._max_height_span = Float(arguments, "max_height_span", params._max_height_span);
            params._layer_guid = Guid(StringMember(arguments, "layer_guid"));
            params._min_layer_weight = Float(arguments, "min_layer_weight", 0.0f);
            params._include_mask_guid = Guid(StringMember(arguments, "include_mask_guid"));
            params._min_mask_value = static_cast<u8>(Member(arguments, "min_mask_value") ? Member(arguments, "min_mask_value")->AsUInt() : 1u);
            if (const auto *masks = Member(arguments, "exclude_mask_guids"))
            {
                for (const auto &value : masks->AsArray())
                    params._exclude_mask_guids.emplace_back(value.AsString());
            }
            params._scale_min = Float(arguments, "scale_min", 1.0f);
            params._scale_max = Float(arguments, "scale_max", 1.0f);
            params._yaw_min_deg = Float(arguments, "yaw_min_deg", 0.0f);
            params._yaw_max_deg = Float(arguments, "yaw_max_deg", 360.0f);
            params._align_to_normal = Member(arguments, "align_to_normal") && Member(arguments, "align_to_normal")->AsBool();
            params._normal_align_strength = Float(arguments, "normal_align_strength", 1.0f);
            const auto *sources = Member(arguments, "sources");
            if (!sources || !sources->IsArray())
                return Fail(AutomationErrors::kInvalidArgument, "sources array is required");
            AutomationArray source_identities;
            for (const auto &value : sources->AsArray())
            {
                const auto &object = value.AsObject();
                ScatterSource source;
                source._prefab_guid = Guid(StringMember(object, "prefab_guid"));
                source._weight = Float(object, "weight", 1.0f);
                if (const auto *offset = Member(object, "placement_offset"))
                {
                    const auto &array = offset->AsArray();
                    if (array.size() != 3u)
                        return Fail(AutomationErrors::kInvalidArgument, "placement_offset is an explicit XYZ meter tuple");
                    source._placement_offset = {static_cast<f32>(array[0].AsFloat()), static_cast<f32>(array[1].AsFloat()),
                        static_cast<f32>(array[2].AsFloat())};
                }
                const auto record = resources->Database().Find(source._prefab_guid);
                if (!ValidGuid(source._prefab_guid) || !record || record->_type != PrefabAssetDocument::StaticType())
                    return Fail(AutomationErrors::kAssetReferenceMissing, "Scatter source Prefab GUID metadata is missing or wrong type");
                const auto prefab = resources->LoadSnapshot<PrefabAssetDocument>(source._prefab_guid);
                if (!ValidGuid(source._prefab_guid) || !prefab || !Bounds(*prefab, source, error))
                    return Fail(AutomationErrors::kAssetReferenceMissing, error.empty() ? "Scatter source Prefab is missing" : error);
                plan._prefabs.emplace_back(prefab);
                plan._prefab_revisions.emplace_back(resources->GetHandle<PrefabAssetDocument>(source._prefab_guid).GetRevision());
                params._sources.emplace_back(source);
                source_identities.emplace_back(AutomationObject{{"guid", AutomationValue(source._prefab_guid.ToString())},
                    {"content_hash", AutomationValue(PrefabHash(*prefab))}, {"bounds_min", ToAutomationValue(source._bounds_min)},
                    {"bounds_max", ToAutomationValue(source._bounds_max)}});
            }
            if (!GenerateTerrainScatter(plan._snapshot->GetData(), plan._translation, params, plan._result, &error))
                return Fail(AutomationErrors::kInvalidArgument, error);
            AutomationObject config = arguments;
            for (const auto *key : {"expected_revision", "expected_scene_revision", "expected_placement_hash"})
                config.erase(key);
            config.emplace("algorithm_version", AutomationValue(kTerrainScatterVersion));
            config.emplace("source_content_hash", AutomationValue(Hex(TerrainContentHash(plan._snapshot->GetData()))));
            config.emplace("resolved_prefabs", AutomationValue(std::move(source_identities)));
            plan._config = Canonical(AutomationValue(std::move(config)));
            if (plan._config.size() > 32768u)
                return Fail(AutomationErrors::kInvalidArgument, "Scatter canonical persistent recipe exceeds 32KiB");
            plan._owner_prefix = "recipe:" + params._recipe_id + ':';
            plan._marker_prefix = plan._owner_prefix + "scatter_config:";
            plan._marker_tag = plan._marker_prefix + plan._config;
            for (const auto entity : plan._scene->EntityView())
            {
                if (plan._scene->IsSceneRoot(entity) || plan._scene->IsEntityPendingDelete(entity))
                    continue;
                const auto *tag = plan._scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                if (!tag || !tag->_tag.starts_with(plan._owner_prefix))
                    continue;
                if (tag->_tag.starts_with(plan._marker_prefix))
                {
                    if (!plan._marker_guid.IsEmpty() || tag->_tag != plan._marker_tag)
                        plan.Conflict("scatter recipe config differs or marker is ambiguous");
                    else
                        plan._marker_guid = plan._scene->GetEntityGuid(entity);
                    const auto *transform = plan._scene->GetRegister().GetComponent<ECS::TransformComponent>(entity);
                    const auto *hierarchy = plan._scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
                    if (!transform || transform->GetLocalPosition() != Vector3f::kZero || transform->GetLocalScale() != Vector3f::kOne ||
                        transform->GetLocalRotation() != Math::Quaternion() || !hierarchy || hierarchy->_parent != plan._scene->SceneRoot())
                        plan.Conflict("scatter marker transform or parent was modified");
                }
                else if (!plan._existing.emplace(tag->_tag, entity).second)
                    plan.Conflict("duplicate recipe ownership tag: " + tag->_tag);
            }
            std::set<String> expected_tags;
            u64 new_members = 0u;
            for (const auto &placement : plan._result._placements)
            {
                const auto tag = PlacementTag(plan, placement);
                expected_tags.insert(tag);
                const auto existing = plan._existing.find(tag);
                if (existing == plan._existing.end())
                {
                    ++plan._create_count;
                    new_members += plan._prefabs[placement._source_index]->_entities.size();
                }
                else
                {
                    String reason;
                    if (Matches(plan, existing->second, placement, reason))
                        ++plan._unchanged_count;
                    else
                        plan.Conflict("owned entity modified: " + tag + "; " + reason);
                }
            }
            for (const auto &[tag, entity] : plan._existing)
            {
                (void)entity;
                if (!expected_tags.contains(tag))
                    plan.Conflict("stale owned entity; automatic replacement/deletion unsupported: " + tag);
            }
            if (new_members > 1024u)
                return Fail(AutomationErrors::kInvalidArgument, "Scatter batch exceeds 1024 instantiated Prefab entity budget");
            if (!plan._existing.empty() && plan._marker_guid.IsEmpty())
                plan.Conflict("owned outputs have no unique matching persistent recipe marker");
            return AutomationResult::Ok();
        }
        AutomationValue Report(const Plan &plan)
        {
            AutomationObject rejected;
            for (const auto &[reason, count] : plan._result._rejected)
                rejected.emplace(reason, AutomationValue(count));
            AutomationArray placements;
            const auto count = std::min<size_t>(64u, plan._result._placements.size());
            for (size_t index = 0u; index < count; ++index)
            {
                const auto &placement = plan._result._placements[index];
                placements.emplace_back(AutomationObject{{"stable_id", AutomationValue(Hex(placement._stable_id))},
                    {"prefab_guid", AutomationValue(placement._prefab_guid.ToString())}, {"position", ToAutomationValue(placement._position)},
                    {"rotation", ToAutomationValue(placement._rotation)}, {"scale", ToAutomationValue(placement._scale)},
                    {"footprint_min", ToAutomationValue(placement._footprint_min)}, {"footprint_max", ToAutomationValue(placement._footprint_max)}});
            }
            AutomationObject diff{{"create", AutomationValue(plan._create_count)}, {"unchanged", AutomationValue(plan._unchanged_count)},
                {"conflicts", AutomationValue(plan._conflicts)}, {"conflict_count", AutomationValue(plan._conflict_count)},
                {"conflicts_truncated", AutomationValue(plan._conflict_count > plan._conflicts.size())},
                {"automatic_replace_delete_supported", AutomationValue(false)}};
            return AutomationValue(AutomationObject{{"asset_guid", AutomationValue(plan._asset_guid.ToString())},
                {"revision", AutomationValue(std::to_string(plan._revision))}, {"scene_guid", AutomationValue(plan._scene->AssetGuid().ToString())},
                {"scene_revision", AutomationValue(plan._scene->EditRevision())}, {"algorithm_version", AutomationValue(kTerrainScatterVersion)},
                {"recipe_id", AutomationValue(plan._params._recipe_id)}, {"placement_hash", AutomationValue(Hex(plan._result._placement_hash))},
                {"candidate_count", AutomationValue(plan._result._candidate_count)}, {"visited_candidates", AutomationValue(plan._result._visited_candidates)},
                {"accepted_count", AutomationValue(static_cast<u64>(plan._result._placements.size()))},
                {"unvisited_candidates", AutomationValue(plan._result._candidate_count - plan._result._visited_candidates)},
                {"footprint_cells", AutomationValue(plan._result._footprint_cells)}, {"cap_reached", AutomationValue(plan._result._cap_reached)},
                {"occupied_area_m2", AutomationValue(plan._result._occupied_area_m2)}, {"rejected", AutomationValue(std::move(rejected))},
                {"placements", AutomationValue(std::move(placements))}, {"sample_limit", AutomationValue(64u)},
                {"placements_truncated", AutomationValue(plan._result._placements.size() > count)}, {"diff", AutomationValue(std::move(diff))},
                {"can_apply", AutomationValue(plan._conflicts.empty())}, {"recipe_config", AutomationValue(plan._config)},
                {"scope", AutomationValue("local XZ region; world placements; conservative rotated Prefab AABB footprint, not arbitrary model collision; "
                    "ordinary static Prefab instances; create/identical replay only; no automatic owned replacement/deletion; explicit scene save required")}});
        }
        void AddProperty(AutomationTransaction &transaction, const String &entity, const char *component, const char *path, AutomationValue value)
        {
            AutomationTransactionOperation operation;
            operation._operation = "scene.set_property";
            operation._arguments = {{"target", AutomationValue(AutomationObject{{"entity_guid", AutomationValue(entity)},
                {"component_type", AutomationValue(component)}})}, {"property_path", AutomationValue(path)}, {"value", std::move(value)}};
            transaction._operations.emplace_back(std::move(operation));
        }
        AutomationResult Invoke(const AutomationObject &arguments, bool apply)
        {
            Plan plan;
            auto prepared = Prepare(arguments, plan);
            if (!prepared._success)
                return prepared;
            if (!apply)
                return AutomationResult::Ok(Report(plan));
            u64 expected_hash = 0u;
            if (!ReadU64(arguments, "expected_placement_hash", expected_hash, 16) || expected_hash != plan._result._placement_hash)
                return Fail(AutomationErrors::kRecipeConflict, "expected_placement_hash must equal a fresh scatter.preview placement_hash");
            if (!plan._conflicts.empty())
            {
                auto result = Fail(AutomationErrors::kRecipeConflict, "Scatter preview diff has owned configuration, stale or user-modified content conflicts");
                result._error._details.emplace("preview", Report(plan));
                return result;
            }
            if (plan._create_count == 0u && !plan._marker_guid.IsEmpty())
            {
                auto report = Report(plan);
                report.SetMember("status", AutomationValue("no_change"));
                return AutomationResult::Ok(std::move(report));
            }
            AutomationTransaction transaction;
            transaction._has_expected_scene_revision = true;
            transaction._expected_scene_revision = plan._scene_revision;
            String marker_reference = plan._marker_guid.IsEmpty() ? "$scatter_marker" : plan._marker_guid.ToString();
            if (plan._marker_guid.IsEmpty())
            {
                AutomationTransactionOperation marker;
                marker._operation = "scene.create_entity";
                marker._temporary_id = "scatter_marker";
                marker._arguments = {{"name", AutomationValue("Scatter " + plan._params._recipe_id)},
                    {"requested_guid", AutomationValue(Guid::Generate().ToString())}, {"undo_requires_empty", AutomationValue(true)}};
                transaction._operations.emplace_back(std::move(marker));
                AddProperty(transaction, marker_reference, "Ailu.ECS.TagComponent", "_tag", AutomationValue(plan._marker_tag));
            }
            for (const auto &placement : plan._result._placements)
            {
                if (plan._existing.contains(PlacementTag(plan, placement)))
                    continue;
                const auto temporary = "scatter_" + Hex(placement._stable_id);
                const auto reference = '$' + temporary;
                AutomationTransactionOperation instantiate;
                instantiate._operation = "scene.instantiate_prefab";
                instantiate._temporary_id = temporary;
                instantiate._arguments.emplace("prefab_guid", AutomationValue(placement._prefab_guid.ToString()));
                instantiate._arguments.emplace("expected_prefab_revision", AutomationValue(plan._prefab_revisions[placement._source_index]));
                AutomationArray identities;
                for (size_t index = 0u; index < plan._prefabs[placement._source_index]->_entities.size(); ++index)
                    identities.emplace_back(Guid::Generate().ToString());
                instantiate._arguments.emplace("requested_guids", AutomationValue(std::move(identities)));
                transaction._operations.emplace_back(std::move(instantiate));
                AutomationTransactionOperation parent;
                parent._operation = "scene.reparent_entity";
                parent._arguments = {{"entity_guid", AutomationValue(reference)}, {"new_parent_guid", AutomationValue(marker_reference)}};
                transaction._operations.emplace_back(std::move(parent));
                AddProperty(transaction, reference, "Ailu.ECS.TagComponent", "_tag", AutomationValue(PlacementTag(plan, placement)));
                AddProperty(transaction, reference, "Ailu.ECS.TransformComponent", "_local_transform._position",
                    ToAutomationValue(placement._position - plan._marker_translation));
                AddProperty(transaction, reference, "Ailu.ECS.TransformComponent", "_local_transform._rotation", ToAutomationValue(placement._rotation));
                AddProperty(transaction, reference, "Ailu.ECS.TransformComponent", "_local_transform._scale", ToAutomationValue(placement._scale));
            }
            // Commit-time recheck; planning/loading never grants authority to overwrite a newer CPU snapshot or Scene.
            if (AssetSystem::Get().GetHandle<TerrainAsset>(plan._asset_guid).GetRevision() != plan._revision ||
                AssetSystem::Get().GetHandle<TerrainAsset>(plan._asset_guid).Resolve() != plan._snapshot ||
                plan._scene->EditRevision() != plan._scene_revision || SceneMgr::Get().ActiveScene() != plan._scene)
                return Fail(AutomationErrors::kRecipeConflict, "Scatter source/Scene changed before commit");
            for (u32 index = 0u; index < plan._params._sources.size(); ++index)
            {
                if (AssetSystem::Get().GetHandle<PrefabAssetDocument>(plan._params._sources[index]._prefab_guid).GetRevision() !=
                    plan._prefab_revisions[index])
                    return Fail(AutomationErrors::kRecipeConflict, "Scatter Prefab source revision changed before commit");
            }
            const auto result = ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
            if (!result._success)
                return result;
            auto report = Report(plan);
            report.SetMember("status", AutomationValue("applied"));
            return AutomationResult::Ok(std::move(report));
        }
        AutomationParamDesc Field(const char *name, const char *description, Type type, bool required = false)
        {
            AutomationParamDesc field;
            field._name = name;
            field._description = description;
            field._type = type;
            field._required = required;
            field._strict = true;
            return field;
        }
        AutomationParamDesc Number(const char *name, const char *description, f64 minimum, f64 maximum, bool integer = false)
        {
            auto field = Field(name, description, integer ? Type::kInteger : Type::kFloat);
            field.SetRange(minimum, maximum);
            return field;
        }
        AutomationParamDesc Array(const char *name, const char *description, Type item_type, u32 minimum, u32 maximum)
        {
            auto field = Field(name, description, item_type);
            field._is_array = true;
            field._min_items = minimum;
            field._max_items = maximum;
            return field;
        }
        AutomationParamDesc Tuple(const char *name, const char *description, u32 size)
        {
            auto field = Array(name, description, Type::kFloat, size, size);
            field.SetRange(-1e9, 1e9);
            return field;
        }
        AutomationSchema Input(bool apply)
        {
            AutomationSchema schema;
            schema._params = {Field("scene_guid", "Active persistent scene GUID.", Type::kGuid, true),
                Field("entity_guid", "Enabled Terrain instance persistent GUID; translation-only.", Type::kGuid, true),
                Field("asset_guid", "Terrain asset GUID matching instance binding.", Type::kGuid, true),
                Field("expected_revision", "Required current Terrain snapshot decimal u64 string, not asset.save editing_revision.", Type::kString, true),
                Field("expected_scene_revision", "Required current scene integer edit revision.", Type::kInteger, true),
                Field("recipe_id", "Stable ASCII letters/numbers/underscore/hyphen, 1..96 characters. Changes require a new id.", Type::kString, true),
                Number("seed", "Independent candidate hash seed.", 0, 4294967295.0, true), TerrainAutomationAnalysis::RegionSchema(),
                Number("density", "Candidates per clipped region AABB square meter before region/filter/spacing rejection.", 0, 1000),
                Number("min_distance", "Minimum center distance meters; zero allowed. Bounds overlap is always rejected.", 0, 32768),
                Number("max_instances", "Maximum accepted roots, default256; <=1024 total prefab members per batch.", 1, 256, true),
                Number("candidate_budget", "ceil(AABB area*density) must fit, default65536; no unbounded retry.", 1, 65536, true),
                Number("min_height", "Minimum canonical local height meters; entire footprint source vertices checked.", -10000, 10000),
                Number("max_height", "Maximum canonical local height meters; entire footprint source vertices checked.", -10000, 10000),
                Number("max_slope_deg", "Maximum of all touching source-cell triangle slopes, degrees; conservative AABB footprint.", 0, 90),
                Number("max_height_span", "Maximum footprint source-vertex height span meters.", 0, 20000),
                Field("layer_guid", "Optional stable PBR layer GUID.", Type::kGuid),
                Number("min_layer_weight", "Minimum normalized selected layer weight in every touching footprint cell.", 0, 1),
                Field("include_mask_guid", "Optional include mask stable GUID; cell-centered UNorm8.", Type::kGuid),
                Number("min_mask_value", "Inclusive minimum include-mask byte in every touching footprint cell; default1.", 0, 255, true),
                Array("exclude_mask_guids", "All touching cells must be zero; protected masks always excluded.", Type::kGuid, 0, 8),
                Number("scale_min", "Uniform scale lower bound.", 0.001, 1000), Number("scale_max", "Uniform scale upper bound.", 0.001, 1000),
                Number("yaw_min_deg", "Yaw lower bound about chosen normal, degrees.", -36000, 36000),
                Number("yaw_max_deg", "Yaw upper bound about chosen normal, degrees.", -36000, 36000),
                Field("align_to_normal", "Optional geometric-normal alignment; trees normally false.", Type::kBool),
                Number("normal_align_strength", "Blend world-up toward geometric normal [0,1] before yaw.", 0, 1)};
            auto sources = Array("sources", "Static Prefabs, identity root scale/rotation, real mesh bounds, bottom anchored.", Type::kObject, 1, 16);
            sources._required = true;
            sources._fields = {Field("prefab_guid", "Existing PrefabAssetDocument GUID with 1..64 members.", Type::kGuid, true),
                Number("weight", "Positive source choice weight, default1.", 0.000001, 1e6),
                Tuple("placement_offset", "Explicit world XYZ meters after bottom anchoring, defaultzero.", 3u)};
            schema._params.emplace_back(std::move(sources));
            if (apply)
                schema._params.push_back(Field("expected_placement_hash", "Required 16 hex hash returned by matching scatter.preview.", Type::kString, true));
            return schema;
        }
        AutomationSchema Output()
        {
            AutomationSchema schema;
            schema._params = {Field("asset_guid", "Terrain asset GUID.", Type::kGuid, true),
                Field("revision", "Terrain snapshot decimal u64 string.", Type::kString, true),
                Field("scene_guid", "Persistent scene GUID.", Type::kGuid, true),
                Field("scene_revision", "Current scene integer edit revision.", Type::kInteger, true),
                Field("algorithm_version", "Persisted scatter algorithm version.", Type::kInteger, true),
                Field("recipe_id", "Stable recipe owner id.", Type::kString, true),
                Field("placement_hash", "16 hex hash of complete ordered placements.", Type::kString, true),
                Field("status", "Apply status applied/no_change; preview omits.", Type::kString),
                Field("cap_reached", "Stopped at max_instances; unvisited reported separately.", Type::kBool, true),
                Field("occupied_area_m2", "Sum of accepted nonoverlapping conservative projected AABB areas.", Type::kFloat, true),
                Field("placements_truncated", "Full output exceeds sample_limit; count/hash cover all.", Type::kBool, true),
                Field("sample_limit", "Maximum returned placements64.", Type::kInteger, true),
                Field("can_apply", "Diff contains no ownership conflicts.", Type::kBool, true),
                Field("recipe_config", "Canonical bounded persistent config JSON stored in ordinary recipe marker tag; <=32KiB.", Type::kString, true),
                Field("scope", "Limits and persistence responsibilities.", Type::kString, true)};
            for (const auto *key : {"candidate_count", "visited_candidates", "accepted_count", "unvisited_candidates", "footprint_cells"})
                schema._params.push_back(Field(key, "Actual complete bounded count.", Type::kInteger, true));
            auto rejected = Field("rejected", "Actual mutually exclusive candidate rejection counts; unvisited excluded.", Type::kObject, true);
            for (const auto *key : {"region", "surface", "height_or_slope", "layer", "include_mask", "footprint_outside", "footprint_height_or_slope",
                                    "footprint_mask", "footprint_layer_or_include_mask", "spacing_or_bounds_overlap"})
                rejected._fields.push_back(Field(key, "Candidate count for this reason, omitted when zero.", Type::kInteger));
            schema._params.emplace_back(std::move(rejected));
            auto placements = Array("placements", "First64 real planned placements; world transform with local projected footprint.", Type::kObject, 0, 64);
            placements._required = true;
            placements._fields = {Field("stable_id", "Recipe-local 16 hex identity, not ECS handle.", Type::kString, true),
                Field("prefab_guid", "Chosen Prefab GUID.", Type::kGuid, true), Tuple("position", "World XYZ meters.", 3),
                Tuple("rotation", "World XYZW unit quaternion.", 4), Tuple("scale", "Uniform scale XYZ.", 3),
                Tuple("footprint_min", "Conservative local XZ minimum meters.", 2), Tuple("footprint_max", "Conservative local XZ maximum meters.", 2)};
            schema._params.emplace_back(std::move(placements));
            auto diff = Field("diff", "Owned-scene diff; replacement/deletion explicitly unsupported rather than silently mutating.", Type::kObject, true);
            diff._fields = {Field("create", "Planned new roots.", Type::kInteger, true), Field("unchanged", "Identical existing roots.", Type::kInteger, true),
                Field("conflict_count", "Complete ownership conflict count.", Type::kInteger, true),
                Field("conflicts_truncated", "Only first256 reasons are returned; count remains complete.", Type::kBool, true),
                Field("automatic_replace_delete_supported", "Always false; existing scene deletion is a separate destructive action.", Type::kBool, true),
                Array("conflicts", "Stale/config/modified/ambiguous owner conflicts; apply rejects all before mutation.", Type::kString, 0, 256)};
            schema._params.emplace_back(std::move(diff));
            return schema;
        }
    }

    void AutomationScatterService::Register(EditorAutomationRegistry &registry)
    {
        for (const bool apply : {false, true})
        {
            AutomationMethodDesc descriptor;
            descriptor._name = apply ? "scatter.apply" : "scatter.preview";
            descriptor._description = apply
                ? "Apply a matching preview as one existing undoable Prefab/scene transaction. Requires asset/scene revisions and placement hash. "
                  "Create or exact replay only; modified/stale/config outputs conflict. No implicit save, replacement or deletion."
                : "Pure bounded deterministic Scatter preview over an immutable Terrain instance snapshot. Resolves actual static Prefab mesh bounds, "
                  "checks complete conservative footprints and reports real candidate/rejection/cap counts plus owned-scene diff. No Scene/Undo/file mutation.";
            descriptor._permission = apply ? EAutomationPermission::kSafeWrite : EAutomationPermission::kReadOnly;
            descriptor._run_mode = EAutomationRunMode::kEdit;
            descriptor._strict_input = true;
            descriptor._input_schema = Input(apply);
            descriptor._output_schema = Output();
            registry.Register(apply ? "scatter.apply" : "scatter.preview", std::move(descriptor),
                [apply](EditorAutomationContext &, const AutomationObject &arguments) { return Invoke(arguments, apply); });
        }
    }
}
