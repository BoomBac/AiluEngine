#pragma once

#include "LiveLinkCommandQueue.h"
#include "LiveLinkMeshCache.h"
#include "LiveLinkMaterialIndex.h"
#include "LiveLinkReuseCache.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetLoadTypes.h"
#include "Framework/Interface/ImportSettings.h"
#include <memory>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "Scene/EntityTypes.h"
#include "Render/Mesh.h"
#include "Render/Material.h"
#include "Render/Texture.h"

namespace Ailu
{
    namespace SceneManagement
    {
        class Scene;
    }
    struct AssetCreateRequest;

    struct LiveLinkPendingTexture
    {
        std::string _cache_key;
        Ref<Render::Texture2D> _texture;
        String _uri;
        String _source_reference;
        TextureImportSetting _settings;
        Path _external_source_path;
        String _source_hash;
    };

    class LiveLinkSession final
    {
    public:
        explicit LiveLinkSession(bool share_meshes = true, bool validate_mesh_data = false)
            : _mesh_cache(share_meshes ? 1024u * 1024u * 1024u : 0u), _validate_mesh_data(validate_mesh_data) {}
        ~LiveLinkSession();
        void Apply(const LiveLinkCommand& command) noexcept;
        void Clear() noexcept;
        bool SaveAssets(std::string &response, std::string &error);
        void TickPersistence() noexcept;
        void TickPreviewTextures() noexcept;
        bool PreviewMaterialsPending() const noexcept { return !_preview_material_payloads.empty(); }
        std::string PersistenceStatusJson() const;
        bool LastApplySucceeded() const noexcept { return _last_apply_succeeded; }
        bool LastObjectUpsertSucceeded() const noexcept { return _last_object_upsert_succeeded; }
        bool LastObjectReparentSucceeded() const noexcept { return _last_object_reparent_succeeded; }
        const std::string& LastObjectReparentDiagnostic() const noexcept { return _last_object_reparent_diagnostic; }
        size_t TrackedEntityCount() const noexcept { return _entities.size(); }

    private:
        bool Begin(const std::string& session_guid);
        String AssetPath(const std::string& category, const std::string& guid) const;
        String NewTextureVersionPath(const String &cache_key) const;
        bool UpsertObject(const std::string& payload);
        void UpdateObjectMaterialGuids(const std::string &object_guid, std::vector<std::string> new_guids);
        void RemoveObjectMaterialGuids(const std::string &object_guid) noexcept;
        void ClearObjectMaterialGuids() noexcept;
        bool UpsertInstanceBatch(const std::string& payload);
        bool UpsertMesh(const std::vector<unsigned char>& payload, bool prototype_only = false, bool transient = false);
        bool RegisterMesh(const Ref<Render::Mesh>& mesh);
        bool RegisterDeferred(const AssetCreateRequest &request, std::span<const AssetDependency> dependencies = {}, String source_hash = {});
        bool RegisterTextures(std::span<const LiveLinkPendingTexture> textures);
        void MarkAssetsCommitted();
        void DiscardUncommittedAssets() noexcept;
        void SavePendingAsset(const String &key);
        void PublishMesh(const std::string& guid, ECS::Entity entity, const Ref<Render::Mesh>& mesh,
                         const std::vector<u32>& material_slots, u64 revision, bool geometry_changed = true);
        void RetainMeshConsumerAssets(ECS::Entity entity, const Ref<Render::Mesh> &mesh, const Vector<Ref<Render::Material>> &materials);
        void RetainPrototypeMesh(const std::string &guid, const Ref<Render::Mesh> &mesh, bool transient);
        bool UpsertMaterial(const std::string& payload);
        bool QueuePreviewMaterial(const std::string &payload);
        void ResetPreviewTextures() noexcept;
        bool HasUnfinishedRefinement() const noexcept;
        Ref<Render::Texture2D> PreparedPreviewTexture(const String &key) const;
        bool PreviewTextureFailed(const String &key) const;
        void RebindRefinedTexture(const Guid &texture_guid, const Ref<Render::Texture2D> &previous_texture,
                                  const Ref<Render::Texture2D> &texture);
        bool RebindMaterialUsers(const std::string &material_guid);
        bool UpsertLight(const std::string& payload);
        bool UpsertCamera(const std::string& payload);
        bool UpsertSceneSettings(const std::string& payload);
        bool UpsertWorld(const std::string& payload);
        void End() noexcept;
        void ResetSceneState(bool keep_resource_facts = false) noexcept;
        bool CommitStagedScene();
        bool UseColdSources() const noexcept { return _cold_source_active && (_full_sync_active || _resolving_cold_material); }
        const LiveLinkReuse::SourceLease &ColdSourceLease(const Path &path);
        String SourceTextureKey(const Path &path, const TextureImportSetting &settings, const String &hash, String role = "Texture") const;
        void FinishColdSourceBatch() noexcept;
        bool _first_full_sync_seen = false, _cold_source_active = false, _last_sync_hashless = false;
        String _cold_batch_id;
        std::map<Path, std::unique_ptr<LiveLinkReuse::SourceLease>> _cold_source_leases;
        u64 _residency_batch = 0u;
        Ref<SceneManagement::Scene> _staging_scene;
        SceneManagement::Scene *_target_scene = nullptr;
        ObjectId _target_scene_id = 0u;
        void PrepareReuseScope(SceneManagement::Scene &scene, const std::string &source_guid);
        bool ReuseScopeMatches(SceneManagement::Scene &scene) const;
        Ref<Object> FindReusable(const String &key, const Type *type);
        void RememberReusable(const String &key, const Ref<Object> &object, String input = {}, String source_hash = {}) noexcept;
        bool AppendMaterialDependencies(String &signature, const Ref<Render::Material> &material) const;
        String CurrentReuseSemantic(const Ref<Object> &object, String document) const;

        struct PendingAsset
        {
            Guid _guid = Guid::EmptyGuid();
            String _uri;
            Weak<Object> _object;
            Weak<Object> _preview_snapshot;
            u64 _revision = 0u;
            u64 _edit_revision = 0u;
            ObjectId _scene_id = 0u;
            u64 _mount_epoch = 0u;
            String _source_reference;
            Path _external_source_path;
            String _source_hash;
            String _reuse_key;
            String _reuse_input;
            String _material_input;
            std::vector<std::pair<String, Guid>> _material_textures;
            std::optional<TextureImportSetting> _texture_settings;
            bool _committed = false;
            bool _preview_only = false;
        };
        std::unordered_map<String, PendingAsset> _pending_assets;
        struct PreviewTexture
        {
            Path _path;
            TextureImportSetting _settings;
            String _hash, _key, _uri;
            ExternalTexturePrepareTicket _ticket;
            Weak<Render::Texture2D> _texture;
            Ref<Render::Texture2D> _uploading;
            u64 _revision = 0u;
            bool _preview_done = false, _preview_failed = false, _full_done = false, _full_failed = false, _upload_is_full = false;
            bool _read_lease_source = false;
            String _error;
        };
        std::unordered_map<String, PreviewTexture> _preview_textures;
        std::unordered_map<std::string, std::string> _preview_material_payloads;
        std::unordered_map<std::string, std::vector<String>> _preview_material_inputs;
        std::unordered_map<std::string, bool> _preview_material_cold_sources;
        bool _preview_mode = false, _resolving_preview_material = false, _preview_committed = false;
        bool _resolving_cold_material = false;
        bool _preview_frame_ready = false;
        u64 _preview_gpu_ready_present_count = ~u64{0u};
        bool _saving_assets = false;
        std::string _save_error;
        std::vector<String> _save_keys;
        size_t _save_cursor = 0u;
        size_t _save_total = 0u;
        ObjectId _save_scene_id = 0u;
        u64 _save_mount_epoch = 0u;

        SceneManagement::Scene* _scene = nullptr;
        ECS::Entity _root_entity = ECS::kInvalidEntity;
        std::string _session_guid;
        std::string _world_revision;
        LiveLinkReuse::Cache _reuse_facts;
        String _reuse_scope;
        Weak<const AssetRegistryLifetime> _reuse_registry;
        u64 _reuse_mount_epoch = 0u;
        ObjectId _reuse_scene_id = 0u;
        bool _reuse_enabled = true;
        std::unordered_map<std::string, ECS::Entity> _entities;
        std::unordered_set<std::string> _seen;
        std::unordered_map<std::string, std::string> _parent_guids;
        std::unordered_map<std::string, std::string> _object_types;
        LiveLinkMaterialIndex::ObjectMaterials _entity_material_guids;
        LiveLinkMaterialIndex::MaterialUsers _material_users;
        std::unordered_map<std::string, std::vector<u32>> _mesh_material_slots;
        std::unordered_map<std::string, Ref<Render::Mesh>> _meshes;
        // Only logically pending prototypes: real entities own their demand through Scene, never through cache facts.
        std::unordered_map<std::string, AssetRef<Render::Mesh>> _prototype_assets;
        std::unordered_set<const Render::Mesh*> _transient_meshes;
        LiveLinkMeshCache _mesh_cache;
        bool _validate_mesh_data = false;
        std::unordered_map<std::string, AssetRef<Render::Material>> _materials;
        std::unordered_map<std::string, Ref<Render::Texture2D>> _textures;
        std::unordered_map<std::string, u64> _mesh_revisions;
        bool _last_apply_succeeded = false;
        bool _full_sync_active = false;
        bool _full_sync_failed = false;
        bool _staged_world_received = false;
        bool _staged_settings_received = false;
        bool _needs_full_resync = true;
        bool _last_object_upsert_succeeded = false;
        bool _last_object_reparent_succeeded = false;
        std::string _last_object_reparent_diagnostic;
    };
}
