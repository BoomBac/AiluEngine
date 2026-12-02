#pragma warning(push)
#pragma warning(disable : 4251)//disable dll export warning

#pragma once
#ifndef __RESOURCE_MGR_H__
#define __RESOURCE_MGR_H__
#include "Framework/Common/NonCopyable.h"
#include "FileManager.h"
#include "Assets/Asset.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetRegistry.h"
#include "Assets/DerivedDataCache.h"
#include "Framework/Common/Utils.h"
#include "Framework/Common/TaskGroup.h"
#include "Framework/Interface/IParser.h"
#include "Animation/SkeletonAsset.h"
#include "Objects/Type.h"
#include "Path.h"
#include "Render/Font.h"
#include "Render/Mesh.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/2D/SpriteAtlas.h"
#include "Scene/Scene.h"
#include <chrono>
#include <optional>
#include <span>
#include <shared_mutex>
#include <unordered_map>
#include <variant>

namespace Ailu
{
    namespace Build
    {
        struct PackageManifest;
    }

    struct CpuAssetPayloadStats;
    namespace Render
    {
        class Material;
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

    struct RuntimeCookedPayload
    {
        Path _path;
        AssetArtifactKey _artifact_key;
        EAssetArtifactType _type = EAssetArtifactType::kUnknown;
    };

    struct ResourceMgrProjectMountConfig
    {
        Path _project_root;
        Path _project_asset_root;
        Path _project_library_root;
        Path _project_database_path;
        Path _cache_root;
        Path _fallback_cache_root;
        bool _read_only = false;
    };

    struct ResourceMgrInitConfig
    {
        Path _engine_root;
        Path _editor_root;
        Path _project_root;
        Path _project_asset_root;
        Path _project_library_root;
        Path _project_database_path;
        Path _cache_root;
        bool _mount_project = false;
        bool _mount_editor = true;
        bool _read_only = false;
        bool _cpu_only = false;
        bool _validate_builtin_roots = true;
        // Optional prevalidated contents of the configured manifest, borrowed during Initialize.
        const Build::PackageManifest *_runtime_manifest = nullptr;
        Path _runtime_manifest_data_root;
    };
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
        struct SubAssetLocation
        {
            Guid _owner_guid = Guid::EmptyGuid();
            String _name;
            const Type *_type = nullptr;
        };

        struct SubAssetEntry
        {
            Guid _guid = Guid::EmptyGuid();
            String _name;
            const Type *_type = nullptr;
        };

        struct AssetMountDesc
        {
            EAssetDomain _domain;
            String _scheme;
            SystemPath _asset_root;
            SystemPath _database_path;
            bool _read_only;
        };

        struct AssetMountDomain
        {
            AssetMountDomain(const AssetMountDesc& desc)
            {
                _domain = desc._domain;
                _scheme = desc._scheme;
                _asset_root = desc._asset_root;
                _database_path = desc._database_path;
                _read_only = desc._read_only;
            }
            EAssetDomain _domain;
            String _scheme;
            SystemPath _asset_root;
            SystemPath _database_path;
            bool _read_only;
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
        static const Path &EngineResRootPath() { return s_engine_res_root_path; };
        static const Path &EditorResRootPath() { return s_editor_res_root_path; };
        static const Path &ProjectRootPath() { return s_project_root_path; };
        static const Path &ProjectLibraryRootPath() { return s_project_library_root_path; };
        static void ConfigProject(Project* proj);
        static void ConfigEditorResRoot(const Path &root);
        static void ConfigEngineResRoot(const Path &root);
        static void ConfigRuntimeManifest(const Path &path);
        static bool HasRuntimeManifest() { return !s_runtime_manifest_path.empty(); }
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
        auto Begin() { return _asset_db.begin(); };
        auto End() { return _asset_db.end(); };
        auto Begin() const { return _asset_db.cbegin(); }
        auto End() const { return _asset_db.cend(); }
        u64 AssetNum() { return _asset_db.size(); }
        bool IsCpuOnly() const { return _cpu_only; }
        bool HasMountedDomain(EAssetDomain domain) const;
        //在目标位置创建资产对象并将其注册
        Asset *CreateAsset(const String &asset_path, Ref<Object> obj, bool overwrite = true);
        // Main-thread project authoring: persist a candidate before registration/publication, without overwriting another asset.
        AssetOperationResult CreateAndSaveAsset(const String &asset_path, Ref<Object> obj);
        AssetOperationResult RegisterAssetDocument(const String &asset_path, const Type *expected_type = nullptr);
        bool ResolveWritableAssetPath(StringView input, String &asset_uri, Path &system_path, String &error) const;
        void DeleteAsset(Asset *asset);
        bool RenameAsset(Asset *p_asset, const String &new_name);
        bool MoveAsset(Asset *p_asset, const String &new_asset_path);
        bool SaveAsset(Asset *asset);
        // Persist only this domain index; a borrowed candidate contributes metadata without registration/runtime publication.
        bool SaveAssetDB(EAssetDomain domain, const Asset *pending_asset = nullptr);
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
        void MigrateLegacyAssetDocuments(const Path &root_asset_dir = {});
        Asset *GetLinkedAsset(Object *obj);
        void RegisterSubAsset(Asset *owner, const Guid &guid, Ref<Object> object, StringView name);
        void UnregisterSubAsset(const Guid &guid);
        void UnregisterSubAssets(const Guid &owner_guid);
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

        const AssetPath &GetAssetPath(Object *obj) const;
        const Guid &GetAssetGuid(Object *obj) const;
        const AssetPath &GuidToAssetPath(const Guid &guid) const;

        template<typename T>
        AssetHandle<T> GetOrCreateAssetHandle(const Guid &guid)
        {
            return _asset_registry.GetOrCreateHandle<T>(guid);
        }

        [[nodiscard]] const AssetRegistry &GetAssetRegistry() const { return _asset_registry; }
        // 资产发布监听需要非 const 访问（Material 用它跟踪 shader/texture 热重载）。
        [[nodiscard]] AssetRegistry &GetMutableAssetRegistry() { return _asset_registry; }

        Asset *GetAsset(StringView asset_uri) const;
        Asset *RegisterAsset(Scope<Asset> &&asset, bool override = true);
        void UnRegisterAsset(Asset *asset);
        // Owning-thread transient registration. ID must be runtime://<name>; no document or asset database row is created.
        // Conflicts never replace existing resources. Release invalidates handles; existing Refs/voices retain their own lifetime.
        RuntimeResourceResult RegisterRuntimeResource(const String &runtime_id, Ref<Object> obj, const Guid &guid = Guid::EmptyGuid());
        bool ReleaseRuntimeResource(const Guid &guid);
        void RegisterResource(const String &asset_path, Ref<Object> obj, bool override = true);
        void UnRegisterResource(const String &asset_path);

        using AssetReloadedCallback = std::function<void(Asset *)>;
        u64 AddAssetReloadedListener(AssetReloadedCallback callback);
        void RemoveAssetReloadedListener(u64 listener_id);
        void AddAssetChangedListener(std::function<void()> callback) { _asset_changed_callbacks.emplace_back(callback); };
        void RemoveAssetChangedListener(std::function<void()> callback)
        {
            _asset_changed_callbacks.erase(
                    std::remove_if(_asset_changed_callbacks.begin(), _asset_changed_callbacks.end(),
                                   [&](const std::function<void()> &fn)
                                   { return fn.target<void()>() == callback.target<void()>(); }),
                    _asset_changed_callbacks.end());
        }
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
        void Release(const String &asset_path)
        {
            std::lock_guard<std::mutex> lock(_asset_db_mutex);
            const String resource_path = _global_resources.contains(asset_path) ?
                asset_path : NormalizeAssetPath(asset_path);
            const String resource_key = resource_path;
            if (_global_resources.contains(resource_key))
            {
                auto ref_count = _global_resources[resource_key].use_count();
                if (Asset *asset = GetLinkedAsset(_global_resources[resource_key].get()); asset != nullptr)
                    UnregisterSubAssets(asset->GetGuid());
                _global_resources.erase(resource_key);
                RebuildResourceLookups();
                LOG_INFO("Release resource: {},and current ref count is {}", resource_path.c_str(), ref_count - 1);
            }
        }
        void Release(Object *obj)
        {
        }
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
        bool LoadExternalTexture(const Path &asset_path,Ref<Texture2D>& tex,const ImportSetting& settings);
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
        static const Type *FindAssetType(const String &type_name);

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
            return asset != nullptr && asset->_asset_type == type;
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
        static void FormatLine(const String &line, String &key, String &value);
        static void ExtractCommonAssetInfo(const String &asset_path, String &name, Guid &guid, const Type *&type);

        bool ExistInAssetDB(const Asset *asset) const;
        bool ExistInAssetDB(const String &asset_path) const;
        void RemoveFromAssetDB(const Asset *asset);
        bool IsAssetLoaded(const String &asset_path) const;

        void LoadAssetDB(const AssetMountDomain& domain);
        void LoadRuntimeManifest(const Path &manifest_path);
        void RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root);
        void IndexSubAssets(const Asset *owner, const Path &system_path);
        void RegisterEmbeddedMaterialSubAssets(Asset *owner);
        void RebuildResourceLookups();

        //导入外部资源并创建对应的asset
        Ref<void> ImportResourceImpl(const Path &sys_path,const Path& target_dir,const ImportSetting *setting);
        void OnAssetDataBaseChanged();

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

        inline static Path s_engine_res_root_path;
        inline static Path s_editor_res_root_path;
        inline static Path s_project_root_path;
        inline static Path s_project_asset_root_path;
        inline static Path s_project_library_root_path;
        inline static Path s_project_asset_database_path;
        inline static Path s_runtime_manifest_path;

        inline static Map<ObjectId, Path> s_object_sys_path_map;
        inline static Queue<Asset *> s_pending_save_assets;
        inline static FileWatchService *s_p_file_watch_service = nullptr;
        bool _is_watching_directory = true;
        Path _project_root_path;
        std::mutex _asset_db_mutex;
        //<GUID,Asset>
        std::map<Guid, Scope<Asset>> _asset_db{};
        //AssetPath,GUID
        std::map<String, Guid> _asset_looktable{};
        //object_id,asset*
        std::map<ObjectId, Asset *> _object_to_asset{};
        HashMap<Guid, SubAssetLocation, GuidHasher> _sub_asset_locations;
        HashMap<Guid, Ref<Object>, GuidHasher> _sub_assets;
        HashMap<Object *, Guid> _sub_asset_guids;
        ResourcePoolContainer _global_resources;
        ResourcePoolLut _lut_global_resources;
        ResourceTypeLut _lut_global_resources_by_type;
        Vector<std::function<void()>> _asset_changed_callbacks;
        Queue<std::function<void()>> _sync_tasks;
        Queue<std::function<void()>> _async_tasks;
        Queue<Asset *> _pending_delete_assets;
        HashMap<Guid, PendingAssetReload, GuidHasher> _pending_reload_requests;
        Queue<Guid> _pending_artifact_cleanup_guids;
        mutable std::mutex _importers_mutex;
        HashMap<String, ImportSettingValue> _importers;
        Vector<AssetMountDomain> _asset_domains;
        AssetHandlerRegistry _asset_handler_registry;
        AssetRegistry _asset_registry;
        Scope<DerivedDataCache> _derived_data_cache;
        HashMap<Guid, RuntimeCookedPayload, GuidHasher> _runtime_cooked_payloads;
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
        if (!_asset_db.contains(guid) && _sub_asset_locations.contains(guid))
            return std::static_pointer_cast<T>(LoadSubAsset(guid, T::StaticType()));
        auto asset = _asset_db.find(guid);
        return asset == _asset_db.end() ? nullptr : std::static_pointer_cast<T>(Load(asset->second->_asset_path, setting, T::StaticType()));
    }

    template<typename T>
    inline void ResourceMgr::LoadAsync(const String &asset_path, const ImportSetting *setting,
                                       OnLoadTaskCompleted<T> callback)
    {
        auto execute_callback = [callback = std::move(callback)](Ref<T> asset) mutable
        {
            if (callback)
                callback(std::move(asset));
        };

        auto async_setting = CopyAsyncImportSetting(setting, static_cast<const T *>(nullptr));
        _task_group.Dispatch([this, asset_path, async_setting, callback = std::move(execute_callback)]() mutable
                              {
                                  auto asset = this->Load<T>(asset_path, &async_setting);
                                  callback(std::move(asset));
                              });
    }
    template<typename T>
    inline void ResourceMgr::LoadAsync(const Guid &guid, const ImportSetting *setting, OnLoadTaskCompleted<T> callback)
    {
        auto execute_callback = [callback = std::move(callback)](Ref<T> asset) mutable
        {
            if (callback)
                callback(std::move(asset));
        };

        auto async_setting = CopyAsyncImportSetting(setting, static_cast<const T *>(nullptr));
        _task_group.Dispatch([this, guid, async_setting, callback = std::move(execute_callback)]() mutable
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
        if (auto asset = _asset_db.find(guid); asset != _asset_db.end() && !IsTypeCompatible(T::StaticType(), asset->second->_asset_type))
            return nullptr;
        if (!_asset_db.contains(guid))
        {
            auto sub_asset = _sub_assets.find(guid);
            if (sub_asset != _sub_assets.end() && sub_asset->second != nullptr &&
                IsTypeCompatible(T::StaticType(), sub_asset->second->GetType()))
                return std::static_pointer_cast<T>(sub_asset->second).get();
        }
        auto asset = _asset_db.find(guid);
        return asset == _asset_db.end() ? nullptr : Get<T>(asset->second->_asset_path);
    }
    template<typename T>
    inline Ref<T> ResourceMgr::GetRef(const Guid &guid)
    {
        if (auto runtime = FindRuntimeResource(guid))
            return std::dynamic_pointer_cast<T>(runtime);
        if (auto asset = _asset_db.find(guid); asset != _asset_db.end() && !IsTypeCompatible(T::StaticType(), asset->second->_asset_type))
            return nullptr;
        if (!_asset_db.contains(guid))
        {
            auto sub_asset = _sub_assets.find(guid);
            if (sub_asset != _sub_assets.end() && sub_asset->second != nullptr &&
                IsTypeCompatible(T::StaticType(), sub_asset->second->GetType()))
                return std::static_pointer_cast<T>(sub_asset->second);
        }
        auto asset = _asset_db.find(guid);
        return asset == _asset_db.end() ? nullptr : GetRef<T>(asset->second->_asset_path);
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
