#pragma warning(push)
#pragma warning(disable : 4251)//disable dll export warning

#pragma once

#include <stdexcept>
#ifndef __RESOURCE_MGR_H__
#define __RESOURCE_MGR_H__
#include "Framework/Common/NonCopyable.h"
#include "Framework/Common/Path.h"
#include "Assets/Asset.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/TaskGroup.h"
#include "Framework/Interface/IParser.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Core/Containers/Vector.h"
#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <span>
#include <unordered_map>
#include <utility>
#include <variant>

namespace Ailu
{
    namespace Build
    {
        struct PackageManifest;
    }

    struct CpuAssetPayloadStats;
    class DerivedDataCache;
    class SkeletonAsset;
    class AnimationClip;
    namespace Render
    {
        struct Font;
        class Mesh;
        class SkeletonMesh;
        class Material;
        class Texture;
        class Texture2D;
        class Texture3D;
        class Shader;
        class ComputeShader;
    }
}

namespace Ailu
{
    struct CpuAssetPayloadStats;
    using Render::Mesh;
    using Render::SkeletonMesh;
    using Render::Material;
    using Render::Texture;
    using Render::Texture2D;
    using Render::Texture3D;
    using Render::Shader;
    using Render::ComputeShader;
    using Render::Font;

    class Project;
    class FileWatchService;
    using SystemPath = Path;

    struct AILU_API AssetOperationResult
    {
        bool _success = false;
        bool _reused = false;
        Asset *_asset = nullptr;
        String _code;
        String _message;
    };

    struct AssetEditPublication
    {
        u64 _revision = 0u;
        u64 _snapshot_revision = 0u;
    };

    struct AILU_API RuntimeResourceResult
    {
        bool _success = false;
        Guid _guid = Guid::EmptyGuid();
        String _code;
        String _message;
    };

    class AILU_API ResourceMgr : public NonCopyable
    {
    public:
        struct SubAssetEntry
        {
            Guid _guid = Guid::EmptyGuid();
            String _name;
            const Type *_type = nullptr;
        };

        static void Init();
        static void Shutdown();
        static ResourceMgr& Get();
        static ResourceMgr* TryGet();
        using ResourcePoolContainer = Map<String, Ref<Object>>;
        using ResourcePoolContainerIter = ResourcePoolContainer::iterator;
        using ResourcePoolLut = Map<ObjectId, ResourcePoolContainer::iterator>;
        using ResourceTypeLut = Map<const Type *, Vector<ResourcePoolContainerIter>>;
        using ResourceTask = std::function<bool()>;
        using OnResourceTaskCompleted = std::function<void(Ref<void> asset)>;
        template<typename T>
        using OnLoadTaskCompleted = std::function<void(Ref<T> asset)>;
        inline const static std::set<String> kLDRImageExt = {".png", ".PNG", ".tga", ".TGA", ".jpg", ".JPG", ".jpg", ".JPEG"};
        inline const static std::set<String> kHDRImageExt = {".exr", ".EXR", ".hdr", ".HDR"};
        inline const static std::set<String> kMeshExt = {".obj", ".OBJ", ".fbx", ".FBX", ".gltf", ".GLTF"};
        inline const static std::set<String> kAudioExt = {".wav", ".WAV", ".mp3", ".MP3", ".flac", ".FLAC", ".ogg", ".OGG"};
        inline const static Array<String,3> kPathScheme = {"engine://","editor://","project://"};

    public:
        static const Path &EngineResRootPath() { return Get()._storage.Root(EAssetDomain::kEngine); }
        static const Path &EditorResRootPath() { return Get()._storage.Root(EAssetDomain::kEditor); }
        static const Path &ProjectRootPath() { return Get()._storage.ProjectRoot(); }
        static const Path &ProjectLibraryRootPath() { return Get()._storage.ProjectLibraryRoot(); }
        static bool HasRuntimeManifest() { return !Get()._storage.ManifestPath().empty(); }
        const AssetStorage &Storage() const { return _storage; }
        bool GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const;
        void CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &out_stats, u32 max_objects = 0u);

        static Path GetResSysPath(const String &p);
        static String GetAssetUri(const Path &path);
        static Path GetResSysPath(EAssetDomain domain, const String &relative_path);
        static String NormalizeAssetPath(const String &asset_path, EAssetDomain default_domain = EAssetDomain::kEngine);
        static EAssetDomain GetAssetPathDomain(const String &asset_path,
                                               EAssetDomain default_domain = EAssetDomain::kEngine);
        // Logical URIs use UTF-8; filesystem locations are resolved at the native path boundary.
        static bool TryNormalizeAssetUri(StringView input, String &out_uri,
                                         EAssetDomain default_domain = EAssetDomain::kEngine);
        static bool TryResolveAssetUri(StringView input, Path &out_path,
                                       EAssetDomain default_domain = EAssetDomain::kEngine);

        ResourceMgr();
        ~ResourceMgr();
        int Initialize(bool cpu_only = false);
        int Initialize(const ResourceMgrInitConfig &config);
        int MountProject(const ResourceMgrProjectMountConfig &config);
        void UnmountProject(const Path &fallback_cache_root = {});
        void Finalize();
        void BeginShutdown();
        void Drain();
        void ReleaseRuntimeResources();
        void Tick(f32 delta_time);
        const AssetDatabase &Database() const { return _database; }
        AssetDependencyQuery GetAssetDependencies(const Guid &guid);
        u64 AssetNum() const { return _database.Size(); }
        u64 HandlerLoadCount() const { return _handler_load_count; }
        u64 LoadedAdapterCount() const { return static_cast<u64>(_loaded_assets.size()); }
        bool IsCpuOnly() const { return _cpu_only; }
        bool HasMountedDomain(EAssetDomain domain) const;
        //在目标位置创建资产对象并将其注册
        Asset *CreateAsset(const String &asset_path, Ref<Object> obj, bool overwrite = true, StringView source_reference = {});
        // Main-thread project authoring: persist a candidate before registration/publication, without overwriting another asset.
        AssetOperationResult CreateAndSaveAsset(const String &asset_path, Ref<Object> obj);
        AssetOperationResult RegisterAssetDocument(const String &asset_path, const Type *expected_type = nullptr);
        bool ResolveWritableAssetPath(StringView input, String &asset_uri, Path &system_path, String &error) const;
        bool DeleteAsset(Asset *asset);
        bool DeleteAssetDirectory(StringView asset_uri);
        bool RenameAsset(Asset *p_asset, const String &new_name);
        bool MoveAsset(Asset *p_asset, const String &new_asset_path);
        bool MoveAssetDirectory(StringView source_uri, StringView target_uri);
        bool SaveAsset(Asset *asset);
        // Main-thread copy-on-edit publication. Both editing and published snapshot revisions must still match.
        bool PublishEditedAsset(Asset *asset, Ref<Object> candidate, u64 expected_revision, u64 expected_generation, String &error,
                                const Vector<AssetDependency> &dependencies = {}, AssetEditPublication *publication = nullptr);
        // Persist only this domain index; a borrowed candidate contributes metadata without registration/runtime publication.
        bool SaveAssetDB(EAssetDomain domain, const Asset *pending_asset = nullptr, std::span<const Guid> excluded_guids = {});
        bool ReloadAsset(Asset *asset);
        bool ReimportAsset(Asset *asset);
        // File watchers only enqueue this operation. Tick performs the actual handler load and Publish.
        void MarkAssetForReload(Asset *asset);
        void MarkAssetForReload(Asset *asset, EAssetUpdateReason reason);
        void SaveAllDirtyAssets();
        bool SaveAllUnsavedAssets();
        //由 Editor 编辑操作标记 Asset 为 Dirty（revision 递增）。
        void MarkAssetDirty(Asset *asset);
        void MarkAssetDirty(Object *obj);
        //Editor 启动时注入文件监视服务，用于保存后同步 watcher baseline。
        static void SetFileWatchService(FileWatchService *service);
        static FileWatchService *GetFileWatchService();
        Asset *GetLinkedAsset(Object *obj);
        void RegisterSubAsset(Asset *owner, const Guid &guid, Ref<Object> object, StringView name);
        void UnregisterSubAsset(const Guid &guid);
        Vector<Ref<Object>> ReleaseSubAssetPayloads(const Guid &owner_guid);
        Vector<SubAssetEntry> GetSubAssets(const Type *type = nullptr) const;
        //提交一个任务，该任务会在ResourceMgr tick时在主线程执行
        void SubmitTaskSync(ResourceTask task);
        void SubmitTaskSync(ResourceTask task,std::function<void(bool)> callback);
        //static Material* LoadAsset(const String& asset_path);
        Ref<void> ImportResource(const Path &sys_path, const Path &target_dir,
                                 const ImportSetting &setting = ImportSetting::Default());
        //async editon always reutn nullptr
        Ref<void> ImportResourceAsync(
                const Path &sys_path, const Path &target_dir, const ImportSetting &setting = ImportSetting::Default(),
                OnResourceTaskCompleted callback = [](Ref<void> asset) {});

        AssetPath GetAssetPath(Object *obj) const;
        const Guid &GetAssetGuid(Object *obj) const;
        AssetPath GuidToAssetPath(const Guid &guid) const;

        template<typename T>
        AssetHandle<T> GetOrCreateAssetHandle(const Guid &guid)
        {
            if (!_database.IsOwnerThread())
            {
                // Workers consume an already prepared canonical identity; only the owner may create slots or resolve aliases.
                return AssetHandle<T>(_asset_registry.FindHandle(guid));
            }
            const auto record = _database.Find(guid);
            return _asset_registry.GetOrCreateHandle<T>(record ? record->_guid : guid);
        }

        [[nodiscard]] const AssetRegistry &GetAssetRegistry() const { return _asset_registry; }
        // 资产发布监听需要非 const 访问（Material 用它跟踪 shader/texture 热重载）。
        [[nodiscard]] AssetRegistry &GetMutableAssetRegistry() { return _asset_registry; }

        Asset *GetAsset(StringView asset_uri) const;
        // Owning-thread lookup; the borrowed Asset follows the same lifetime as URI lookup.
        Asset *GetAsset(const Guid &guid) const;
        // Commits persistent metadata, owning cache and registry snapshot together; existing Asset pointers stay stable on replacement.
        Asset *RegisterAsset(Scope<Asset> &&asset, bool override = true, AssetPublishedEvent *deferred_event = nullptr);
        void UnRegisterAsset(Asset *asset);
        // Owning-thread transient registration. ID must be runtime://<name>; no document or asset database row is created.
        // Conflicts never replace existing resources. Release invalidates handles; existing Refs/voices retain their own lifetime.
        RuntimeResourceResult RegisterRuntimeResource(const String &runtime_id, Ref<Object> obj, const Guid &guid = Guid::EmptyGuid());
        bool ReleaseRuntimeResource(const Guid &guid);

        using AssetReloadedCallback = std::function<void(Asset *)>;
        u64 AddAssetReloadedListener(AssetReloadedCallback callback);
        void RemoveAssetReloadedListener(u64 listener_id);
        Ref<Object> Load(const String& p,const ImportSetting* settings,const Type* type);
        template<typename T>
        Ref<T> Load(const String &asset_path, const ImportSetting *setting = nullptr);
        template<typename T>
        Ref<T> Load(const Guid &guid, const ImportSetting *setting = nullptr);
        template<typename T>
        AssetRef<T> LoadAssetRef(const String &asset_path, const ImportSetting *setting = nullptr);
        template<typename T>
        void LoadAsync(const String &asset_path, const ImportSetting *setting = nullptr,
                       OnLoadTaskCompleted<T> callback = {});
        template<typename T>
        void LoadAsync(const Guid &guid, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {});
        template<typename T>
        T *Get(const String &res_id);
        template<typename T>
        Ref<T> GetRef(const String &res_id);
        template<typename T>
        T *Get(const Guid &guid);
        template<typename T>
        Ref<T> GetRef(const Guid &guid);
        template<typename T>
        T *Get(ObjectId object_id);
        template<typename T>
        u32 TotalNum() const;
        template<typename T>
        auto ResourceBegin();
        template<typename T>
        auto ResourceEnd();
        template<typename T>
        static Ref<T> IterToRefPtr(const Vector<ResourcePoolContainer::iterator>::iterator &iter);

        Ref<Material> GetEmbeddedMaterial(Mesh *mesh,u16 slot);

        // External resource loaders (used by asset handlers)
        List<Ref<Mesh>> LoadExternalMesh(const Path &asset_path, const MeshImportSetting &setting,
                                         List<Ref<AnimationClip>> &clips,
                                         Ref<SkeletonAsset> *out_skeleton_asset = nullptr);
        Ref<Texture2D> LoadExternalTexture(const Path &asset_path,const ImportSetting& settings);
        Ref<Shader> LoadExternalShader(const Path &asset_path);
        Ref<ComputeShader> LoadExternalComputeShader(const Path &asset_path);
        void CreateAndRegisterEmbeddedMaterial(Mesh* mesh);
        // slot_material_assets 按 submesh 顺序给出导入时生成的材质资产，命中槽位时优先使用它们
        void CreateAndRegisterEmbeddedMaterial(Mesh *mesh, std::span<const Guid> slot_material_assets);

        // Import settings management
        const ImportSetting *GetImportSetting(const String &asset_path) const;
        void SetImportSetting(const String &asset_path, const ImportSetting &setting);

        // Handler lookup (used by GetAssetLoader lambda which needs public access)
        IAssetHandler* FindAssetHandler(const Type *asset_type) const;
        Ref<Object> LoadSubAsset(const Guid &guid, const Type *requested_type);

    public:
        Ref<Font> _default_font;

    private:
        Scope<Asset> BuildAssetCandidate(const String &asset_path, const Ref<Object> &object);
        AssetOperationResult CommitAssetCandidate(Scope<Asset> candidate, bool save_document);
        struct PendingAssetReload
        {
            EAssetUpdateReason _reason = EAssetUpdateReason::kSourceChanged;
            std::chrono::steady_clock::time_point _last_dirty = std::chrono::steady_clock::now();
        };

        struct AssetReloadListener
        {
            u64 _id = 0u;
            AssetReloadedCallback _callback;
        };

        bool ReloadAsset(Asset *asset, EAssetUpdateReason reason, bool force_reimport = false);
        static String GetAssetTypeName(const Type *type);

        static bool IsTypeCompatible(const Type *requested_type, const Type *actual_type)
        {
            while (actual_type != nullptr)
            {
                if (actual_type == requested_type)
                    return true;
                actual_type = actual_type->BaseType();
            }
            return false;
        }

        static bool IsAssetType(const Asset *asset, const Type *type)
        {
            return asset != nullptr && asset->Record()._type == type;
        }

        template<typename T>
        static ImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const T *)
        {
            return setting ? *setting : ImportSetting::Default();
        }
        static TextureImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const Texture2D *)
        {
            auto typed_setting = dynamic_cast<const TextureImportSetting *>(setting);
            return typed_setting ? *typed_setting : TextureImportSetting::Default();
        }
        static MeshImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const Mesh *)
        {
            auto typed_setting = dynamic_cast<const MeshImportSetting *>(setting);
            return typed_setting ? *typed_setting : MeshImportSetting::Default();
        }
        static MeshImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const SkeletonMesh *)
        {
            auto typed_setting = dynamic_cast<const MeshImportSetting *>(setting);
            return typed_setting ? *typed_setting : MeshImportSetting::Default();
        }
        static ShaderImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const Shader *)
        {
            auto typed_setting = dynamic_cast<const ShaderImportSetting *>(setting);
            return typed_setting ? *typed_setting : ShaderImportSetting::Default();
        }
        static ShaderImportSetting CopyAsyncImportSetting(const ImportSetting *setting, const ComputeShader *)
        {
            auto typed_setting = dynamic_cast<const ShaderImportSetting *>(setting);
            return typed_setting ? *typed_setting : ShaderImportSetting::Default();
        }

        static void CheckResourceKey(StringView path);

        bool ExistInAssetDB(const Asset *asset) const;
        bool ExistInAssetDB(const String &asset_path) const;
        void RemoveFromAssetDB(const Asset *asset);
        bool IsAssetLoaded(const String &asset_path) const;

        bool MoveAssetPath(StringView source_uri, StringView target_uri, bool directory);
        bool DeleteAssetPath(StringView source_uri, bool directory);
        void LoadAssetDB(const AssetMount& domain);
        void LoadRuntimeManifest(const Path &manifest_path);
        void RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root);
        void CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error = {});
        void IndexSubAssets(const AssetRecord &owner, const Path &system_path);
        bool RegisterAssetSubAssets(Asset *owner, bool validate_only = false);
        // Internal loader/bootstrap cache, including worker-created builtins; public registration must use the asset/runtime owner APIs.
        void CacheResource(const String &asset_path, Ref<Object> obj, bool override = true);
        void RebuildResourceLookups();
        void RebuildAssetObjectLookups();
        void NotifyAssetPublished(const AssetPublishedEvent &event);

        //导入外部资源并创建对应的asset
        Ref<void> ImportResourceImpl(const Path &sys_path,const Path& target_dir,const ImportSetting *setting);

    private:
        class AssetHandlerRegistry
        {
        public:
            void Register(Scope<IAssetHandler> handler)
            {
                AL_ASSERT(handler != nullptr);
                const Type *asset_type = handler->AssetType();
                AL_ASSERT(asset_type != nullptr);
                _handlers[asset_type] = std::move(handler);
            }

            IAssetHandler *Find(const Type *asset_type) const
            {
                // 支持按 BaseType 回退查找：序列化协议与基类一致的派生资产可复用基类 Handler
                const Type *current_type = asset_type;
                while (current_type != nullptr)
                {
                    auto iter = _handlers.find(current_type);
                    if (iter != _handlers.end())
                        return iter->second.get();
                    current_type = current_type->BaseType();
                }
                return nullptr;
            }

        private:
            Map<const Type *, Scope<IAssetHandler>> _handlers;
        };

        using ImportSettingValue = std::variant<ImportSetting, TextureImportSetting, MeshImportSetting,
                                                ShaderImportSetting>;

        AssetStorage _storage;

        inline static Queue<Asset *> s_pending_save_assets;
        inline static FileWatchService *s_p_file_watch_service = nullptr;
        std::mutex _asset_db_mutex;
        //<GUID,Asset>
        AssetDatabase _database;
        AssetRegistry _asset_registry;
        // M1-only legacy loader/edit adapters, created on demand; metadata authority outlives payload adapters.
        mutable std::map<Guid, Scope<Asset>> _loaded_assets{};
        //object_id,asset*
        std::map<ObjectId, Asset *> _object_to_asset{};
        HashMap<Guid, Ref<Object>, GuidHasher> _sub_assets;
        HashMap<Object *, Guid> _sub_asset_guids;
        ResourcePoolContainer _global_resources;
        ResourcePoolLut _lut_global_resources;
        ResourceTypeLut _lut_global_resources_by_type;
        Queue<std::function<void()>> _sync_tasks;
        Queue<std::function<void()>> _async_tasks;
        Queue<Asset *> _pending_delete_assets;
        HashMap<Guid, PendingAssetReload, GuidHasher> _pending_reload_requests;
        Queue<Guid> _pending_artifact_cleanup_guids;
        mutable std::mutex _importers_mutex;
        HashMap<String, ImportSettingValue> _importers;
        AssetHandlerRegistry _asset_handler_registry;
        struct RuntimeResourceRecord
        {
            String _id;
            Ref<Object> _object;
        };
        Ref<Object> FindRuntimeResource(const Guid &guid) const;
        Ref<Object> FindRuntimeResource(const String &runtime_id) const;
        Ref<Object> FindRuntimeResource(ObjectId object_id) const;
        mutable std::shared_mutex _runtime_resources_mutex;
        HashMap<Guid, RuntimeResourceRecord, GuidHasher> _runtime_resources;
        HashMap<String, Guid> _runtime_resource_ids;
        HashMap<ObjectId, Guid> _runtime_resource_objects;
        Vector<AssetReloadListener> _asset_reload_listeners;
        u64 _next_asset_reload_listener_id = 1u;
        TaskGroup _task_group;
        bool _is_shutting_down = false;
        u64 _handler_load_count = 0u;
        bool _cpu_only = false;
        bool _project_mounted = false;
        bool _read_only = false;
    };

    using ResourceSystem = ResourceMgr;

    template<typename T>
    inline Ref<T> ResourceMgr::Load(const String &asset_path, const ImportSetting *setting)
    {
        return std::static_pointer_cast<T>(Load(asset_path,setting,T::StaticType()));
    }

    template<typename T>
    inline AssetRef<T> ResourceMgr::LoadAssetRef(const String &asset_path, const ImportSetting *setting)
    {
        Ref<T> asset = Load<T>(asset_path, setting);
        AssetRef<T> asset_ref;
        if (asset == nullptr)
            return asset_ref;

        const Guid &guid = GetAssetGuid(asset.get());
        if (!guid.IsEmpty())
            asset_ref.Set(guid, std::move(asset));
        else
            asset_ref = std::move(asset);
        return asset_ref;
    }

    template<typename T>
    inline Ref<T> ResourceMgr::Load(const Guid &guid, const ImportSetting *setting)
    {
        if (auto runtime = FindRuntimeResource(guid))
            return std::dynamic_pointer_cast<T>(runtime);
        const auto record = _database.Find(guid);
        if (!record)
            return nullptr;
        if (record->_sub_asset)
            return std::static_pointer_cast<T>(LoadSubAsset(record->_guid, T::StaticType()));
        return std::static_pointer_cast<T>(Load(record->_uri, setting, T::StaticType()));
    }

    template<typename T>
    inline void ResourceMgr::LoadAsync(const String &asset_path, const ImportSetting *setting,
                                       OnLoadTaskCompleted<T> callback)
    {
        if (!_database.IsOwnerThread())
        {
            throw std::logic_error("ResourceMgr::LoadAsync requires the asset owner thread");
        }
        if (_is_shutting_down)
        {
            return;
        }
        auto execute_callback = [callback = std::move(callback)](Ref<T> asset) mutable
        {
            if (callback)
                callback(std::move(asset));
        };

        auto async_setting = CopyAsyncImportSetting(setting, static_cast<const T *>(nullptr));
        _async_tasks.push([this, asset_path, async_setting, callback = std::move(execute_callback)]() mutable
                              {
                                  auto asset = this->Load<T>(asset_path, &async_setting);
                                  callback(std::move(asset));
                              });
    }
    template<typename T>
    inline void ResourceMgr::LoadAsync(const Guid &guid, const ImportSetting *setting, OnLoadTaskCompleted<T> callback)
    {
        if (!_database.IsOwnerThread())
        {
            throw std::logic_error("ResourceMgr::LoadAsync requires the asset owner thread");
        }
        if (_is_shutting_down)
        {
            return;
        }
        auto execute_callback = [callback = std::move(callback)](Ref<T> asset) mutable
        {
            if (callback)
                callback(std::move(asset));
        };

        auto async_setting = CopyAsyncImportSetting(setting, static_cast<const T *>(nullptr));
        _async_tasks.push([this, guid, async_setting, callback = std::move(execute_callback)]() mutable
                              {
                                  auto asset = this->Load<T>(guid, &async_setting);
                                  callback(std::move(asset));
                              });
    }
    template<typename T>
    inline T *ResourceMgr::Get(const String &res_id)
    {
        if (res_id.starts_with("runtime://"))
            if (auto runtime = FindRuntimeResource(res_id))
                return dynamic_cast<T *>(runtime.get());
        if (_global_resources.contains(res_id))
        {
            return std::static_pointer_cast<T>(_global_resources[res_id]).get();
        }
        const String normalized_asset_path = NormalizeAssetPath(res_id);
        if (normalized_asset_path != res_id && _global_resources.contains(normalized_asset_path))
        {
            return std::static_pointer_cast<T>(_global_resources[normalized_asset_path]).get();
        }
        return nullptr;
    }
    template<typename T>
    inline Ref<T> ResourceMgr::GetRef(const String &res_id)
    {
        if (res_id.starts_with("runtime://"))
            if (auto runtime = FindRuntimeResource(res_id))
                return std::dynamic_pointer_cast<T>(runtime);
        if (_global_resources.contains(res_id))
        {
            return std::static_pointer_cast<T>(_global_resources[res_id]);
        }
        const String normalized_asset_path = NormalizeAssetPath(res_id);
        if (normalized_asset_path != res_id && _global_resources.contains(normalized_asset_path))
        {
            return std::static_pointer_cast<T>(_global_resources[normalized_asset_path]);
        }
        return nullptr;
    }
    template<typename T>
    inline T *ResourceMgr::Get(const Guid &guid)
    {
        if (auto runtime = FindRuntimeResource(guid))
            return dynamic_cast<T *>(runtime.get());
        const auto record = _database.Find(guid);
        if (!record || !IsTypeCompatible(T::StaticType(), record->_type))
            return nullptr;
        if (record->_sub_asset)
        {
            const auto child = _sub_assets.find(record->_guid);
            return child != _sub_assets.end() ? dynamic_cast<T *>(child->second.get()) : nullptr;
        }
        return Get<T>(record->_uri);
    }
    template<typename T>
    inline Ref<T> ResourceMgr::GetRef(const Guid &guid)
    {
        if (auto runtime = FindRuntimeResource(guid))
            return std::dynamic_pointer_cast<T>(runtime);
        const auto record = _database.Find(guid);
        if (!record || !IsTypeCompatible(T::StaticType(), record->_type))
            return nullptr;
        if (record->_sub_asset)
        {
            const auto child = _sub_assets.find(record->_guid);
            return child != _sub_assets.end() ? std::dynamic_pointer_cast<T>(child->second) : nullptr;
        }
        return GetRef<T>(record->_uri);
    }

    template<typename T>
    inline T *ResourceMgr::Get(ObjectId object_id)
    {
        if (auto runtime = FindRuntimeResource(object_id))
            return dynamic_cast<T *>(runtime.get());
        if (_lut_global_resources.contains(object_id))
        {
            return std::static_pointer_cast<T>(_lut_global_resources[object_id]->second).get();
        }
        return nullptr;
    }
    template<typename T>
    inline u32 ResourceMgr::TotalNum() const
    {
        auto resource_type = StaticClass<T>();
        AL_ASSERT(resource_type != nullptr);
        return _lut_global_resources_by_type.contains(resource_type) ? (u32) _lut_global_resources_by_type.at(resource_type).size() : 0u;
    }
    template<typename T>
    inline auto ResourceMgr::ResourceBegin()
    {
        auto resource_type = StaticClass<T>();
        AL_ASSERT(resource_type != nullptr);
        return _lut_global_resources_by_type[resource_type].begin();
    }
    template<typename T>
    inline auto ResourceMgr::ResourceEnd()
    {
        auto resource_type = StaticClass<T>();
        AL_ASSERT(resource_type != nullptr);
        return _lut_global_resources_by_type[resource_type].end();
    }
    template<typename T>
    inline Ref<T> ResourceMgr::IterToRefPtr(const Vector<ResourcePoolContainer::iterator>::iterator &iter)
    {
        auto t_ptr = std::dynamic_pointer_cast<T>((*iter)->second);
        AL_ASSERT(t_ptr != nullptr);
        return t_ptr;
    }
}// namespace Ailu

#endif// !RESOURCE_MGR_H__
#pragma warning(pop)
