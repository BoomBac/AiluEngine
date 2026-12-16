#pragma once
#ifndef __ENTITY_SERIALIZER_H__
#define __ENTITY_SERIALIZER_H__

#include "Scene/EntityTypes.h"
#include "Framework/Core/Containers/Map.h"
#include "Assets/AssetCommon.h"
#include "Assets/AssetRef.h"
#include <span>
#include <algorithm>

namespace Ailu
{
    class PrefabAssetDocument;
    class SceneAssetDocument;
    namespace Render { class Material; }
    struct SceneEntityDocument;
}

namespace Ailu::SceneManagement
{
    class Scene;
    struct SceneStreamingGroupDescriptor;

    // Transaction-owned prepared resources. This is neither a current-version cache nor a second pin-count authority.
    struct ResolvedAssetSet
    {
        Vector<AssetDependencySnapshot> _snapshots;
        Vector<AssetReferenceBinding> _bindings;
        HashMap<Guid, Guid, GuidHasher> _binding_aliases;
        HashMap<Guid, Vector<Ref<Render::Material>>, GuidHasher> _embedded_materials;
        Vector<Guid> _allowed_unresolved;

        template<typename T> Ref<T> Resolve(const Guid &guid) const
        {
            for (const auto &snapshot : _snapshots)
            {
                if (snapshot._guid == guid)
                    return std::dynamic_pointer_cast<T>(snapshot._object);
            }
            return nullptr;
        }
        template<typename T> AssetRef<T> Reference(const Guid &guid) const
        {
            const auto alias = _binding_aliases.find(guid);
            const Guid &canonical = alias == _binding_aliases.end() ? guid : alias->second;
            for (const auto &binding : _bindings)
            {
                if (binding._guid == canonical)
                    return AssetRef<T>::FromBinding(binding);
            }
            return {};
        }
        bool AllowsUnresolved(const Guid &guid) const
        {
            return std::find(_allowed_unresolved.begin(), _allowed_unresolved.end(), guid) != _allowed_unresolved.end();
        }
    };

    // Engine owns the shared control block/destructor when prepared resources escape an unloadable plugin.
    [[nodiscard]] AILU_API Ref<ResolvedAssetSet> CreateResolvedAssetSet();

    struct EntityLoadContext
    {
        const ResolvedAssetSet *_assets = nullptr;
        Ref<const ResolvedAssetSet> _asset_owner;
        bool _preserve_guid = true;
        bool _allow_legacy_repair = false;
        bool _join_existing_mutation = false;
        u32 _scene_format_version = 4u;
    };

    class AILU_API EntitySerializer
    {
    public:
        // Clone an entity as a regular scene entity. Persistent identity and hierarchy links are always regenerated.
        static ECS::Entity CloneEntity(Scene &scene, ECS::Entity source);
        // Clone a complete hierarchy while preserving local transforms and parent-child relationships.
        static ECS::Entity CloneSubtree(Scene &scene, ECS::Entity source_root);
        // Builds the persistent entity document shared by Scene and Prefab serialization.
        static SceneEntityDocument BuildEntityDocument(const Scene &scene, ECS::Entity entity, u32 sibling_index = 0u);
        // Pure document validation; does not construct a Scene, resolve resources or perform IO.
        static bool ValidateDocuments(std::span<const SceneEntityDocument> documents, u32 scene_format_version,
                                      bool allow_legacy_repair, String *error = nullptr);
        // Runs only at an owner stable point; all resource requests must have completed before this call.
        static bool InstantiateEntities(Scene &scene, std::span<const SceneEntityDocument> documents, const EntityLoadContext &context,
                                        Vector<ECS::Entity> &out_entities, String *error = nullptr);
        // Clears only runtime handles/state after a deep ECS clone; authored and exact resource bindings remain intact.
        static void ResetRuntimeState(Scene &scene);
        static bool BuildSceneDocument(const Scene &scene, SceneAssetDocument &document, String *error = nullptr,
                                       bool validate_streaming = true);
        static bool ValidateStreamingComponents(const Scene &scene, const Vector<SceneStreamingGroupDescriptor> &groups,
                                                String *error = nullptr);
        // Serializes a Scene subtree into a Prefab document using Prefab-local entity GUIDs.
        static bool SerializeSubtree(const Scene &scene, ECS::Entity source_root, PrefabAssetDocument &prefab);

    private:
        static void CopyComponents(Scene &scene, ECS::Entity source, ECS::Entity target);
        static void RemapEntityReferences(Scene &scene, const HashMap<ECS::Entity, ECS::Entity> &entity_map);
        static void ResetRuntimeComponentState(Scene &scene, ECS::Entity target);
        static void CollectSubtree(const Scene &scene, ECS::Entity entity, Vector<ECS::Entity> &entities);
        static String AcquireDuplicateName(const Scene &scene, StringView source_name);
    };
}

#endif
