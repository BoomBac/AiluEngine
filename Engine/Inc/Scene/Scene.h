#pragma once
#ifndef __SCENE_H__
#define __SCENE_H__
#include "Assets/AssetResidency.h"
#include <deque>
#include <unordered_set>
#include "Entity.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Transform.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/BVHNode.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/CpuPayload.h"
#include "Objects/Object.h"
#include "Scene/PrefabTypes.h"
#include "Scene/SceneLifetimeReference.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Scene/SceneStreamingTypes.h"
#include "Scene/WindField.h"
#include "generated/Scene.gen.h"


namespace Ailu
{
    class ScriptSystem;
    class WeatherController;
    struct WeatherRuntimeSnapshot;
    class SceneAssetDocument;
    class Physics3DRuntime;
    namespace Render
    {
        class Mesh;
        class Material;
        class GPUBuffer;
        class Camera;
    }
    namespace ECS
    {
        class Physics3DSystem;
        struct StaticMeshComponent;
    }
    namespace SceneManagement
    {
        struct LightingData
        {
            f32 _indirect_lighting_intensity = 0.25f;
        };
        class ISceneCommand;
        struct ResolvedAssetSet;
        class SceneStreamingSystem;
        struct SceneStreamingStats;
        struct SceneShutdownContext
        {
            ::Ailu::ScriptSystem *_scripts = nullptr;
        };
        struct SceneStructureDelta
        {
            u64 _from_revision = 0u;
            u64 _to_revision = 0u;
            Vector<ECS::Entity> _added_entities;
            Vector<ECS::Entity> _removed_entities;
            Vector<ECS::Entity> _reparented_entities;
            bool _requires_full_refresh = false;
        };
        ACLASS()
        class AILU_API Scene final : public Object, public ICpuPayloadProvider
        {
            GENERATED_BODY()
            friend class SceneMgr;
        public:
            Scene();
            explicit Scene(const String &name, bool create_render_resources = true);
            ~Scene();
            CpuPayloadUsage GetCpuPayloadUsage() const final;
            std::weak_ptr<SceneLifetimeReference> LifetimeReference() const;
            void Shutdown(SceneShutdownContext &context);
            ECS::Entity AddObject(String name = "");
            ECS::Entity AddObject(Ref<Render::Mesh> mesh, Ref<Render::Material> mat);
            ECS::Entity AddObject(Ref<Render::Mesh> mesh, const Vector<Ref<Render::Material>>& mats);
            ECS::Entity AddObject(String name, const Guid &requested_guid, bool attach_to_scene_root = true);
            ECS::Entity DuplicateEntity(ECS::Entity e);
            void RemoveObject(ECS::Entity entity);
            // Owner-thread rollback only: a newly created leaf, before any update/render can observe it.
            // Rejects extra components and pending deletion; never drains unrelated work.
            bool DiscardUnpublishedEntity(ECS::Entity entity);
            // Owner stable point only: no systems execute until the complete group commits.
            bool BeginEntityMutation(bool streaming_integration = false);
            void EndEntityMutation(bool commit);
            bool IsEntityMutationActive() const { return _entity_mutation_active; }
            // Streaming integration already owns the stable point and batches actual destruction with creation.
            void FlushStreamingDeletions();
            void RollbackCreatedEntities(std::span<const ECS::Entity> entities);
            // Nonempty channels replace only their own consumer bundle; null assets release that channel.
            void RetainAssets(Ref<const ResolvedAssetSet> assets, std::span<const ECS::Entity> owners = {}, String owner_key = {});
            bool HasUnsavedEdits() const { return _has_document_edits || _edit_revision != _saved_edit_revision; }

            // --- Hierarchy API (new) ---
            bool IsValidEntity(ECS::Entity entity) const;
            bool IsEntityPendingDelete(ECS::Entity entity) const;
            bool IsSceneRoot(ECS::Entity entity) const { return entity == _scene_root; }
            ECS::Entity SceneRoot() const { return _scene_root; }
            bool IsEntityEnabled(ECS::Entity entity) const;
            bool SetEntityEnabled(ECS::Entity entity, bool enabled);
            bool IsDescendantOf(ECS::Entity entity, ECS::Entity potential_ancestor) const;
            bool Reparent(ECS::Entity child, ECS::Entity new_parent, bool keep_world_transform = true);
            // Restore a same-Scene command snapshot, including an unparented entity and its exact sibling position.
            bool RestoreHierarchy(ECS::Entity child, const ECS::CHierarchy &before, const Transform *local_transform);
            bool Detach(ECS::Entity child, bool keep_world_transform = true);
            bool RenameEntity(ECS::Entity entity, const String& new_name);
            u64 StructureRevision() const { return _structure_revision; }
            u64 StreamingStructureRevision() const { return _streaming_structure_revision; }
            u64 NonStreamingStructureRevision() const { return _structure_revision - _streaming_structure_revision; }
            bool QueryStructureDelta(u64 since_revision, SceneStructureDelta &out_delta) const;

            // --- Edit revision ---
            // 任意用户可观察修改（属性编辑）时递增；结构修改由 TouchStructure 同时递增。
            u64 EditRevision() const { return _edit_revision; }
            void MarkEdited();
            // Known document/property edits do not invalidate software geometry or its TLAS.
            void MarkDocumentEdited();
            void InvalidateGeometry();
            void InvalidateTlas();
            bool GeometryDirty() const { return _dirty; }
            bool TlasDirty() const { return _tlas_dirty; }
            // 结构级修改（组件增删等）：Structure Revision + Edit Revision + Dirty。
            void MarkStructureChanged() { TouchStructure(); }
            // 供事务整体调整：整组只算一次 Edit Revision（方案第 21 节）。
            void SetEditRevision(u64 revision) { _edit_revision = revision; }
            // Owner transaction rollback after identity/publication checks; render invalidation deliberately remains dirty.
            void RestoreEditRevision(u64 revision, bool has_unsaved_edits)
            {
                _edit_revision = revision;
                _has_document_edits = has_unsaved_edits;
            }

            // --- Entity GUID identity API ---
            ECS::Entity FindEntity(const Guid &guid) const;
            const Guid &GetEntityGuid(ECS::Entity entity) const;
            // 返回实体持久 GUID 指针；实体无效或缺少 PersistentIdComponent 时返回 nullptr。
            const Guid *FindEntityGuid(ECS::Entity entity) const;
            bool HasEntityGuid(const Guid &guid) const;
            bool ValidateEntityGuidIndex() const;
            // 修复身份数据：为缺失/空 PersistentIdComponent 的 Entity 生成 GUID 并重建索引。
            // 仅用于保存前修复异常数据，不修改正常 Entity 的 GUID。
            bool EnsureValidEntityIdentities();

            // 场景自身的 Asset GUID（从场景文件 _header._guid 解析），用于跨场景持久引用校验。
            const Guid &AssetGuid() const { return _asset_guid; }
            void SetAssetGuid(const Guid &guid) { _asset_guid = guid; }
            // Optional screen-space game HUD asset. GameUIService instantiates it while this scene is
            // the active runtime scene, and releases it with the scene.
            const Guid &GameUIAssetGuid() const { return _game_ui_asset_guid; }
            void SetGameUIAssetGuid(const Guid &guid) { _game_ui_asset_guid = guid; }
            const WindFieldSnapshot &GetWindFieldSnapshot() const { return _wind_field_snapshot; }
            WeatherController &GetWeatherController();
            const WeatherRuntimeSnapshot &GetWeatherSnapshot() const;
            bool StreamingEnabled() const { return _streaming_enabled; }
            bool IsStreamingRuntime() const { return _streaming_runtime; }
            bool IsEditorStreaming() const { return _streaming_editor; }
            const SceneAssetDocument *StreamingAuthoringDocument() const { return _streaming_authoring_document.get(); }
            const std::unordered_set<Guid, GuidHasher> &StreamingEditorDeletedEntities() const { return _streaming_editor_deleted_entities; }
            const SceneStreamingBudget &GetStreamingBudget() const { return _streaming_budget; }
            bool SetStreamingBudget(const SceneStreamingBudget &budget);
            bool SetStreamingAuthoringSettings(bool enabled, const SceneStreamingBudget &budget, String *error = nullptr);
            u64 StreamingAuthoringRevision() const { return _streaming_authoring_revision; }
            const Vector<SceneStreamingConfigurationGroup> &StreamingGroups() const { return _streaming_groups; }
            bool SetStreamingGroups(const Vector<SceneStreamingConfigurationGroup> &groups, String *error = nullptr);
            bool SetStreamingEnabled(bool enabled);
            bool SetEntityStreamingSettings(const Guid &root_guid, const EntityStreamingSettings &settings);
            bool ClearEntityStreamingSettings(const Guid &root_guid);
            const HashMap<Guid, EntityStreamingSettings, GuidHasher> &StreamingSettings() const { return _streaming_settings; }

            void MarkDirty();
            void EnqueueSceneCommand(ISceneCommand *command, bool undo = false);
            const Vector<ECS::Entity> &EntityView() const;
            ECS::Entity Pick(const Ray &ray);
            Render::Camera *FindMainCamera();
            LightingData _light_data;
            Vector<ECS::StaticMeshComponent> GetAllStaticRenderable() const;
            const ECS::Register &GetRegister() const { return _register; }
            ECS::Register &GetRegister() { return _register; }
            // Owner-thread authored value. Runtime Lua matrix overrides are not written back here.
            const Physics3DCollisionConfig &GetPhysics3DCollisionConfig() const { return _physics3d_collision_config; }
            bool SetPhysics3DCollisionConfig(const Physics3DCollisionConfig &configuration, String &error);
            ECS::Physics3DSystem *EnablePhysics3D(Physics3DRuntime &runtime);
            void SetPhysics3DSimulating(bool simulating);
            void FixedUpdate(f32 fixed_delta_time);
            void UpdateRenderTransforms(f32 render_alpha);
            // Owner-thread preparation for independent scenes; does not run scripts, advance time or select a global camera.
            void PrepareForRender();
            const Vector<PrefabInstance> &PrefabInstances() const { return _prefab_instances; }
            Vector<PrefabInstance> &MutablePrefabInstances() { return _prefab_instances; }
            u32 EntityNum() const { return _register.EntityNum() - (_scene_root != ECS::kInvalidEntity ? 1u : 0u); }

            String AcquireName() const { return std::format("new_object_{}", EntityNum()); };
            Render::GPUBuffer *GetSceneMeshDataBuffer() const { return _scene_mesh_data.get(); };
            u32 TriangleCount() const { return _triangle_count; };
            //指示实际三角形数据在buffer中的偏移，计算时读取到node.start + offset来索引三角形
            u32 GetTriangleBufferOffset(ECS::Entity entity, u16 submesh_index) const 
            {
                const u64 key = (static_cast<u64>(entity) << 32u) | static_cast<u64>(submesh_index);
                if (_mesh_bvh_node_triangle_offset.contains(key))
                {
                    return _mesh_bvh_node_triangle_offset.at(key);
                }
                return 0;
            };
            Math::Vector2UInt GetBVHNodeRange(ECS::Entity entity, u16 submesh_index) const
            {
                const u64 key = (static_cast<u64>(entity) << 32u) | static_cast<u64>(submesh_index);
                if (_bvh_nodes_range.contains(key))
                {
                    return _bvh_nodes_range.at(key);
                }
                return Math::Vector2UInt::kZero;
            };
            [[nodiscard]] std::span<const BVHNode> GetBVHNodes() const { return {_tlas_nodes.data(), _tlas_nodes.size()}; };
            Render::GPUBuffer *GetBLASBuffer() const { return _blas_buffer.get(); };
            Render::GPUBuffer *GetTLASBuffer() const { return _tlas_buffer.get(); };
            u32 GetTLASNodeCount() const { return (u32) _tlas_nodes.size(); };
            u64 TlasRebuildCount() const { return _tlas_rebuild_count; }
            u64 SoftwareGeometryRebuildCount() const { return _software_geometry_rebuild_count; }
            u64 TlasSkippedRebuildCount() const { return _tlas_skipped_rebuild_count; }
            u32 GetBLASNodeCount() const { return _blas_node_count; };
            void EnsureSoftwareRayTracingData();
        private:
            void BeginUpdate();
            void BeginLateUpdate();
            void UpdateFixedScripts(f32 fixed_delta_time);
            void LateUpdate(f32 delta_time, f32 render_alpha);
            void UpdateScripts(f32 delta_time);
            void UpdateLateScripts(f32 delta_time, f32 render_alpha);
            void UpdateBounds();
            void UpdateCameras();
            void UpdateAccelerationStructures();
            void UpdateGpuSceneIfNeeded();
            void RefreshWindField(bool advance, f32 delta_time);
            void EndUpdate();
            void DeletePendingEntities();
            void Clear();
            void Update(f32 dt);
            bool RebuildBVHTree();
            void UpdateGpuScene();
            void ProcessSceneCommands();

            // --- Hierarchy helpers ---
            void TouchStructure(bool invalidate_geometry = true);
            void MarkDocumentDirty();
            void RefreshEntityEnabledInHierarchy(ECS::Entity entity, bool parent_enabled);
            bool UnlinkFromParent(ECS::Entity entity);
            bool LinkAsLastChild(ECS::Entity entity, ECS::Entity parent);
            void CollectSubtreePostOrder(ECS::Entity root, Vector<ECS::Entity>& result) const;

            // --- Entity GUID identity helpers ---
            Guid GenerateUniqueEntityGuid() const;
            bool RegisterEntityGuid(ECS::Entity entity, const Guid &guid);
            void UnregisterEntityGuid(ECS::Entity entity);
            void RebuildEntityGuidIndex();
            bool RejectStreamingStructureChange(ECS::Entity entity) const;
            bool IsStreamingConfiguredRoot(ECS::Entity entity) const;
            ECS::Entity CreateEntityInternal(String name, const Guid &requested_guid, bool attach_to_scene_root);

        private:
            struct QueuedSceneCommand
            {
                ISceneCommand *_command = nullptr;
                bool _undo = false;
            };

        private:
            bool _dirty = true;
            bool _is_editing_instance = false;
            bool _has_document_edits = false;
            bool _entity_mutation_active = false;
            bool _mutation_streaming_integration = false;
            bool _mutation_document_dirty = false;
            bool _mutation_document_edited = false;
            bool _mutation_geometry_dirty = false;
            bool _mutation_tlas_dirty = false;
            bool _mutation_structure = false;
            bool _mutation_old_dirty = false;
            bool _mutation_old_tlas_dirty = false;
            Vector<Guid> _mutation_created_streaming_guids;
            u64 _mutation_old_edit_revision = 0u;
            u64 _mutation_old_structure_revision = 0u;
            u64 _saved_edit_revision = 1u;
            struct PreparedAssetOwner
            {
                ECS::Entity _entity = ECS::kInvalidEntity;
                Ref<const ResolvedAssetSet> _assets;
                String _owner_key;
            };
            Vector<PreparedAssetOwner> _prepared_assets;
            bool _fixed_updating = false;
            bool _lifetime_stopped = false;
            mutable std::shared_ptr<SceneLifetimeReference> _lifetime_reference;
            bool _tlas_dirty = true;
            bool _tlas_over_capacity_warning_active = false;
            u32 _last_tlas_renderable_count = 0u;
            u64 _tlas_rebuild_count = 0u;
            u64 _software_geometry_rebuild_count = 0u;
            u64 _tlas_skipped_rebuild_count = 0u;
            struct TlasRenderable
            {
                ECS::Entity _entity;
                const Render::Mesh *_mesh;
                u32 _submesh_count;
                u64 _geometry_revision;
            };
            Vector<TlasRenderable> _tlas_renderables;
            u64 _structure_revision = 1u;
            u64 _streaming_structure_revision = 0u;
            u64 _edit_revision = 1u;
            SceneStructureDelta _pending_structure_delta;
            std::deque<SceneStructureDelta> _structure_deltas;
            u16 _total_renderable_count = 0u;
            ECS::Register _register;
            ECS::Entity _scene_root = ECS::kInvalidEntity;
            std::unordered_set<ECS::Entity> _pending_delete_entities;
            Vector<QueuedSceneCommand> _pending_scene_commands;
            Ref<Render::GPUBuffer> _scene_mesh_data;
            Ref<Render::GPUBuffer> _blas_buffer;
            Ref<Render::GPUBuffer> _tlas_buffer;
            u32 _triangle_count = 0u;
            u32 _blas_node_count = 0u;
            HashMap<u64, Math::Vector2UInt> _bvh_nodes_range;
            HashMap<u64, u32> _mesh_bvh_node_triangle_offset;//按 entity/submesh 记录三角形数据在 buffer 中的偏移
            Vector<BVHNode> _tlas_nodes;
            HashMap<Guid, ECS::Entity, GuidHasher> _guid_to_entity;
            Guid _asset_guid;
            Guid _game_ui_asset_guid;
            bool _streaming_enabled = false;
            bool _streaming_runtime = false;
            bool _streaming_editor = false;
            Ref<const SceneAssetDocument> _streaming_authoring_document;
            std::unordered_set<Guid, GuidHasher> _streaming_editor_deleted_entities;
            SceneStreamingBudget _streaming_budget;
            Vector<SceneStreamingConfigurationGroup> _streaming_groups;
            HashMap<Guid, EntityStreamingSettings, GuidHasher> _streaming_settings;
            u64 _streaming_authoring_revision = 0u;
            std::unordered_set<Guid, GuidHasher> _streaming_entities;
            Physics3DCollisionConfig _physics3d_collision_config;
            WindFieldSnapshot _wind_field_snapshot;
            struct WeatherSceneState
            {
                Ref<WeatherController> _controller;
                Guid _preset_applied = Guid::EmptyGuid();
                bool _wind_was_active = false;
                WeatherSceneState() = default;
                // Scene copies are runtime-isolated: authorship is in EnvironmentComponent only.
                WeatherSceneState(const WeatherSceneState &) {}
                WeatherSceneState &operator=(const WeatherSceneState &other)
                {
                    if (this != &other)
                    {
                        _controller.reset();
                        _preset_applied = Guid::EmptyGuid();
                        _wind_was_active = false;
                    }
                    return *this;
                }
            } _weather_runtime;
            bool _wind_updated_in_update = false;
            Vector<PrefabInstance> _prefab_instances;
        };

        class AILU_API SceneMgr : public NonCopyable
        {
        public:
            static SceneMgr& Get();
            static void Init();
            static void Shutdown();
        public:
            explicit SceneMgr(Physics3DRuntime *physics3d = nullptr);
            ~SceneMgr();
            void FixedUpdate(f32 fixed_delta_time);
            void Update(f32 delta_time);
            void LateUpdate(f32 delta_time, f32 render_alpha);
            void Tick(f32 delta_time);
            void MarkCurSceneDirty() { _p_current->MarkDirty(); };
            Ref<Scene> Create(String name);
            Ref<Scene> OpenScene(const String &scene_path);
            void SetEditorStreamingHostEnabled(bool enabled) { _editor_streaming_host_enabled = enabled; }
            // Player startup reads the document directly; enabled scenes are never eagerly instantiated first.
            bool OpenPlayerScene(const String &scene_path, String *error = nullptr);
            SceneStreamingSystem *Streaming() const { return _streaming.get(); }
            u64 StreamingCoordinatorGeneration() const { return _streaming_coordinator_generation; }
            bool IsEditorStreamingActive() const { return _p_current != nullptr && _p_current->IsEditorStreaming(); }
            void TickStreaming(f32 delta_time);
            bool WaitForStreamingReady(f32 timeout_seconds = 30.0f, String *error = nullptr);
            bool ReconfigureEditorStreaming(Scene &scene, const SceneAssetDocument &document, String *error = nullptr);
            static bool PrepareAssets(const SceneAssetDocument &document, ResolvedAssetSet &assets, String &error);
            static Ref<Scene> InstantiateDocument(const SceneAssetDocument &document, bool create_render_resources, String *error = nullptr);
            bool SaveScene(Scene &scene, String *error = nullptr);
            bool SaveAllScenes();
            void OpenTemporaryScene(Ref<Scene> scene, const Guid &prefab_asset_guid = Guid::EmptyGuid(),
                                    ECS::Entity prefab_root_entity = ECS::kInvalidEntity);
            void CloseTemporaryScene();
            void ShutdownScenes(SceneShutdownContext &context);
            bool IsTemporaryScene() const { return _temporary_scene != nullptr; }
            bool IsTemporaryPrefabScene() const { return IsTemporaryScene() && !_temporary_prefab_asset_guid.IsEmpty(); }
            bool HasTemporarySceneEdits() const
            {
                return IsTemporaryScene() && _temporary_scene->EditRevision() != _temporary_scene_initial_edit_revision;
            }
            const Guid &TemporaryPrefabAssetGuid() const { return _temporary_prefab_asset_guid; }
            ECS::Entity TemporaryPrefabRootEntity() const { return _temporary_prefab_root_entity; }
            Scene *ActiveScene() { return _p_current; }
            void EnterPlayMode();
            void ExitPlayMode();
            // Call after the render thread has consumed the previous frame's command stream.
            void ReleaseRetiredRuntimeScene();
            void EnterSimulateMode();
            void ExitSimulateMode();
            void SetPhysics3DPaused(bool paused) { _physics3d_paused = paused; }
            bool IsPhysics3DPaused() const { return _physics3d_paused; }
            void RequestPhysics3DStep() { if (_physics3d_paused) _physics3d_single_step = true; }
            bool IsPlaying() const { return _is_playing; }
            bool IsSimulating() const { return _is_simulating; }
        private:
            Ref<Scene> CreateStreamingRuntime(Ref<const SceneAssetDocument> document, bool create_render_resources, String *error,
                                              const Scene *editing_source = nullptr);
            Ref<Scene> CreateStreamingEditScene(Ref<const SceneAssetDocument> document, bool create_render_resources, String *error);
            void ActivatePlayScene(Ref<Scene> runtime_scene, Scene *source);
            void StopStreaming();
            // Open scenes retain their editing instances and registered identities until ShutdownScenes; Play clones are not assets.
            Map<String, Ref<Scene>> _all_scene;
            Map<String, AssetResidencyPin> _scene_asset_pins;
            Map<String, Ref<const SceneAssetDocument>> _scene_documents;
            Map<String, u64> _scene_document_revisions;
            AssetResidencyPin _temporary_prefab_pin;
            u16 _scene_index = 0u;
            Scene *_p_current = nullptr;
            Ref<Scene> _runtime_scene;
            Scope<SceneStreamingSystem> _streaming;
            Ref<const SceneAssetDocument> _streaming_document;
            std::weak_ptr<SceneLifetimeReference> _streaming_lifetime;
            std::weak_ptr<SceneLifetimeReference> _streaming_edit_source;
            u64 _streaming_source_edit_revision = 0u;
            u64 _streaming_source_structure_revision = 0u;
            AssetResidencyPin _streaming_document_pin;
            Vector<Guid> _streaming_editor_keepalive_roots;
            u64 _streaming_coordinator_generation = 1u;
            Scene *_runtime_scene_src = nullptr;
            Vector<Ref<Scene>> _retired_runtime_scenes;
            Ref<Scene> _temporary_scene;
            Scene *_scene_before_temporary = nullptr;
            Vector<Ref<Scene>> _retired_temporary_scenes;
            Guid _temporary_prefab_asset_guid;
            ECS::Entity _temporary_prefab_root_entity = ECS::kInvalidEntity;
            u64 _temporary_scene_initial_edit_revision = 0u;
            Vector<std::pair<ECS::Entity, Transform>> _transform_cache;
            Scene *_simulated_scene = nullptr;
            Physics3DRuntime *_physics3d = nullptr;
            bool _is_playing = false;
            bool _is_simulating = false;
            bool _physics3d_paused = false;
            bool _physics3d_single_step = false;
            bool _streaming_editor_disable_pending = false;
            bool _editor_streaming_host_enabled = false;
            bool _fixed_updating = false;
            Vector<std::function<void()>> _deferred_mode_commands;
        };
    }
}// namespace Ailu
#endif// !SCENE_H__
