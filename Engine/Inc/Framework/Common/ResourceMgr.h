#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/TaskGroup.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Interface/IParser.h"

#include <chrono>
#include <functional>
#include <set>
#include <span>
#include <stdexcept>

namespace Ailu
{
    struct CpuAssetPayloadStats;
    class FileWatchService;
    class AnimationClip;
    class SkeletonAsset;
    namespace Build { struct PackageManifest; }
    namespace Render
    {
        class Material;
        class Shader;
        class ComputeShader;
    }
    using Render::Mesh;
    using Render::SkeletonMesh;
    using Render::Material;
    using Render::Texture;
    using Render::Texture2D;
    using Render::Texture3D;
    using Render::Shader;
    using Render::ComputeShader;
    using SystemPath = Path;

    // Runtime orchestration. Metadata and published payload ownership remain in Database and Registry respectively.
    class AILU_API ResourceMgr : public NonCopyable
    {
    public:
        using ResourceTask = std::function<bool()>;
        using AssetReloadedCallback = std::function<void(const Guid &)>;
        template<typename T> using OnLoadTaskCompleted = std::function<void(Ref<T>)>;
        inline const static std::set<String> kLDRImageExt = {".png", ".PNG", ".tga", ".TGA", ".jpg", ".JPG", ".JPEG"};
        inline const static std::set<String> kHDRImageExt = {".exr", ".EXR", ".hdr", ".HDR"};
        inline const static std::set<String> kMeshExt = {".obj", ".OBJ", ".fbx", ".FBX", ".gltf", ".GLTF"};
        inline const static std::set<String> kAudioExt = {".wav", ".WAV", ".mp3", ".MP3", ".flac", ".FLAC", ".ogg", ".OGG"};
        inline const static Array<String, 3> kPathScheme = {"engine://", "editor://", "project://"};

        static void Init();
        static void Shutdown();
        static ResourceMgr &Get();
        static ResourceMgr *TryGet();
        ResourceMgr();
        ~ResourceMgr();
        int Initialize(bool cpu_only = false);
        int Initialize(const ResourceMgrInitConfig &config);
        int MountProject(const ResourceMgrProjectMountConfig &config);
        void UnmountProject(const Path &fallback_cache_root = {});
        void BeginShutdown();
        void Drain();
        void ReleaseRuntimeResources();
        void Finalize();
        void Tick(f32 delta_time);

        const AssetDatabase &Database() const { return _database; }
        const AssetStorage &Storage() const { return _storage; }
        AssetEditor &Authoring() { return _editor; }
        const AssetEditor &Authoring() const { return _editor; }
        const AssetRegistry &GetAssetRegistry() const { return _asset_registry; }
        AssetRegistry &GetMutableAssetRegistry() { return _asset_registry; }
        u64 AssetNum() const { return _database.Size(); }
        u64 HandlerLoadCount() const { return _handler_load_count; }
        bool IsCpuOnly() const { return _cpu_only; }
        bool HasMountedDomain(EAssetDomain domain) const;
        AssetDependencyQuery GetAssetDependencies(const Guid &guid);
        bool GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &payload) const;
        void CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &stats, u32 max_objects = 0u);

        static const Path &EngineResRootPath() { return Get()._storage.Root(EAssetDomain::kEngine); }
        static const Path &EditorResRootPath() { return Get()._storage.Root(EAssetDomain::kEditor); }
        static const Path &ProjectRootPath() { return Get()._storage.ProjectRoot(); }
        static const Path &ProjectLibraryRootPath() { return Get()._storage.ProjectLibraryRoot(); }
        static bool HasRuntimeManifest() { return !Get()._storage.ManifestPath().empty(); }
        static Path GetResSysPath(const String &uri);
        static Path GetResSysPath(EAssetDomain domain, const String &relative);
        static String GetAssetUri(const Path &path);
        static String NormalizeAssetPath(const String &uri, EAssetDomain domain = EAssetDomain::kEngine);
        static EAssetDomain GetAssetPathDomain(const String &uri, EAssetDomain domain = EAssetDomain::kEngine);
        static bool TryNormalizeAssetUri(StringView input, String &uri, EAssetDomain domain = EAssetDomain::kEngine);
        static bool TryResolveAssetUri(StringView input, Path &path, EAssetDomain domain = EAssetDomain::kEngine);
        String GuidToAssetPath(const Guid &guid) const;
        String GetAssetPath(Object *object) const;
        Guid GetAssetGuid(Object *object) const;

        template<typename T> AssetHandle<T> GetAssetHandle(const Guid &guid) const
        {
            const auto record = _database.IsOwnerThread() ? _database.Find(guid) : std::optional<AssetRecord>{};
            return AssetHandle<T>(_asset_registry.FindHandle(record ? record->_guid : guid));
        }
        Ref<Object> Load(const String &uri, const ImportSetting *setting, const Type *type);
        template<typename T> Ref<T> Load(const String &uri, const ImportSetting *setting = nullptr)
        {
            return std::dynamic_pointer_cast<T>(Load(uri, setting, T::StaticType()));
        }
        template<typename T> Ref<T> Load(const Guid &guid, const ImportSetting *setting = nullptr)
        {
            const auto record = _database.Find(guid);
            if (!record)
                return nullptr;
            if (record->_sub_asset)
                return std::dynamic_pointer_cast<T>(LoadSubAsset(record->_guid, T::StaticType()));
            return Load<T>(record->_uri, setting);
        }
        template<typename T> AssetRef<T> LoadAssetRef(const String &uri, const ImportSetting *setting = nullptr)
        {
            auto object = Load<T>(uri, setting);
            AssetRef<T> reference;
            const auto record = _database.Find(NormalizeAssetPath(uri));
            if (record && object)
                reference.Set(record->_guid, std::move(object));
            return reference;
        }
        template<typename T> Ref<T> GetRef(const Guid &guid) const { return GetAssetHandle<T>(guid).ResolveMutableSnapshot(); }
        template<typename T> Ref<T> GetRef(const String &uri) const
        {
            const auto record = _database.Find(NormalizeAssetPath(uri));
            return record ? GetRef<T>(record->_guid) : nullptr;
        }
        template<typename T> Ref<T> GetRef(ObjectId object_id) const
        {
            return GetRef<T>(_asset_registry.FindCurrent(object_id)._guid);
        }
        // Existing raw borrows are limited to the owning preparation scope; M4 replaces remaining consumers with retained snapshots/pins.
        template<typename T> T *Get(const String &uri) const { return GetRef<T>(uri).get(); }
        template<typename T> T *Get(const Guid &guid) const { return GetRef<T>(guid).get(); }
        template<typename T> T *Get(ObjectId id) const { return GetRef<T>(id).get(); }
        template<typename T> void LoadAsync(const String &uri, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {})
        {
            RequireOwner();
            if (_is_shutting_down)
                return;
            auto copied = CopyImportSetting(setting, static_cast<const T *>(nullptr));
            _async_tasks.push([this, uri, copied = std::move(copied), callback = std::move(callback)]() mutable
            {
                if (!_is_shutting_down)
                {
                    auto object = Load<T>(uri, &copied);
                    if (callback)
                        callback(std::move(object));
                }
            });
        }
        template<typename T> void LoadAsync(const Guid &guid, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {})
        {
            const auto record = _database.Find(guid);
            if (record && !record->_sub_asset)
                LoadAsync<T>(record->_uri, setting, std::move(callback));
            else if (callback)
                _async_tasks.push([this, guid, callback = std::move(callback)]() { callback(Load<T>(guid)); });
        }
        bool ReloadAsset(const Guid &guid);
        bool ReimportAsset(const Guid &guid);
        void MarkAssetForReload(const Guid &guid, EAssetUpdateReason reason = EAssetUpdateReason::kSourceChanged);
        void Unregister(const Guid &guid);
        u64 AddAssetReloadedListener(AssetReloadedCallback callback);
        void RemoveAssetReloadedListener(u64 id);
        void SubmitTaskSync(ResourceTask task);
        void SubmitTaskSync(ResourceTask task, std::function<void(bool)> callback);
        static void SetFileWatchService(FileWatchService *service);
        static FileWatchService *GetFileWatchService();

        List<Ref<Mesh>> LoadExternalMesh(const Path &path, const MeshImportSetting &setting, List<Ref<AnimationClip>> &clips,
                                         Ref<SkeletonAsset> *skeleton = nullptr);
        Ref<Texture2D> LoadExternalTexture(const Path &path, const ImportSetting &setting);
        Ref<Shader> LoadExternalShader(const Path &path);
        Ref<ComputeShader> LoadExternalComputeShader(const Path &path);
        Vector<SubAssetLoadResult> BuildEmbeddedMaterialCandidates(const AssetRecord &owner, const Ref<Mesh> &mesh,
                                                                  std::span<const Guid> material_assets = {});
        IAssetHandler *FindAssetHandler(const Type *type) const;
        Ref<Object> LoadSubAsset(const Guid &guid, const Type *type);

    private:
        friend class AssetEditor;
        void RequireOwner() const;
        bool Reload(const Guid &guid, EAssetUpdateReason reason, bool force_reimport);
        AssetLoadResult PrepareCandidate(const AssetRecord &record, const ImportSetting *setting, bool force_reimport);
        AssetOperationResult CommitCandidate(AssetRecord record, AssetLoadResult candidate, EAssetUpdateReason reason,
                                              u64 requested_revision = 0u, u64 expected_snapshot_revision = 0u,
                                              Vector<AssetPublishedEvent> *deferred_events = nullptr);
        bool ReadDocumentRecord(const String &uri, AssetRecord &record, String &error) const;
        bool IndexSubAssets(const AssetRecord &owner, const Path &path, bool register_owner = false);
        void LoadAssetDB(const AssetMount &mount);
        void LoadRuntimeManifest(const Path &path);
        void RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root);
        void CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error = {});
        void NotifyPublishedGroup(std::span<const AssetPublishedEvent> events);
        static bool IsTypeCompatible(const Type *requested, const Type *actual);
        template<typename T> static ImportSetting CopyImportSetting(const ImportSetting *setting, const T *)
        {
            return setting ? *setting : ImportSetting::Default();
        }
        static TextureImportSetting CopyImportSetting(const ImportSetting *setting, const Texture2D *)
        {
            const auto *typed = dynamic_cast<const TextureImportSetting *>(setting);
            return typed ? *typed : TextureImportSetting::Default();
        }
        static MeshImportSetting CopyImportSetting(const ImportSetting *setting, const Mesh *)
        {
            const auto *typed = dynamic_cast<const MeshImportSetting *>(setting);
            return typed ? *typed : MeshImportSetting::Default();
        }
        static MeshImportSetting CopyImportSetting(const ImportSetting *setting, const SkeletonMesh *)
        {
            const auto *typed = dynamic_cast<const MeshImportSetting *>(setting);
            return typed ? *typed : MeshImportSetting::Default();
        }
        static ShaderImportSetting CopyImportSetting(const ImportSetting *setting, const Shader *)
        {
            const auto *typed = dynamic_cast<const ShaderImportSetting *>(setting);
            return typed ? *typed : ShaderImportSetting::Default();
        }
        static ShaderImportSetting CopyImportSetting(const ImportSetting *setting, const ComputeShader *)
        {
            const auto *typed = dynamic_cast<const ShaderImportSetting *>(setting);
            return typed ? *typed : ShaderImportSetting::Default();
        }
        struct PendingAssetReload
        {
            EAssetUpdateReason _reason = EAssetUpdateReason::kSourceChanged;
            std::chrono::steady_clock::time_point _last_dirty = std::chrono::steady_clock::now();
        };
        AssetDatabase _database;
        AssetRegistry _asset_registry;
        AssetStorage _storage;
        AssetEditor _editor;
        TaskGroup _task_group;
        Map<const Type *, Scope<IAssetHandler>> _handlers;
        Queue<std::function<void()>> _sync_tasks;
        Queue<std::function<void()>> _async_tasks;
        Queue<Guid> _pending_artifact_cleanup_guids;
        HashMap<Guid, PendingAssetReload, GuidHasher> _pending_reload_requests;
        Map<u64, AssetReloadedCallback> _reload_listeners;
        Vector<Guid> _active_loads;
        u64 _next_reload_listener_id = 0u;
        u64 _handler_load_count = 0u;
        bool _is_shutting_down = false;
        bool _is_committing = false;
        bool _is_notifying = false;
        bool _cpu_only = false;
        bool _read_only = false;
        bool _project_mounted = false;
        inline static FileWatchService *s_p_file_watch_service = nullptr;
    };
    using ResourceSystem = ResourceMgr;
}
