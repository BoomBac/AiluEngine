#pragma once

#include "Assets/AssetCatalogTypes.h"
#include "Assets/AssetDiagnostics.h"
#include "Assets/AssetLoadTypes.h"
#include "Assets/AssetPublicationTypes.h"
#include "Assets/AssetRef.h"
#include "Assets/AssetStorageTypes.h"
#include "Framework/Common/NonCopyable.h"
#include "Framework/Core/Containers/Array.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/SmartPtr.h"

#include <functional>
#include <optional>
#include <set>
#include <span>

namespace Ailu
{
    class AssetDatabase;
    class AssetRegistry;
    class AssetStorage;
    class AssetEditor;
    class AssetLoader;
    class IAssetHandler;
    struct ImportSetting;
    struct MeshImportSetting;
    struct TextureImportSetting;
    struct AssetOperationResult;
    struct CpuAssetPayloadStats;
    struct AssetReferenceExtraction;
    class FileWatchService;
    class AnimationClip;
    class SkeletonAsset;
    namespace Build { struct PackageManifest; }
    namespace Render
    {
        class Mesh;
        class SkeletonMesh;
        class Texture;
        class Texture2D;
        class Texture3D;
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
        static const std::set<String> kLDRImageExt;
        static const std::set<String> kHDRImageExt;
        static const std::set<String> kMeshExt;
        static const std::set<String> kAudioExt;
        static const Array<String, 3> kPathScheme;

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

        const AssetDatabase &Database() const;
        const AssetStorage &Storage() const;
        AssetEditor &Authoring();
        const AssetEditor &Authoring() const;
        const AssetRegistry &GetAssetRegistry() const;
        u64 AssetNum() const;
        u64 HandlerLoadCount() const;
        bool IsCpuOnly() const;
        bool HasMountedDomain(EAssetDomain domain) const;
        AssetDependencyQuery GetAssetDependencies(const Guid &guid);
        bool GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &payload) const;
        void CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &stats, u32 max_objects = 0u);
        AssetDiagnosticSnapshot GetAssetDiagnostics(bool include_payload = true) const;
        u64 AddPublishedListener(AssetPublishedListener listener);
        void RemovePublishedListener(u64 id);
        u64 AddPublishedGroupListener(AssetPublishedGroupListener listener);
        void RemovePublishedGroupListener(u64 id);

        static const Path &EngineResRootPath();
        static const Path &EditorResRootPath();
        static const Path &ProjectRootPath();
        static const Path &ProjectLibraryRootPath();
        static bool HasRuntimeManifest();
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
            return AssetHandle<T>(FindHandleInternal(guid));
        }
        template<typename T> AssetHandle<T> GetHandle(const String &uri) const
        {
            return AssetHandle<T>(FindHandleInternal(uri));
        }
        template<typename T> AssetHandle<T> GetHandle(ObjectId object_id) const
        {
            return AssetHandle<T>(FindHandleInternal(object_id));
        }
        Ref<Object> Load(const String &uri, const ImportSetting *setting, const Type *type);
        template<typename T> AssetRef<T> Load(const String &uri, const ImportSetting *setting = nullptr)
        {
            auto object = LoadSnapshot<T>(uri, setting);
            return AssetRef<T>::FromBinding(BindLoadedUriInternal(uri, static_cast<bool>(object)));
        }
        template<typename T> AssetRef<T> Load(const Guid &guid, const ImportSetting *setting = nullptr)
        {
            const auto canonical_guid = FindLoadGuidInternal(guid);
            if (!canonical_guid || !LoadSnapshot<T>(*canonical_guid, setting))
            {
                return {};
            }
            return AssetRef<T>::FromBinding(BindAssetReference(*canonical_guid));
        }
        // Explicit exact-version load for instance snapshots and short-lived owner preparation; no implicit residency demand.
        template<typename T> Ref<T> LoadSnapshot(const String &uri, const ImportSetting *setting = nullptr)
        {
            return std::dynamic_pointer_cast<T>(Load(uri, setting, T::StaticType()));
        }
        template<typename T> Ref<T> LoadSnapshot(const Guid &guid, const ImportSetting *setting = nullptr)
        {
            return std::dynamic_pointer_cast<T>(LoadSnapshotInternal(guid, setting, T::StaticType()));
        }
        AssetLoadTicket RequestLoad(const Guid &guid, const Type *type, AssetLoadOptions options = {}, AssetLoadCompletion callback = {});
        AssetLoadTicket RequestLoad(const String &uri, const Type *type, AssetLoadOptions options = {}, AssetLoadCompletion callback = {});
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
            LoadAsyncInternal(uri, setting, T::StaticType(), [callback = std::move(callback)](const AssetLoadStatus &status)
            {
                if (callback)
                {
                    callback(std::dynamic_pointer_cast<T>(status._object));
                }
            });
        }
        template<typename T> void LoadAsync(const Guid &guid, const ImportSetting *setting = nullptr, OnLoadTaskCompleted<T> callback = {})
        {
            LoadAsyncInternal(guid, setting, T::StaticType(), [callback = std::move(callback)](const AssetLoadStatus &status)
            {
                if (callback)
                {
                    callback(std::dynamic_pointer_cast<T>(status._object));
                }
            });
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
            auto preparation = PrepareAcquireInternal(guid, T::StaticType(), reason);
            auto reference = AssetRef<T>::FromBinding(std::move(preparation._binding));
            if (reference.IsAssigned())
            {
                RequestAcquireInternal(preparation._canonical_guid, T::StaticType(), options);
            }
            return reference;
        }
        void SetResidencyBudget(AssetResidencyBudget budget);
        AssetResidencyDiagnostics ResidencyDiagnostics() const;
        u64 EvictUnused();
        // Owner-thread scopes defer automatic observation until the next stable Tick after the last token ends.
        // Forced eviction and enabled payload budgets remain active. Tokens are invalidated by unmount/shutdown.
        u64 BeginResidencyObservationBatch();
        void EndResidencyObservationBatch(u64 token);
        u64 AddAssetReloadedListener(AssetReloadedCallback callback);
        void RemoveAssetReloadedListener(u64 id);
        void SubmitTaskSync(ResourceTask task);
        void SubmitTaskSync(ResourceTask task, std::function<void(bool)> callback);
        static void SetFileWatchService(FileWatchService *service);
        static FileWatchService *GetFileWatchService();

        List<Ref<Mesh>> LoadExternalMesh(const Path &path, const MeshImportSetting &setting, List<Ref<AnimationClip>> &clips,
                                         Ref<SkeletonAsset> *skeleton = nullptr);
        Ref<Texture2D> LoadExternalTexture(const Path &path, const ImportSetting &setting);
        ExternalTexturePrepareTicket RequestExternalTexturePrepare(const Path &path, const TextureImportSetting &setting,
                                                                    String expected_source_hash, u32 max_dimension = 0u,
                                                                    EExternalTextureSourceValidation validation = EExternalTextureSourceValidation::kSha256);
        ExternalTexturePrepareStatus QueryExternalTexturePrepare(ExternalTexturePrepareTicket ticket) const;
        void CancelExternalTexturePrepare(ExternalTexturePrepareTicket ticket);
        void ReleaseExternalTexturePrepare(ExternalTexturePrepareTicket ticket);
        ExternalTexturePrepareDiagnostics ExternalTexturePreparationDiagnostics() const;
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
        bool IndexSubAssets(const AssetRecord &owner, const Path &path, bool register_owner = false, bool *document_identity_verified = nullptr);
        bool LoadAssetDB(const AssetMount &mount);
        void LoadRuntimeManifest(const Path &path);
        void RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root);
        void CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error = {},
                                     Vector<AssetDependencyOrigin> origins = {});
        void NotifyPublishedGroup(std::span<const AssetPublishedEvent> events);
        static bool IsTypeCompatible(const Type *requested, const Type *actual);
        struct AcquirePreparation
        {
            Guid _canonical_guid = Guid::EmptyGuid();
            AssetReferenceBinding _binding;
        };
        AssetHandleBase FindHandleInternal(const Guid &guid) const;
        AssetHandleBase FindHandleInternal(const String &uri) const;
        AssetHandleBase FindHandleInternal(ObjectId object_id) const;
        Ref<Object> LoadSnapshotInternal(const Guid &guid, const ImportSetting *setting, const Type *type);
        AssetReferenceBinding BindLoadedUriInternal(const String &uri, bool loaded);
        std::optional<Guid> FindLoadGuidInternal(const Guid &guid);
        AcquirePreparation PrepareAcquireInternal(const Guid &guid, const Type *type, EAssetPinReason reason);
        void RequestAcquireInternal(const Guid &canonical_guid, const Type *type, AssetLoadOptions options);
        void LoadAsyncInternal(const String &uri, const ImportSetting *setting, const Type *type, AssetLoadCompletion callback);
        void LoadAsyncInternal(const Guid &guid, const ImportSetting *setting, const Type *type, AssetLoadCompletion callback);
        struct Impl;
        Scope<Impl> _impl;
        inline static FileWatchService *s_p_file_watch_service = nullptr;
    };
}
