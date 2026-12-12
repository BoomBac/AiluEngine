#pragma once

#include "Assets/AssetDatabase.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetLoader.h"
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
    struct AssetReferenceExtraction;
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
    class AILU_API AssetSystem : public NonCopyable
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
        static AssetSystem &Get();
        static AssetSystem *TryGet();
        AssetSystem();
        ~AssetSystem();
        int Initialize(bool cpu_only = false);
        int Initialize(const AssetSystemInitConfig &config);
        int MountProject(const AssetSystemProjectMountConfig &config);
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
        u64 AssetNum() const { return _database.Size(); }
        u64 HandlerLoadCount() const { return _handler_load_count; }
        bool IsCpuOnly() const { return _cpu_only; }
        bool HasMountedDomain(EAssetDomain domain) const;
        AssetDependencyQuery GetAssetDependencies(const Guid &guid);
        bool GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &payload) const;
        void CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &stats, u32 max_objects = 0u);
        AssetDiagnosticSnapshot GetAssetDiagnostics(bool include_payload = true) const;
        u64 AddPublishedListener(AssetRegistry::PublishedListener listener) { return _asset_registry.AddPublishedListener(std::move(listener)); }
        void RemovePublishedListener(u64 id) { _asset_registry.RemovePublishedListener(id); }
        u64 AddPublishedGroupListener(AssetRegistry::PublishedGroupListener listener)
        { return _asset_registry.AddPublishedGroupListener(std::move(listener)); }
        void RemovePublishedGroupListener(u64 id) { _asset_registry.RemovePublishedGroupListener(id); }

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

        template<typename T> AssetHandle<T> GetHandle(const Guid &guid) const
        {
            const auto record = _database.IsOwnerThread() ? _database.Find(guid) : std::optional<AssetRecord>{};
            return AssetHandle<T>(_asset_registry.FindHandle(record ? record->_guid : guid));
        }
        template<typename T> AssetHandle<T> GetHandle(const String &uri) const
        {
            if (!_database.IsOwnerThread())
                return {};
            const auto record = _database.Find(NormalizeAssetPath(uri));
            return record ? GetHandle<T>(record->_guid) : AssetHandle<T>{};
        }
        template<typename T> AssetHandle<T> GetHandle(ObjectId object_id) const
        {
            return GetHandle<T>(_asset_registry.FindCurrent(object_id)._guid);
        }
        Ref<Object> Load(const String &uri, const ImportSetting *setting, const Type *type);
        template<typename T> AssetRef<T> Load(const String &uri, const ImportSetting *setting = nullptr)
        {
            auto object = LoadSnapshot<T>(uri, setting);
            const auto record = _database.Find(NormalizeAssetPath(uri));
            return record && object ? AssetRef<T>::FromBinding(BindAssetReference(record->_guid)) : AssetRef<T>{};
        }
        template<typename T> AssetRef<T> Load(const Guid &guid, const ImportSetting *setting = nullptr)
        {
            RequireOwner();
            const auto record = _database.Find(guid);
            if (!record || !LoadSnapshot<T>(record->_guid, setting))
                return {};
            return AssetRef<T>::FromBinding(BindAssetReference(record->_guid));
        }
        // Explicit exact-version load for instance snapshots and short-lived owner preparation; no implicit residency demand.
        template<typename T> Ref<T> LoadSnapshot(const String &uri, const ImportSetting *setting = nullptr)
        {
            return std::dynamic_pointer_cast<T>(Load(uri, setting, T::StaticType()));
        }
        template<typename T> Ref<T> LoadSnapshot(const Guid &guid, const ImportSetting *setting = nullptr)
        {
            const auto record = _database.Find(guid);
            if (!record)
                return nullptr;
            if (record->_sub_asset)
                return std::dynamic_pointer_cast<T>(LoadSubAsset(record->_guid, T::StaticType()));
            return LoadSnapshot<T>(record->_uri, setting);
        }
        AssetLoadTicket RequestLoad(const Guid &guid, const Type *type, AssetLoadOptions options = {}, AssetLoader::Completion callback = {});
        AssetLoadTicket RequestLoad(const String &uri, const Type *type, AssetLoadOptions options = {}, AssetLoader::Completion callback = {});
        AssetLoadTicket RequestReload(const Guid &guid, bool force_reimport = false,
                                      EAssetUpdateReason reason = EAssetUpdateReason::kSourceChanged);
        AssetLoadStatus QueryLoad(AssetLoadTicket ticket) const;
        void CancelLoad(AssetLoadTicket ticket);
        AssetLoadStatus WaitLoad(AssetLoadTicket ticket);
        void ReleaseLoad(AssetLoadTicket ticket);
        void SetLoadBudget(AssetLoadBudget budget);
        AssetLoadDiagnostics LoadDiagnostics() const;
        template<typename T> void LoadAsync(const String &uri, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {})
        {
            RequireOwner();
            String error;
            const auto record = ResolveLoadRecord(uri, T::StaticType(), error);
            const auto completed = [callback = std::move(callback)](const AssetLoadStatus &status)
            {
                if (callback)
                    callback(std::dynamic_pointer_cast<T>(status._object));
            };
            if (!record)
            {
                _loader->Reject({}, error, completed, true);
                return;
            }
            AssetLoadOptions options;
            if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
                options._defer_shader_compile = shader_setting->_defer_compile;
            _loader->Request(record->_guid, T::StaticType(), options, completed, setting && setting->_is_reimport,
                             setting && setting->_is_reimport, EAssetUpdateReason::kInitialLoad, true);
        }
        template<typename T> void LoadAsync(const Guid &guid, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {})
        {
            RequireOwner();
            AssetLoadOptions options;
            if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
                options._defer_shader_compile = shader_setting->_defer_compile;
            _loader->Request(guid, T::StaticType(), options, [callback = std::move(callback)](const AssetLoadStatus &status)
            {
                if (callback)
                    callback(std::dynamic_pointer_cast<T>(status._object));
            }, setting && setting->_is_reimport, setting && setting->_is_reimport, EAssetUpdateReason::kInitialLoad, true);
        }
        bool ReloadAsset(const Guid &guid);
        void MarkAssetForReload(const Guid &guid, EAssetUpdateReason reason = EAssetUpdateReason::kSourceChanged);
        void Unregister(const Guid &guid, bool invalidate_pins = false);
        void UnregisterBatch(std::span<const Guid> guids, bool invalidate_pins = false);
        void ValidateResidencyBinding(const Object &consumer, const Guid &dependency, const Object *exact = nullptr) const;
        AssetResidencyPin PinAsset(const Guid &guid, EAssetPinReason reason = EAssetPinReason::kConsumer);
        AssetReferenceBinding BindAssetReference(const Guid &guid, EAssetPinReason reason = EAssetPinReason::kConsumer);
        template<typename T> AssetRef<T> Acquire(const Guid &guid, AssetLoadOptions options = {}, EAssetPinReason reason = EAssetPinReason::kConsumer)
        {
            RequireOwner();
            const auto record = _database.Find(guid);
            if (!record || !IsTypeCompatible(T::StaticType(), record->_type))
                return {};
            auto reference = AssetRef<T>::FromBinding(BindAssetReference(record->_guid, reason));
            if (reference.IsAssigned())
                _loader->Request(record->_guid, T::StaticType(), options, {}, false, false, EAssetUpdateReason::kInitialLoad, true);
            return reference;
        }
        void SetResidencyBudget(AssetResidencyBudget budget);
        AssetResidencyDiagnostics ResidencyDiagnostics() const;
        u64 EvictUnused();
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
                                                                  std::span<const Guid> material_assets = {},
                                                                  std::span<const AssetDependencySnapshot> dependencies = {},
                                                                  bool dependencies_prepared = false);
        IAssetHandler *FindAssetHandler(const Type *type) const;
        Ref<Object> LoadSubAsset(const Guid &guid, const Type *type);

    private:
        friend class AssetEditor;
        friend class AssetLoader;
        friend struct AssetSystemTestAccess;
        void RequireOwner() const;
        bool HasResidencyPath(const Guid &from, const Guid &to) const;
        void RefreshDirtyResidency(const Guid &guid) noexcept;
        void InstallVersionResidency(const AssetLoadResult &candidate);
        Ref<AssetVersionResidency> SpecializeVersionResidency(const Ref<Object> &object, const Ref<AssetVersionResidency> &residency);
        Ref<AssetVersionResidency> PrepareVersionResidency(const Guid &owner, StringView type_name, StringView document, String &error);
        Ref<AssetVersionResidency> PrepareVersionResidency(const Guid &owner, StringView type_name,
                                                           const AssetReferenceExtraction &extracted, String &error);
        u64 TrimResidency(bool force);
        void TrackRetired(std::span<const Ref<Object>> objects) noexcept;
        bool Reload(const Guid &guid, EAssetUpdateReason reason, bool force_reimport);
        AssetOperationResult CommitCandidate(AssetRecord record, AssetLoadResult candidate, EAssetUpdateReason reason,
                                              u64 requested_revision = 0u, u64 expected_snapshot_revision = 0u,
                                              Vector<AssetPublishedEvent> *deferred_events = nullptr);
        bool ReadDocumentRecord(const String &uri, AssetRecord &record, String &error) const;
        std::optional<AssetRecord> ResolveLoadRecord(const String &uri, const Type *type, String &error);
        bool IndexSubAssets(const AssetRecord &owner, const Path &path, bool register_owner = false);
        void LoadAssetDB(const AssetMount &mount);
        void LoadRuntimeManifest(const Path &path);
        void RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root);
        void CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error = {},
                                     Vector<AssetDependencyOrigin> origins = {});
        void NotifyPublishedGroup(std::span<const AssetPublishedEvent> events);
        static bool IsTypeCompatible(const Type *requested, const Type *actual);
        struct PendingAssetReload
        {
            EAssetUpdateReason _reason = EAssetUpdateReason::kSourceChanged;
            std::chrono::steady_clock::time_point _last_dirty = std::chrono::steady_clock::now();
        };
        AssetDatabase _database;
        AssetRegistry _asset_registry;
        AssetStorage _storage;
        AssetEditor _editor;
        Scope<AssetLoader> _loader;
        Map<const Type *, Scope<IAssetHandler>> _handlers;
        Queue<std::function<void()>> _sync_tasks;
        Queue<Guid> _pending_artifact_cleanup_guids;
        HashMap<Guid, PendingAssetReload, GuidHasher> _pending_reload_requests;
        Map<u64, AssetReloadedCallback> _reload_listeners;
        u64 _next_reload_listener_id = 0u;
        u64 _handler_load_count = 0u;
        AssetResidencyBudget _residency_budget;
        HashMap<Guid, AssetResidencyPin, GuidHasher> _dirty_pins;
        HashMap<Guid, std::chrono::steady_clock::time_point, GuidHasher> _unused_since;
        u64 _observed_residency_epoch = UINT64_MAX;
        u64 _observed_catalog_revision = UINT64_MAX;
        std::chrono::steady_clock::time_point _earliest_unused_observation = std::chrono::steady_clock::time_point::max();
        u64 _trim_scan_count = 0u;
        Vector<Weak<Object>> _retired_versions;
        u64 _evicted_groups = 0u;
        u64 _retirement_tracking_failures = 0u;
        u64 _dirty_pin_failures = 0u;
        bool _is_trimming = false;
        bool _unmounting_project = false;
        bool _is_shutting_down = false;
        bool _is_committing = false;
        bool _is_notifying = false;
        bool _cpu_only = false;
        bool _read_only = false;
        bool _project_mounted = false;
        inline static FileWatchService *s_p_file_watch_service = nullptr;
    };
}
