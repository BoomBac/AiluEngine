#include <optional>
#include "Framework/Common/StringUtils.h"
#include <set>
#include "Render/GpuResourceRegistry.h"
#include "Assets/AssetResidency.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/CpuPayloadContext.h"
#include "Objects/Type.h"
#include "Src/Assets/AssetDocumentHelpers.h"
#include "Src/Assets/AssetSystemImpl.h"
#include "Framework/Interface/ImportSettings.h"
#include "Animation/Clip.h"
#include "Animation/SkeletonAsset.h"
#include "Animation/Clip.h"
#include "Assets/DerivedDataCache.h"
#include "Framework/Parser/AssetParser.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Assets/EmbeddedMaterialIdentity.h"
#include "Assets/AssetPersistence.h"

#include "BuildPipeline/PackageManifest.h"
#include "Render/ShaderArtifactCache.h"
#include "Assets/AssetRef.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Assets/AssetArtifact.h"
#include "Assets/TextureImporter.h"
#include "Assets/Documents/MeshDocuments.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Assets/Documents/SpriteDocuments.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Vfx/VfxAsset.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Font.h"
#include "Render/Mesh.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Common/Assert.h"
#include "Graph/GraphAsset.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/StaticDiffuseProbeData.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "pch.h"

#include "Objects/JsonArchive.h"
#include "Objects/Object.h"
#include "Objects/Serialize.h"
#include "Project/ProjectManager.h"
#include "Input/InputActionAsset.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Assets/AssetHandlers.h"
#include "Assets/AssetReferences.h"
#include "Assets/PrefabAsset.h"
#include <cstdlib>
#include <chrono>
#include <cctype>
#include <cwctype>
#include <unordered_set>
#include <fstream>
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <mutex>
#include <stdexcept>
#include "Framework/Common/CpuPayload.h"
#include "Render/Buffer.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/prettywriter.h>
#include <Ext/rapidjson/inc/stringbuffer.h>

using namespace Ailu::Render;

namespace Ailu
{
    using AssetDocumentInternal::LoadAssetDocument;
    using AssetDocumentInternal::MakeStoredExternalAssetPath;

	using namespace SceneManagement;
	namespace
	{
		AssetSystem *s_asset_system = nullptr;

        const String kEmptyAssetPath;

		constexpr StringView kWindowsInvalidFileNameChars = "<>:\"/\\|?*";

        AssetOperationResult AssetFailure(const char *code, String message)
        {
            AssetOperationResult result;
            result._code = code;
            result._message = std::move(message);
            return result;
        }

        bool IsDocumentGuid(const String &text)
        {
            if (text.size() != 36u || Guid(text).IsEmpty()) return false;
            for (size_t index = 0u; index < text.size(); ++index)
            {
                const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                if (separator ? text[index] != '-' : !std::isxdigit(static_cast<unsigned char>(text[index]))) return false;
            }
            return true;
        }


		bool ShouldInjectInitializationFailure(const char *stage)
		{
			const char *requested_stage = std::getenv("AILU_TEST_RESOURCE_INIT_FAILURE_STAGE");
			return requested_stage != nullptr && String(requested_stage) == stage;
		}

		int InitializationFailure(const char *stage)
		{
			LOG_ERROR("ResourceMgr: test initialization failure injected at stage '{}'", stage);
			return -1001;
		}



		std::optional<EMeshLoader> ResolveMeshLoader(const Path &path)
		{
			const String ext = StringUtils::ToLower(PathUtils::ToUtf8(path.extension()));
			if (ext == ".fbx")
				return EMeshLoader::kFbx;
			if (ext == ".gltf" || ext == ".glb")
				return EMeshLoader::kGltf;
			return std::nullopt;
		}





		struct FbxSourceImportCacheEntry
		{
			Vector<std::weak_ptr<Mesh>> _meshes;
			Vector<std::weak_ptr<AnimationClip>> _clips;
			std::weak_ptr<SkeletonAsset> _skeleton_asset;
			bool _has_skeleton_asset = false;
		};

		std::unordered_map<String, FbxSourceImportCacheEntry> s_fbx_source_import_cache;

		Ref<Mesh> CloneImportedMesh(const Ref<Mesh> &source)
		{
			if (source == nullptr)
				return nullptr;
			Ref<Mesh> clone = dynamic_cast<SkeletonMesh *>(source.get()) != nullptr ?
				std::static_pointer_cast<Mesh>(MakeRef<SkeletonMesh>(source->Name())) : MakeRef<Mesh>(source->Name());
			clone->SetVertices(source->GetVertices());
			clone->SetNormals(source->GetNormals());
			clone->SetTangents(source->GetTangents());
			for (u8 channel = 0u; channel < Mesh::kMaxUVChannels; ++channel)
				clone->SetUVs(source->GetUVs(channel), channel);
			for (u16 submesh_index = 0u; submesh_index < source->SubmeshCount(); ++submesh_index)
				clone->AddSubmesh(source->GetIndices(submesh_index));
			clone->SetBounds(source->BoundBox());
			for (const auto &material : source->GetCacheMaterials())
				clone->AddCacheMaterial(material);
			if (auto *source_skeleton_mesh = dynamic_cast<SkeletonMesh *>(source.get()))
			{
				auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(clone.get());
				skeleton_mesh->SetBoneIndices(source_skeleton_mesh->GetBoneIndices());
				skeleton_mesh->SetBoneWeights(source_skeleton_mesh->GetBoneWeights());
				skeleton_mesh->SetMeshBindGlobalTransform(source_skeleton_mesh->GetMeshBindGlobalTransform());
                if (source_skeleton_mesh->SkeletonGuid().IsEmpty())
                    skeleton_mesh->SetSkeletonAsset(source_skeleton_mesh->SkeletonSnapshot());
                else
                    skeleton_mesh->SetSkeletonAsset(source_skeleton_mesh->SkeletonGuid(), source_skeleton_mesh->SkeletonSnapshot());
			}
			return clone;
		}

		String MakeFbxSourceCacheKey(const Path &system_path, const SourceFingerprint &fingerprint,
			const MeshImportSetting &setting)
		{
			MeshImportSetting source_setting = setting;
			source_setting._name_id.clear();
			source_setting._is_copy = false;
			source_setting._is_reimport = false;
			source_setting._mesh_name.clear();
			source_setting._is_combine_mesh = false;
			source_setting._skeleton = Guid::EmptyGuid();
			return std::format("{}|{}|{}|{}|{}", PathUtils::ToUtf8(system_path), fingerprint._content_hash,
			                   fingerprint._file_size, fingerprint._last_write_time, HashMeshImportSetting(source_setting));
		}
	}// namespace

    const std::set<String> AssetSystem::kLDRImageExt = {".png", ".PNG", ".tga", ".TGA", ".jpg", ".JPG", ".JPEG"};
    const std::set<String> AssetSystem::kHDRImageExt = {".exr", ".EXR", ".hdr", ".HDR"};
    const std::set<String> AssetSystem::kMeshExt = {".obj", ".OBJ", ".fbx", ".FBX", ".gltf", ".GLTF", ".glb", ".GLB"};
    const std::set<String> AssetSystem::kAudioExt = {".wav", ".WAV", ".mp3", ".MP3", ".flac", ".FLAC", ".ogg", ".OGG"};
    const Array<String, 3> AssetSystem::kPathScheme = {"engine://", "editor://", "project://"};

    const AssetDatabase &AssetSystem::Database() const { return _impl->_database; }
    const AssetStorage &AssetSystem::Storage() const { return _impl->_storage; }
    AssetEditor &AssetSystem::Authoring() { return _impl->_editor; }
    const AssetEditor &AssetSystem::Authoring() const { return _impl->_editor; }
    const AssetRegistry &AssetSystem::GetAssetRegistry() const { return _impl->_asset_registry; }
    u64 AssetSystem::AssetNum() const { return _impl->_database.Size(); }
    u64 AssetSystem::HandlerLoadCount() const { return _impl->_handler_load_count; }
    bool AssetSystem::IsCpuOnly() const { return _impl->_cpu_only; }

    u64 AssetSystem::AddPublishedListener(AssetPublishedListener listener)
    {
        return _impl->_asset_registry.AddPublishedListener(std::move(listener));
    }

    void AssetSystem::RemovePublishedListener(u64 id) { _impl->_asset_registry.RemovePublishedListener(id); }

    u64 AssetSystem::AddPublishedGroupListener(AssetPublishedGroupListener listener)
    {
        return _impl->_asset_registry.AddPublishedGroupListener(std::move(listener));
    }

    void AssetSystem::RemovePublishedGroupListener(u64 id) { _impl->_asset_registry.RemovePublishedGroupListener(id); }

    const Path &AssetSystem::EngineResRootPath() { return Get()._impl->_storage.Root(EAssetDomain::kEngine); }
    const Path &AssetSystem::EditorResRootPath() { return Get()._impl->_storage.Root(EAssetDomain::kEditor); }
    const Path &AssetSystem::ProjectRootPath() { return Get()._impl->_storage.ProjectRoot(); }
    const Path &AssetSystem::ProjectLibraryRootPath() { return Get()._impl->_storage.ProjectLibraryRoot(); }
    bool AssetSystem::HasRuntimeManifest() { return !Get()._impl->_storage.ManifestPath().empty(); }

    AssetHandleBase AssetSystem::FindHandleInternal(const Guid &guid) const
    {
        const auto record = _impl->_database.IsOwnerThread() ? _impl->_database.Find(guid) : std::optional<AssetRecord>{};
        return _impl->_asset_registry.FindHandle(record ? record->_guid : guid);
    }

    AssetHandleBase AssetSystem::FindHandleInternal(const String &uri) const
    {
        if (!_impl->_database.IsOwnerThread())
        {
            return {};
        }
        const auto record = _impl->_database.Find(NormalizeAssetPath(uri));
        return record ? FindHandleInternal(record->_guid) : AssetHandleBase{};
    }

    AssetHandleBase AssetSystem::FindHandleInternal(ObjectId object_id) const
    {
        return FindHandleInternal(_impl->_asset_registry.FindCurrent(object_id)._guid);
    }

    Ref<Object> AssetSystem::LoadSnapshotInternal(const Guid &guid, const ImportSetting *setting, const Type *type)
    {
        const auto record = _impl->_database.Find(guid);
        if (!record)
        {
            return nullptr;
        }
        if (record->_sub_asset)
        {
            return LoadSubAsset(record->_guid, type);
        }
        return Load(record->_uri, setting, type);
    }

    AssetReferenceBinding AssetSystem::BindLoadedUriInternal(const String &uri, bool loaded)
    {
        const auto record = _impl->_database.Find(NormalizeAssetPath(uri));
        return record && loaded ? BindAssetReference(record->_guid) : AssetReferenceBinding{};
    }

    std::optional<Guid> AssetSystem::FindLoadGuidInternal(const Guid &guid)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        return record ? std::optional<Guid>{record->_guid} : std::nullopt;
    }

    AssetSystem::AcquirePreparation AssetSystem::PrepareAcquireInternal(const Guid &guid, const Type *type, EAssetPinReason reason)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (!record || !IsTypeCompatible(type, record->_type))
        {
            return {};
        }
        return {record->_guid, BindAssetReference(record->_guid, reason)};
    }

    void AssetSystem::RequestAcquireInternal(const Guid &canonical_guid, const Type *type, AssetLoadOptions options)
    {
        _impl->_loader->Request(canonical_guid, type, options, {}, false, false, EAssetUpdateReason::kInitialLoad, true);
    }

    void AssetSystem::LoadAsyncInternal(const String &uri, const ImportSetting *setting, const Type *type, AssetLoadCompletion callback)
    {
        RequireOwner();
        String error;
        const auto record = ResolveLoadRecord(uri, type, error);
        if (!record)
        {
            _impl->_loader->Reject({}, error, std::move(callback), true);
            return;
        }
        AssetLoadOptions options;
        if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
        {
            options._defer_shader_compile = shader_setting->_defer_compile;
        }
        _impl->_loader->Request(record->_guid, type, options, std::move(callback), setting && setting->_is_reimport,
                               setting && setting->_is_reimport, EAssetUpdateReason::kInitialLoad, true);
    }

    void AssetSystem::LoadAsyncInternal(const Guid &guid, const ImportSetting *setting, const Type *type, AssetLoadCompletion callback)
    {
        RequireOwner();
        AssetLoadOptions options;
        if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
        {
            options._defer_shader_compile = shader_setting->_defer_compile;
        }
        _impl->_loader->Request(guid, type, options, std::move(callback), setting && setting->_is_reimport,
                               setting && setting->_is_reimport, EAssetUpdateReason::kInitialLoad, true);
    }

    AssetSystem::AssetSystem() : _impl(MakeScope<Impl>(*this))
    {
        AL_ASSERT_MSG(s_asset_system == nullptr, "ResourceMgr already init!");
        Type::GetAllTypes();
        s_asset_system = this;
    }

    AssetSystem::~AssetSystem()
    {
        _impl->_loader->BeginShutdown();
        _impl->_loader->Drain();
        _impl->_loader.reset();
        if (s_asset_system == this)
        {
            AssetReferenceRuntime::SetHandleResolver({});
            AssetReferenceRuntime::SetBindingResolver({});
            s_asset_system = nullptr;
        }
    }

        void AssetSystem::Init()
        {
                AL_ASSERT_MSG(s_asset_system == nullptr, "ResourceMgr already init!");
                s_asset_system = AL_NEW_TAG(EMemoryTag::kResource, AssetSystem);
        }

        void AssetSystem::Shutdown()
        {
                s_fbx_source_import_cache.clear();
                AssetReferenceRuntime::SetHandleResolver({});
                AssetReferenceRuntime::SetBindingResolver({});
                AL_DELETE(s_asset_system);
	}

	AssetSystem &AssetSystem::Get()
	{
		return *s_asset_system;
	}
	AssetSystem *AssetSystem::TryGet()
	{
		return s_asset_system;
	}

    Path AssetSystem::GetResSysPath(const String &source)
    {
        return Get()._impl->_storage.ResolvePath(source);
    }

    Path AssetSystem::GetResSysPath(EAssetDomain domain, const String &relative_path)
    {
        if (domain == EAssetDomain::kRuntime)
        {
            throw std::invalid_argument("ResourceMgr: runtime IDs have no filesystem location");
        }
        return GetResSysPath(kPathScheme[static_cast<size_t>(domain)] + relative_path);
    }

    String AssetSystem::GetAssetUri(const Path &path)
    {
        return Get()._impl->_storage.GetUri(path);
    }

    String AssetSystem::NormalizeAssetPath(const String &asset_path, EAssetDomain default_domain)
    {
        if (asset_path.empty())
        {
            return {};
        }
        String path(asset_path);
        std::replace(path.begin(), path.end(), '\\', '/');
        if (default_domain == EAssetDomain::kRuntime)
        {
            return path;
        }
        String normalized;
        return AssetStorage::NormalizeUri(path, normalized, default_domain) ? normalized : String{};
    }

    EAssetDomain AssetSystem::GetAssetPathDomain(const String &asset_path, EAssetDomain default_domain)
    {
        return AssetStorage::GetDomain(asset_path, default_domain);
    }

    bool AssetSystem::TryNormalizeAssetUri(StringView input, String &out_uri, EAssetDomain default_domain)
    {
        return AssetStorage::NormalizeUri(input, out_uri, default_domain);
    }

    bool AssetSystem::TryResolveAssetUri(StringView input, Path &out_path, EAssetDomain default_domain)
    {
        return Get()._impl->_storage.Resolve(input, out_path, default_domain);
    }



	int AssetSystem::Initialize(bool cpu_only)
	{
		AssetSystemInitConfig config;
		config._engine_root = Path(Application::GetAiluRoot()) / "Engine/Res";
		config._editor_root = Path(Application::GetAiluRoot()) / "Editor/Res";
		config._cpu_only = cpu_only;
		config._validate_builtin_roots = false;
		if (ProjectManager::Get().HasOpenedProject())
		{
			const Project &project = ProjectManager::Get().CurrentProject();
			config._project_root = project.RootDirectory();
			config._project_asset_root = project.AssetDirectory();
			config._project_library_root = project.LibraryDirectory();
			config._project_database_path = Path(project.LibraryDirectory()) / "AssetDatabase.json";
			config._cache_root = project.LibraryDirectory();
			config._mount_project = true;
			config._read_only = project.IsReadOnly();
			config._mount_editor = !project.IsReadOnly();
		}
		return Initialize(config);
	}

	int AssetSystem::Initialize(const AssetSystemInitConfig &config)
	{
		TimerBlock b("-----------------------------------------------------------ResourceMgr::Initialize");
		TimeMgr initialize_stage_timer;
		initialize_stage_timer.MarkLocal();
		auto log_initialize_stage = [&](const char *stage)
		{
			LOG_INFO("[StartupTiming] ResourceMgr stage={} ms={}", stage,
					 initialize_stage_timer.GetElapsedSinceLastLocalMark());
			initialize_stage_timer.MarkLocal();
		};
        String storage_error;
        if (!_impl->_storage.Configure(config, storage_error))
        {
            LOG_ERROR("ResourceMgr: {}", storage_error);
            return -1;
        }
        _impl->_cpu_only = config._cpu_only;
        _impl->_read_only = config._read_only;
        _impl->_project_mounted = config._mount_project;
        Render::ShaderArtifactCache::Get().ConfigurePackage({}, {});
        AssetReferenceRuntime::SetBindingResolver([this](const Guid &guid, EAssetPinReason reason)
        {
            return BindAssetReference(guid, reason);
        });
        AssetReferenceRuntime::SetHandleResolver([](const Guid &guid)
        {
            return AssetSystem::Get().GetHandle<Object>(guid);
        });
		FileManager::SetCurPath(_impl->_storage.Root(EAssetDomain::kEngine));
		if (!_impl->_storage.ManifestPath().empty())
		{
			TimeMgr runtime_manifest_timer;
			runtime_manifest_timer.MarkLocal();
			if (config._runtime_manifest != nullptr)
				RegisterRuntimeManifest(*config._runtime_manifest, config._runtime_manifest_data_root);
			else
				LoadRuntimeManifest(_impl->_storage.ManifestPath());
			LOG_INFO("[StartupTiming] ResourceMgr stage=runtime_manifest ms={}",
					 runtime_manifest_timer.GetElapsedSinceLastLocalMark());
		}
		else
		{
			for (const auto &domain: _impl->_storage.Mounts())
			{
				if (!LoadAssetDB(domain))
					return -1;
			}
		}
		log_initialize_stage("asset_database");
		if (ShouldInjectInitializationFailure("after_asset_database"))
			return InitializationFailure("after_asset_database");
		Vector<Guid> live_asset_guids;
		live_asset_guids.reserve(_impl->_database.Size());
		for (const auto &record : _impl->_database.Query())
            live_asset_guids.emplace_back(record._guid);
		if (_impl->_storage.Cache() != nullptr)
		{
			TimeMgr orphan_artifact_timer;
			orphan_artifact_timer.MarkLocal();
			_impl->_storage.Cache()->RemoveOrphanArtifacts(live_asset_guids);
			LOG_INFO("[StartupTiming] ResourceMgr stage=orphan_artifacts ms={}",
					 orphan_artifact_timer.GetElapsedSinceLastLocalMark());
		}
        auto register_handler = [this](Scope<IAssetHandler> handler)
        {
            const auto type = handler->AssetType();
            _impl->_handlers[type] = std::move(handler);
        };
		register_handler(MakeScope<SpriteAssetHandler>());
		register_handler(MakeScope<SpriteAtlasAssetHandler>());
		register_handler(MakeScope<ScriptAssetHandler>());
		register_handler(MakeScope<ShaderAssetHandler>());
		register_handler(MakeScope<ComputeShaderAssetHandler>());
		register_handler(MakeScope<RayTracingShaderAssetHandler>());
		register_handler(MakeScope<TextureAssetHandler>());
        register_handler(MakeScope<VolumeTextureAssetHandler>());
		register_handler(MakeScope<MaterialAssetHandler>());
		register_handler(MakeScope<MeshAssetHandler>());
		register_handler(MakeScope<SkeletonMeshAssetHandler>());
		register_handler(MakeScope<SkeletonAssetHandler>());
		register_handler(MakeScope<SceneAssetHandler>());
		register_handler(MakeScope<PrefabAssetHandler>());
		register_handler(MakeScope<AnimationClipAssetHandler>());
		register_handler(MakeScope<AnimationControllerAssetHandler>());
		register_handler(MakeScope<BlendSpaceAssetHandler>());
		register_handler(MakeScope<InputActionAssetHandler>());
		register_handler(MakeScope<AudioClipAssetHandler>());
		register_handler(MakeScope<GraphAssetHandler>());
                register_handler(MakeScope<WidgetAssetHandler>());
                register_handler(MakeScope<VfxAssetHandler>());
                register_handler(MakeScope<WeatherPresetHandler>());
                register_handler(MakeScope<TerrainAssetHandler>());
                register_handler(MakeScope<StaticDiffuseProbeDataAssetHandler>());
		log_initialize_stage("asset_handlers");
		if (ShouldInjectInitializationFailure("after_handlers"))
			return InitializationFailure("after_handlers");
        if (_impl->_cpu_only && ShouldInjectInitializationFailure("after_cpu_metadata"))
            return InitializationFailure("after_cpu_metadata");
        return 0;
    }

        int AssetSystem::MountProject(const AssetSystemProjectMountConfig &config)
        {
                if (_impl->_is_shutting_down)
                {
                        LOG_ERROR("ResourceMgr::MountProject: ResourceMgr is shutting down");
                        return -1;
                }
                RequireOwner();
                if (_impl->_is_notifying || _impl->_is_committing)
                    return -1;
                if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Mount project assets"))
                {
                    LOG_ERROR("ResourceMgr::MountProject requires a sealed render boundary");
                    return -1;
                }
                _impl->_loader->Drain(); // Storage replaces the DDC; all borrowed worker inputs must be retired first.
                String storage_error;
                if (!_impl->_storage.MountProject(config, storage_error))
                {
                    LOG_ERROR("ResourceMgr::MountProject: {}", storage_error);
                    return -1;
                }
                _impl->_project_mounted = true;
                _impl->_read_only = config._read_only;
                if (!LoadAssetDB(*_impl->_storage.FindMount(EAssetDomain::kProject)))
                {
                        return -1; // Preserve the mounted recovery paths for an explicit retry or normal owner cleanup.
                }
                if (ShouldInjectInitializationFailure("mount_project"))
                {
                        UnmountProject(config._fallback_cache_root);
                        return InitializationFailure("mount_project");
                }
                if (_impl->_storage.Cache() != nullptr)
                {
                        Vector<Guid> live_asset_guids;
                        live_asset_guids.reserve(_impl->_database.Size());
                        for (const auto &record : _impl->_database.Query())
            live_asset_guids.emplace_back(record._guid);
                        _impl->_storage.Cache()->RemoveOrphanArtifacts(live_asset_guids);
                }
                return 0;
        }

    void AssetSystem::UnmountProject(const Path &fallback_cache_root)
    {
        RequireOwner();
        if (_impl->_is_notifying || _impl->_is_committing)
            throw std::logic_error("UnmountProject requires an owner stable point outside callbacks");
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Unmount project assets"))
        {
            _impl->_sync_tasks.push([this, fallback_cache_root] { UnmountProject(fallback_cache_root); });
            return;
        }
        _impl->_unmounting_project = true;
        _impl->_residency_batch_tokens.clear();
        _impl->_residency_batch_scan_pending = false;
        struct UnmountScope { bool &_active; ~UnmountScope() { _active = false; } } unmount_scope{_impl->_unmounting_project};
        _impl->_loader->UnmountProject();
        s_p_file_watch_service = nullptr;
        _impl->_reload_listeners.clear();
        _impl->_pending_reload_requests.clear();
        while (!_impl->_sync_tasks.empty())
            _impl->_sync_tasks.pop();
        for (const auto &record : _impl->_database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (!record._sub_asset)
                Unregister(record._guid);
        }
        s_fbx_source_import_cache.clear();
        _impl->_storage.UnmountProject(fallback_cache_root);
        _impl->_editor.InvalidatePersistedIndex(EAssetDomain::kProject);
        _impl->_editor._deferred_sources.clear();
        _impl->_editor._deferred_assets.clear();
        _impl->_editor._new_deferred_assets.clear();
        _impl->_editor._incomplete_batch_id.clear();
        _impl->_editor._incomplete_batch_prefix = 0u;
        _impl->_project_mounted = false;
        _impl->_read_only = false;
    }

    void AssetSystem::Finalize()
    {
        RequireOwner();
        if (!_impl->_project_mounted || _impl->_read_only)
            return;
        if (Application::Instance() == nullptr || !Application::Get().IsBatchMode())
        {
            for (const auto &entry : _impl->_asset_registry.QueryResident())
            {
                const auto record = _impl->_database.Find(entry._guid);
                if (record && record->_domain == EAssetDomain::kProject && !record->_sub_asset &&
                    record->_type == Material::StaticType() && !_impl->_editor.IsDeferred(record->_guid))
                    _impl->_editor.Save(record->_guid);
            }
            _impl->_editor.SaveDatabase(EAssetDomain::kProject);
        }
    }

    void AssetSystem::BeginShutdown()
    {
        RequireOwner();
        _impl->_is_shutting_down = true;
        _impl->_residency_batch_tokens.clear();
        _impl->_residency_batch_scan_pending = false;
        _impl->_asset_registry.BeginResidencyShutdown();
        _impl->_loader->BeginShutdown();
        _impl->_pending_reload_requests.clear();
        while (!_impl->_sync_tasks.empty())
            _impl->_sync_tasks.pop();
    }

        void AssetSystem::Drain()
        {
                _impl->_loader->Drain();
        }

    void AssetSystem::ReleaseRuntimeResources()
    {
        RequireOwner();
        BeginShutdown();
        Drain();
        s_p_file_watch_service = nullptr;
        _impl->_reload_listeners.clear();
        _impl->_pending_reload_requests.clear();
        _impl->_dirty_pins.clear();
        _impl->_unused_since.clear();
        _impl->_retired_versions.clear();
        _impl->_asset_registry.Clear();
        _impl->_database.Clear();
        _impl->_editor._import_settings.clear();
        _impl->_editor._persisted_indices.clear();
        _impl->_editor._deferred_sources.clear();
        _impl->_editor._deferred_assets.clear();
        _impl->_editor._new_deferred_assets.clear();
        _impl->_editor._incomplete_batch_id.clear();
        _impl->_editor._incomplete_batch_prefix = 0u;
        while (!_impl->_pending_artifact_cleanup_guids.empty())
            _impl->_pending_artifact_cleanup_guids.pop();
        _impl->_storage.Clear();
        s_fbx_source_import_cache.clear();
    }

        bool AssetSystem::HasMountedDomain(EAssetDomain domain) const
        {
                return _impl->_storage.FindMount(domain) != nullptr;
        }

	void AssetSystem::Tick(f32 delta_time)
	{
        if (!_impl->_database.IsOwnerThread())
        {
            throw std::logic_error("ResourceMgr::Tick requires the asset owner thread");
        }
        if (_impl->_is_shutting_down)
        {
            return;
        }
        const auto pending_sync_count = _impl->_sync_tasks.size();
		const size_t pending_cleanup_count = _impl->_pending_artifact_cleanup_guids.size();
		for (size_t index = 0u; index < pending_cleanup_count; ++index)
		{
			const Guid asset_guid = _impl->_pending_artifact_cleanup_guids.front();
			_impl->_pending_artifact_cleanup_guids.pop();
			if (!_impl->_storage.Cache() || !_impl->_storage.Cache()->RemoveArtifacts(asset_guid))
				_impl->_pending_artifact_cleanup_guids.push(asset_guid);
		}
                // A save commonly emits several file notifications. Keep only the latest reason and
                // wait for a quiet interval before invoking the loader; its ArtifactKey validation
                // then determines whether source import work is actually necessary.
                Vector<std::pair<Guid, EAssetUpdateReason>> reload_requests;
                {
                        const auto now = std::chrono::steady_clock::now();
                        for (auto iter = _impl->_pending_reload_requests.begin(); iter != _impl->_pending_reload_requests.end();)
                        {
                                if (now - iter->second._last_dirty < std::chrono::milliseconds(150))
                                {
                                        ++iter;
                                        continue;
                                }
                                reload_requests.emplace_back(iter->first, iter->second._reason);
                                iter = _impl->_pending_reload_requests.erase(iter);
                        }
                }
                for (const auto &[guid, reason]: reload_requests)
                {
                        const auto record = _impl->_database.Find(guid);
                        if (record && _impl->_asset_registry.FindHandle(record->_guid).Resolve())
                            _impl->_loader->Request(guid, record->_type, {}, {}, true, false, reason, true);
                        else if (record)
                        {
                            _impl->_loader->Invalidate(record->_guid);
                            _impl->_asset_registry.MarkSourceChanged(_impl->_asset_registry.FindHandle(record->_guid));
                            CommitAssetDependencies(record->_guid, record->_dependencies, EAssetDependencyState::kUnknown);
                            if (_impl->_storage.Cache())
                                _impl->_storage.Cache()->RemoveArtifacts(record->_guid);
                        }
                }
		for (size_t index = 0u; index < pending_sync_count && !_impl->_is_shutting_down && !_impl->_sync_tasks.empty(); ++index)
		{
            auto task = std::move(_impl->_sync_tasks.front());
			_impl->_sync_tasks.pop();
            task();
		}
        _impl->_loader->Tick();
        TrimResidency(false);
	}

    void AssetSystem::CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error,
                                              Vector<AssetDependencyOrigin> origins)
    {
        RequireOwner();
        auto record = _impl->_database.Find(guid);
        if (!record)
            return;
        record->_dependencies = std::move(dependencies);
        record->_dependency_origins = std::move(origins);
        record->_dependency_state = state;
        record->_dependency_error = std::move(error);
        if (!_impl->_database.Validate(*record, true))
            return;
        decltype(_impl->_database._records) next_records, previous_records;
        decltype(_impl->_database._dependents) next_dependents, previous_dependents;
        const auto &previous = _impl->_database._records.at(record->_guid);
        std::set<Guid> keys;
        for (const auto &dependency : previous._dependencies)
            keys.insert(dependency._guid);
        for (const auto &dependency : record->_dependencies)
            keys.insert(dependency._guid);
        for (const auto &key : keys)
        {
            if (const auto found = _impl->_database._dependents.find(key); found != _impl->_database._dependents.end())
                next_dependents.emplace(key, found->second);
        }
        for (const auto &dependency : previous._dependencies)
            next_dependents[dependency._guid].erase(record->_guid);
        for (const auto &dependency : record->_dependencies)
            next_dependents[dependency._guid][record->_guid] = dependency._type;
        std::erase_if(next_dependents, [](const auto &entry) { return entry.second.empty(); });
        next_records.emplace(record->_guid, *record);
        const Vector<AssetDependencyUpdate> updates{{record->_guid, record->_dependencies}};
        const auto restore = [&]()
        {
            _impl->_database._records.erase(record->_guid);
            _impl->_database._records.insert(previous_records.extract(record->_guid));
            for (const auto &key : keys)
            {
                _impl->_database._dependents.erase(key);
                auto node = previous_dependents.extract(key);
                if (!node.empty())
                    _impl->_database._dependents.insert(std::move(node));
            }
        };
        previous_records.insert(_impl->_database._records.extract(record->_guid));
        _impl->_database._records.insert(next_records.extract(record->_guid));
        for (const auto &key : keys)
        {
            auto node = _impl->_database._dependents.extract(key);
            if (!node.empty())
                previous_dependents.insert(std::move(node));
            node = next_dependents.extract(key);
            if (!node.empty())
                _impl->_database._dependents.insert(std::move(node));
        }
        try
        {
            const auto committed = _impl->_asset_registry.CommitMetadata({}, updates);
            if (!committed._success)
                restore();
        }
        catch (...)
        {
            restore();
            throw;
        }
    }

    AssetDependencyQuery AssetSystem::GetAssetDependencies(const Guid &guid)
    {
        const auto record = _impl->_database.Find(guid);
        if (!record)
            return {EAssetDependencyState::kError, {}, {}, "Asset GUID is not registered"};
        const auto known = _impl->_database.GetDependencies(record->_guid);
        if (known._state != EAssetDependencyState::kUnknown || record->_sub_asset)
            return known;
        const Path path = GetResSysPath(record->_uri);
        std::ifstream input(path, std::ios::binary);
        String text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        auto extracted = ExtractAssetDocumentReferences(AssetTypeName(record->_type), text);
        if (!input.good() && !input.eof())
            extracted._errors.emplace_back("Typed document could not be read: " + record->_uri);
        if (!extracted._errors.empty())
        {
            CommitAssetDependencies(record->_guid, record->_dependencies, EAssetDependencyState::kError, extracted._errors.front());
            return _impl->_database.GetDependencies(record->_guid);
        }
        // Metadata discovery never constructs payloads. Script source declarations remain authoritative after load/reload;
        // an unloaded Script query retains explicit build edges until source preparation has validated its declarations.
        std::map<Guid, EAssetDependencyType> merged;
        Vector<AssetDependencyOrigin> origins;
        for (const auto &reference : extracted._references)
        {
            const auto target = reference._guid.IsEmpty() ? _impl->_database.Find(reference._uri) : _impl->_database.Find(reference._guid);
            const auto identity = target ? target->_guid : reference._guid;
            if (identity.IsEmpty() && reference._uri.empty())
                continue;
            origins.push_back({identity, reference._uri, reference._dependency_type, reference._origin_field});
            if (identity.IsEmpty())
                continue;
            const auto found = merged.find(identity);
            if (found == merged.end())
                merged.emplace(identity, reference._dependency_type);
            else if (found->second != reference._dependency_type)
                found->second = EAssetDependencyType::kBuildAndRuntime;
        }
        Vector<AssetDependency> dependencies;
        for (const auto &[identity, type] : merged)
            dependencies.emplace_back(identity, type);
        CommitAssetDependencies(record->_guid, std::move(dependencies), record->_type == ScriptAsset::StaticType() ?
                                EAssetDependencyState::kUnknown : EAssetDependencyState::kComplete, {}, std::move(origins));
        return _impl->_database.GetDependencies(record->_guid);
    }



    bool AssetSystem::ReloadAsset(const Guid &guid)
    {
        return Reload(guid, EAssetUpdateReason::kSourceChanged, false);
    }

    bool AssetSystem::Reload(const Guid &guid, EAssetUpdateReason reason, bool force_reimport)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (!record || _impl->_is_shutting_down)
            return false;
        if (_impl->_is_notifying)
        {
            _impl->_sync_tasks.push([this, guid, reason, force_reimport]() { Reload(guid, reason, force_reimport); });
            return false;
        }
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Reload asset"))
        {
            _impl->_sync_tasks.push([this, guid, reason, force_reimport] { Reload(guid, reason, force_reimport); });
            return false;
        }
        const auto ticket = _impl->_loader->Request(guid, record->_type, {}, {}, true, force_reimport, reason);
        const auto status = _impl->_loader->Wait(ticket);
        _impl->_loader->Release(ticket);
        return status._state == EAssetRequestState::kReady;
    }



    void AssetSystem::MarkAssetForReload(const Guid &guid, EAssetUpdateReason reason)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (!record || _impl->_is_shutting_down)
            return;
        auto &pending = _impl->_pending_reload_requests[record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid];
        pending._reason = reason;
        pending._last_dirty = std::chrono::steady_clock::now();
    }




	void AssetSystem::SetFileWatchService(FileWatchService *service)
	{
		s_p_file_watch_service = service;
	}

	FileWatchService *AssetSystem::GetFileWatchService()
	{
		return s_p_file_watch_service;
	}







    bool AssetSystem::GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const
    {
        return _impl->_storage.FindCookedPayload(guid, out_payload);
    }

    Ref<Shader> AssetSystem::LoadExternalShader(const Path &asset_path)
	{
		auto sys_path = asset_path;
		//auto s_setting = dynamic_cast<const ShaderImportSetting *>(setting);
		auto s = Shader::Create(sys_path.wstring());
		return s;
	}

	Ref<ComputeShader> AssetSystem::LoadExternalComputeShader(const Path &asset_path)
	{
		auto sys_path = asset_path;
		//auto s_setting = dynamic_cast<const ShaderImportSetting *>(setting);
		return ComputeShader::Create(sys_path.wstring());
	}

	//TODO:移除
	std::mutex g_mesh_load_mutex;
	List<Ref<Mesh>> AssetSystem::LoadExternalMesh(const Path &asset_path, const MeshImportSetting &setting,
		List<Ref<AnimationClip>> &clips, Ref<SkeletonAsset> *out_skeleton_asset)
	{
		std::unique_lock<std::mutex> lock(g_mesh_load_mutex);
		auto loader = ResolveMeshLoader(asset_path);
		if (!loader.has_value())
		{
			LOG_ERROR("Unsupported mesh format: {}", PathUtils::ToUtf8(asset_path));
			return {};
		}

		auto parser = CreateMeshParser(*loader);
		if (parser == nullptr)
		{
			LOG_ERROR("Failed to create mesh parser for {}", PathUtils::ToUtf8(asset_path));
			return {};
		}

		auto sys_path = asset_path;
		List<Ref<Mesh>> mesh_list{};
		List<Ref<AnimationClip>> imported_clips;
		Ref<SkeletonAsset> source_skeleton_asset;
		bool source_cache_hit = false;
		String source_cache_key;
		const bool use_source_cache = *loader == EMeshLoader::kFbx && !setting._is_combine_mesh;
		if (use_source_cache)
		{
			SourceFingerprint fingerprint;
			if (CalculateSourceFingerprint(sys_path, fingerprint))
			{
				source_cache_key = MakeFbxSourceCacheKey(sys_path, fingerprint, setting);
				auto cache_iter = s_fbx_source_import_cache.find(source_cache_key);
				if (cache_iter != s_fbx_source_import_cache.end())
				{
					const auto &entry = cache_iter->second;
					source_cache_hit = !entry._has_skeleton_asset || !entry._skeleton_asset.expired();
					for (const auto &cached_mesh : entry._meshes)
					{
						auto source_mesh = cached_mesh.lock();
						if (source_mesh == nullptr)
						{
							source_cache_hit = false;
							break;
						}
						mesh_list.emplace_back(CloneImportedMesh(source_mesh));
					}
					for (const auto &cached_clip : entry._clips)
					{
						auto source_clip = cached_clip.lock();
						if (source_clip == nullptr)
						{
							source_cache_hit = false;
							break;
						}
						auto clip = MakeRef<AnimationClip>();
						clip->CopyFrom(*source_clip);
						imported_clips.emplace_back(std::move(clip));
					}
					if (source_cache_hit && entry._has_skeleton_asset)
						source_skeleton_asset = entry._skeleton_asset.lock();
					if (!source_cache_hit)
					{
						mesh_list.clear();
						imported_clips.clear();
					}
				}
			}
		}
		if (!source_cache_hit)
		{
			MeshImportSetting source_setting = setting;
			if (use_source_cache)
			{
				source_setting._mesh_name.clear();
				source_setting._skeleton = Guid::EmptyGuid();
				source_setting._is_combine_mesh = false;
			}
			parser->Parser(sys_path.wstring(), source_setting);
			parser->GetMeshes(mesh_list);
			source_skeleton_asset = parser->GetSkeletonAsset();
			for (const Ref<AnimationClip> &clip : parser->GetAnimationClips())
				imported_clips.emplace_back(clip);
			if (use_source_cache && !source_cache_key.empty())
			{
				FbxSourceImportCacheEntry entry;
				entry._has_skeleton_asset = source_skeleton_asset != nullptr;
				if (entry._has_skeleton_asset)
					entry._skeleton_asset = source_skeleton_asset;
				for (const Ref<Mesh> &mesh : mesh_list)
					entry._meshes.emplace_back(mesh);
				for (const Ref<AnimationClip> &clip : imported_clips)
					entry._clips.emplace_back(clip);
				s_fbx_source_import_cache[source_cache_key] = std::move(entry);
			}
		}
		if (!setting._mesh_name.empty() && !setting._is_combine_mesh)
		{
			for (auto mesh_iter = mesh_list.begin(); mesh_iter != mesh_list.end();)
			{
				if (*mesh_iter == nullptr || (*mesh_iter)->Name() != setting._mesh_name)
					mesh_iter = mesh_list.erase(mesh_iter);
				else
					++mesh_iter;
			}
		}
		lock.unlock(); // CPU importer/cache section ends before any blocking asset dependency request.
		Ref<SkeletonAsset> skeleton_asset = source_skeleton_asset;
		if (!setting._skeleton.IsEmpty() && skeleton_asset != nullptr)
		{
			Ref<SkeletonAsset> target_skeleton = GetHandle<SkeletonAsset>(setting._skeleton).ResolveMutableSnapshot();
			if (target_skeleton == nullptr)
				target_skeleton = LoadSnapshot<SkeletonAsset>(setting._skeleton);
			if (target_skeleton == nullptr)
			{
				LOG_WARNING("Skeleton remap skipped: target SkeletonAsset {} could not be loaded", setting._skeleton.ToString());
			}
			else
			{
				const Skeleton &source = skeleton_asset->GetSkeleton();
				const Skeleton &target = target_skeleton->GetSkeleton();
				Vector<u16> bone_remap(source.JointNum(), Joint::kInvalidJointIndex);
				for (u32 source_index = 0u; source_index < source.JointNum(); ++source_index)
				{
					const i32 target_index = Skeleton::GetJointIndexByName(target, source[source_index]._name);
					if (target_index < 0)
					{
						LOG_WARNING("Skeleton remap: source bone '{}' does not exist in target skeleton '{}'; "
						            "mesh remap will fail only if the bone is weighted",
						          source[source_index]._name, target_skeleton->Name());
						continue;
					}
					bone_remap[source_index] = static_cast<u16>(target_index);
				}

				for (const Ref<Mesh> &mesh : mesh_list)
				{
					auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(mesh.get());
					if (skeleton_mesh == nullptr || !skeleton_mesh->RemapBoneIndices(bone_remap))
					{
						LOG_ERROR("Skeleton remap failed for mesh '{}'", mesh != nullptr ? mesh->Name() : String{});
						return {};
					}
					skeleton_mesh->SetSkeletonAsset(setting._skeleton, target_skeleton);
				}
				skeleton_asset = std::move(target_skeleton);
			}
		}
		if (!setting._skeleton.IsEmpty() && source_skeleton_asset != nullptr && skeleton_asset != source_skeleton_asset)
		{
			const Skeleton &source = source_skeleton_asset->GetSkeleton();
			const Skeleton &target = skeleton_asset->GetSkeleton();
			for (const Ref<AnimationClip> &clip : imported_clips)
			{
				if (!clip->RemapToSkeleton(source, target))
				{
					LOG_ERROR("Animation clip '{}' skeleton remap failed from '{}' to '{}'", clip->Name(),
					          source_skeleton_asset->Name(), skeleton_asset->Name());
					return {};
				}
				clip->SkeletonGuid(setting._skeleton);
			}
		}
		if (out_skeleton_asset != nullptr)
			*out_skeleton_asset = skeleton_asset;
		for (auto &mesh: mesh_list)
		{
			mesh->Apply();
		}
		for (auto &clip: imported_clips)
			clips.emplace_back(clip);
		return mesh_list;
	}

    Ref<Texture2D> AssetSystem::LoadExternalTexture(const Path &asset_path, const ImportSetting &settings)
    {
        CpuDiagnosticScope diagnostic_scope("texture.load_external");
        PROFILE_BLOCK_CPU("texture.load_external");
        const auto *texture_settings = dynamic_cast<const TextureImportSetting *>(&settings);
        if (texture_settings == nullptr)
        {
            LOG_ERROR("Invalid import settings for external texture {}", PathUtils::ToUtf8(asset_path));
            return nullptr;
        }
        TimeMgr texture_load_timer;
        texture_load_timer.MarkLocal();
        TextureArtifact artifact;
        if (!TextureImporter::DecodeExternal(asset_path.wstring(), *texture_settings, artifact))
        {
            LOG_ERROR("External texture decode failed for {}", PathUtils::ToUtf8(asset_path));
            return nullptr;
        }
        auto texture = CreateTextureFromArtifact(artifact);
        if (texture == nullptr) return nullptr;
        texture->Name(PathUtils::GetFileName(PathUtils::ToUtf8(asset_path)));
        texture->SetSamplerDesc(texture_settings->_sampler_desc);
        {
            CpuDiagnosticScope upload_scope("texture.apply_submit", artifact._pixel_data.size());
            PROFILE_BLOCK_CPU("texture.apply_submit");
            texture->Apply();
        }
        LOG_INFO("[StartupTiming] ExternalTextureLoad path={} ms={}", PathUtils::ToUtf8(asset_path),
                 texture_load_timer.GetElapsedSinceLastLocalMark());
        return texture;
    }
    ExternalTexturePrepareTicket AssetSystem::RequestExternalTexturePrepare(const Path &path, const TextureImportSetting &setting,
                                                                            String expected_source_hash, u32 max_dimension,
                                                                            EExternalTextureSourceValidation validation)
    {
        RequireOwner();
        return _impl->_loader->RequestExternalTexturePrepare(path, setting, std::move(expected_source_hash), max_dimension, validation);
    }
    ExternalTexturePrepareStatus AssetSystem::QueryExternalTexturePrepare(ExternalTexturePrepareTicket ticket) const
    {
        RequireOwner();
        return _impl->_loader->QueryExternalTexturePrepare(ticket);
    }
    void AssetSystem::CancelExternalTexturePrepare(ExternalTexturePrepareTicket ticket)
    {
        RequireOwner();
        _impl->_loader->CancelExternalTexturePrepare(ticket);
    }
    void AssetSystem::ReleaseExternalTexturePrepare(ExternalTexturePrepareTicket ticket)
    {
        RequireOwner();
        _impl->_loader->ReleaseExternalTexturePrepare(ticket);
    }
    ExternalTexturePrepareDiagnostics AssetSystem::ExternalTexturePreparationDiagnostics() const
    {
        RequireOwner();
        return _impl->_loader->ExternalTexturePreparationDiagnostics();
    }
    AssetLoadTicket AssetSystem::RequestLoad(const Guid &guid, const Type *type, AssetLoadOptions options, AssetLoader::Completion callback)
    {
        RequireOwner();
        return _impl->_loader->Request(guid, type, options, std::move(callback));
    }
    AssetLoadTicket AssetSystem::RequestLoad(const String &input, const Type *type, AssetLoadOptions options, AssetLoader::Completion callback)
    {
        RequireOwner();
        String error;
        const auto record = ResolveLoadRecord(input, type, error);
        return record ? _impl->_loader->Request(record->_guid, type, options, std::move(callback)) : _impl->_loader->Reject({}, error, std::move(callback));
    }
    std::optional<AssetRecord> AssetSystem::ResolveLoadRecord(const String &input, const Type *type, String &error)
    {
        RequireOwner();
        const auto uri = NormalizeAssetPath(input);
        if (const auto record = _impl->_database.Find(uri))
            return record;
        if (_impl->_is_notifying || _impl->_is_shutting_down || uri.empty() || !type)
        {
            error = "Runtime asset discovery requires an owner stable point and a valid URI/type";
            return {};
        }
        AssetRecord record;
        if (!ReadDocumentRecord(uri, record, error) || !IsTypeCompatible(type, record._type))
        {
            if (error.empty())
                error = "Runtime asset document type is incompatible";
            return {};
        }
        // Runtime discovery indexes existing documents without authoring writes, including readonly engine/editor/strict domains.
        if (!IndexSubAssets(record, _impl->_storage.ResolvePath(uri), true))
        {
            error = "Runtime asset metadata or child identities conflict with Catalog";
            return {};
        }
        return _impl->_database.Find(record._guid);
    }
    AssetLoadTicket AssetSystem::RequestReload(const Guid &guid, bool force_reimport, EAssetUpdateReason reason)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (record && _impl->_editor.EditState(record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid).IsDirty())
            return _impl->_loader->Reject(guid, "Reload conflicts with unsaved asset edits");
        return record ? _impl->_loader->Request(guid, record->_type, {}, {}, true, force_reimport, reason) : _impl->_loader->Reject(guid, "Asset is not registered");
    }
    AssetLoadStatus AssetSystem::QueryLoad(AssetLoadTicket ticket) const { RequireOwner(); return _impl->_loader->Query(ticket); }
    void AssetSystem::CancelLoad(AssetLoadTicket ticket) { RequireOwner(); _impl->_loader->Cancel(ticket); }
    AssetLoadStatus AssetSystem::WaitLoad(AssetLoadTicket ticket)
    {
        RequireOwner();
        return _impl->_loader->Wait(ticket);
    }
    void AssetSystem::ReleaseLoad(AssetLoadTicket ticket) { RequireOwner(); _impl->_loader->Release(ticket); }
    void AssetSystem::SetLoadBudget(AssetLoadBudget budget) { RequireOwner(); _impl->_loader->SetBudget(budget); }
    AssetLoadDiagnostics AssetSystem::LoadDiagnostics() const { RequireOwner(); return _impl->_loader->Diagnostics(); }

    Ref<Object> AssetSystem::Load(const String &input, const ImportSetting *setting, const Type *type)
    {
        RequireOwner();
        if (_impl->_is_shutting_down)
            return nullptr;
        const auto uri = NormalizeAssetPath(input);
        const auto record = _impl->_database.Find(uri);
        if (!type || uri.empty())
            return nullptr;
        if (record && !IsTypeCompatible(type, record->_type))
            return nullptr;
        if (record && (!setting || !setting->_is_reimport))
            if (auto current = GetHandle<Object>(record->_guid).ResolveMutableSnapshot())
                return current;
        if (_impl->_is_notifying)
        {
            _impl->_sync_tasks.push([this, uri, type]() { Load(uri, nullptr, type); });
            return nullptr;
        }
        const bool replaces_current = record &&
            _impl->_asset_registry.FindHandle(record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid).Resolve() != nullptr;
        if (replaces_current && Render::g_pGfxContext != nullptr &&
            !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Synchronous asset replacement"))
            throw std::logic_error("Synchronous asset replacement requires a sealed render boundary; use RequestReload and retain its ticket");
        AssetLoadOptions options;
        if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(setting))
            options._defer_shader_compile = shader_setting->_defer_compile;
        const bool explicit_retry = record && _impl->_asset_registry.FindHandle(record->_guid).ReadState()._state == EAssetLoadState::kFailed;
        const auto ticket = setting && setting->_is_reimport && record ? RequestReload(record->_guid, true) :
                            explicit_retry ? RequestReload(record->_guid, false, EAssetUpdateReason::kInitialLoad) : RequestLoad(uri, type, options);
        const auto status = _impl->_loader->Wait(ticket);
        _impl->_loader->Release(ticket);
        if (status._state != EAssetRequestState::kReady)
            LOG_ERROR("Asset load failed: {}: {}", uri, status._error);
        return status._object;
    }
    Ref<Object> AssetSystem::LoadSubAsset(const Guid &guid, const Type *type)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (!record || !record->_sub_asset || !IsTypeCompatible(type, record->_type))
            return nullptr;
        if (auto current = GetHandle<Object>(record->_guid).ResolveMutableSnapshot())
            return current;
        if (_impl->_is_notifying)
        {
            _impl->_sync_tasks.push([this, guid, type]() { LoadSubAsset(guid, type); });
            return nullptr;
        }
        if (_impl->_asset_registry.FindHandle(record->_sub_asset->_owner_guid).Resolve() != nullptr && Render::g_pGfxContext != nullptr &&
            !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Synchronous subasset replacement"))
            throw std::logic_error("Synchronous subasset replacement requires a sealed render boundary; use RequestLoad and retain its ticket");
        const auto ticket = RequestLoad(guid, type);
        const auto status = _impl->_loader->Wait(ticket);
        _impl->_loader->Release(ticket);
        return status._object;
    }


	AssetPath AssetSystem::GetAssetPath(Object *obj) const
    {
        const auto guid = GetAssetGuid(obj);
        return guid.IsEmpty() ? String{} : GuidToAssetPath(guid);
    }

    Guid AssetSystem::GetAssetGuid(Object *object) const
    {
        return object ? _impl->_asset_registry.FindCurrent(object->ID())._guid : Guid::EmptyGuid();
    }

    String AssetSystem::GuidToAssetPath(const Guid &guid) const
    {
        auto record = _impl->_database.Find(guid);
        if (record && record->_sub_asset)
            record = _impl->_database.Find(record->_sub_asset->_owner_guid);
        return record ? record->_uri : String{};
    }





	bool AssetSystem::LoadAssetDB(const AssetMount& domain)
	{
		String recovery_error;
		if (!_impl->_editor.RecoverPendingBatch(domain._domain, recovery_error))
		{
			LOG_ERROR("Asset batch recovery failed before index loading: {}", recovery_error);
			return false;
		}
		_impl->_editor.BeginPersistedIndexLoad(domain);
		JsonArchive ar;
		ar.Load(domain._database_path);
		if (!ar.IsLoaded())
		{
			LOG_ERROR("Load asset_db with path: {} failed!", PathUtils::ToUtf8(domain._database_path));
			return true; // A missing ordinary index retains the existing empty-domain startup behavior.
		}

		// Navigate into the "assets" array
		ar.BeginObject("assets");
		FStructedArchive::EStructedDataType type;
		u32 count = ar.BeginArray(type);
		for (u32 i = 0; i < count; ++i)
		{
			String guid_str, asset_path_str, type_name;

			ar.BeginObject(std::to_string(i));

			ar.BeginObject("guid");
			ar.ReadString(guid_str);
			ar.EndObject();

			ar.BeginObject("path");
			ar.ReadString(asset_path_str);
			ar.EndObject();

			ar.BeginObject("type");
			ar.ReadString(type_name);
			ar.EndObject();

			ar.EndObject(); // end of array item

			String asset_path = NormalizeAssetPath(asset_path_str, domain._domain);

            AssetRecord record;
            record._guid = Guid(guid_str);
            record._uri = asset_path;
            record._name = PathUtils::GetFileName(asset_path);
            record._type = FindAssetType(type_name);
            record._domain = domain._domain;
            const auto result = _impl->_database.Register(record);
            if (!result)
            {
                LOG_ERROR("LoadAssetDB: {}: {} uri={}", result._code, result._message, asset_path);
                _impl->_editor.InvalidatePersistedIndex(domain._domain);
                continue;
            }
            _impl->_asset_registry.GetOrCreateHandle<Object>(record._guid);
            const Path document_path = GetResSysPath(record._uri);
            const auto document_before = AssetEditor::FingerprintFile(document_path);
            bool document_identity_verified = false;
            IndexSubAssets(record, document_path, false, &document_identity_verified);
            _impl->_editor.RememberLoadedIndexEntry(record, document_before, document_identity_verified);
		}
		ar.EndArray();
		ar.EndObject();
		_impl->_editor.FinishPersistedIndexLoad(domain._domain);
		return true;
	}


	void AssetSystem::LoadRuntimeManifest(const Path &manifest_path)
	{
		Build::PackageManifest manifest;
		String error;
		TimeMgr manifest_load_timer;
		manifest_load_timer.MarkLocal();
		if (!Build::PackageManifestReader::Load(manifest_path, manifest_path.parent_path(), manifest, error,
												 Build::EPackageManifestValidationMode::kRuntimeFast, true))
		{
			throw std::runtime_error("RUNTIME_MANIFEST_INVALID: " + error);
		}
		LOG_INFO("[StartupTiming] ResourceMgr stage=manifest_parse ms={}",
				 manifest_load_timer.GetElapsedSinceLastLocalMark());
		RegisterRuntimeManifest(manifest, manifest_path.parent_path());
	}

	void AssetSystem::RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root)
	{
		TimeMgr manifest_setup_timer;
		manifest_setup_timer.MarkLocal();
        if (!manifest._pso_recipe_warning.empty())
            LOG_WARNING("Optional packaged PSO Recipe ignored: {}", manifest._pso_recipe_warning);
        if (!_impl->_cpu_only && manifest._has_pso_recipe)
            Render::GraphicsPipelineStateMgr::Get().LoadPackageRecipes(
                Build::PackageManifestReader::ResolveDataPath(data_root, manifest._pso_recipe._file._path));
		Render::ShaderArtifactCache::Get().ConfigurePackage(manifest, data_root);
		LOG_INFO("[StartupTiming] ResourceMgr stage=manifest_setup ms={}",
				 manifest_setup_timer.GetElapsedSinceLastLocalMark());
		TimeMgr manifest_records_timer;
		manifest_records_timer.MarkLocal();
		_impl->_storage.ClearCookedPayloads();
		for (const auto &record : manifest._assets)
		{
            AssetRecord metadata;
            metadata._guid = record._guid;
            if (!WideToUtf8(record._logical_path, metadata._uri))
            {
                throw std::runtime_error("RUNTIME_MANIFEST_INVALID_UTF8: invalid asset path");
            }
            metadata._name = PathUtils::GetFileName(metadata._uri);
            metadata._type = FindAssetType(record._type);
            metadata._domain = record._domain;
            const auto registered = _impl->_database.Register(metadata);
            if (!registered)
                throw std::runtime_error("RUNTIME_MANIFEST_IDENTITY_CONFLICT: " + registered._message);
            _impl->_asset_registry.GetOrCreateHandle<Object>(record._guid);
			if (record._has_artifact_key)
			{
				const auto cooked_file = std::find_if(record._files.begin(), record._files.end(),
				                                      [](const Build::PackageFileRecord &file)
				                                      { return file._role == "cooked"; });
				if (cooked_file != record._files.end())
				{
					RuntimeCookedPayload payload;
					payload._path = Build::PackageManifestReader::ResolveDataPath(
					    data_root, cooked_file->_path);
					payload._artifact_key = record._artifact_key;
					payload._type = record._format == "cooked-texture-v1"
					    ? EAssetArtifactType::kTexture
					    : record._format == "cooked-mesh-v1" ? EAssetArtifactType::kMesh
					                                          : EAssetArtifactType::kAnimationClip;
					if (!payload._path.empty())
						_impl->_storage.SetCookedPayload(record._guid, std::move(payload));
				}
			}
            IndexSubAssets(metadata, GetResSysPath(metadata._uri));
		}
        for (const auto &child : manifest._sub_assets)
        {
            const auto record = _impl->_database.Find(child._guid);
            if (!record || !record->_sub_asset || record->_sub_asset->_owner_guid != child._owner_guid)
            {
                throw std::runtime_error("RUNTIME_MANIFEST_SUB_ASSET_MISSING: " + child._guid.ToString());
            }
            if (child._type != "SubAsset")
            {
                // Manifest child types are kind tags; the CPU document index owns the reflected runtime type.
                const Type *type = child._type == "Material" ? Material::StaticType()
                    : child._type == "Sprite" ? Sprite::StaticType() : nullptr;
                if (type == nullptr || !IsTypeCompatible(type, record->_type) || record->_guid != child._guid ||
                    child._selector != record->_sub_asset->_local_id)
                {
                    throw std::runtime_error("RUNTIME_MANIFEST_SUB_ASSET_CONFLICT: " + child._guid.ToString());
                }
            }
        }
		LOG_INFO("[StartupTiming] ResourceMgr stage=manifest_records ms={}",
				 manifest_records_timer.GetElapsedSinceLastLocalMark());
	}
    Vector<SubAssetLoadResult> AssetSystem::BuildEmbeddedMaterialCandidates(const AssetRecord &owner, const Ref<Mesh> &mesh,
                                                                           std::span<const Guid> slot_material_assets,
                                                                           std::span<const AssetDependencySnapshot> dependencies, bool dependencies_prepared)
    {
        RequireOwner();
        if (!mesh || owner._guid.IsEmpty() || owner._sub_asset)
            throw std::invalid_argument("Embedded material candidates require a mesh and top-level owner identity");
        const auto resolve_dependency = [&]<typename T>(const Guid &guid) -> Ref<T>
        {
            for (const auto &dependency : dependencies)
            {
                if (dependency._guid == guid)
                    return std::dynamic_pointer_cast<T>(dependency._object);
            }
            auto object = GetHandle<T>(guid).ResolveMutableSnapshot();
            // Authoring has no loader plan; its explicit owner call retains the original blocking behavior.
            if (!object && !dependencies_prepared)
                object = LoadSnapshot<T>(guid);
            return object;
        };
        const auto &cached = mesh->GetCacheMaterials();
        MeshAssetDocument document;
        document._material_identity_version = 1u;
        for (size_t index = 0u; index < cached.size(); ++index)
        {
            const auto &material = cached[index];
            const Guid external_guid = index < slot_material_assets.size() ? slot_material_assets[index] : material._asset_guid;
            mesh->SetCacheMaterialAssetGuid(static_cast<u16>(index), external_guid);
            if (!external_guid.IsEmpty())
            {
                // Persistent material references remain independent assets, never synthetic children of this mesh.
                if (!resolve_dependency.template operator()<Material>(external_guid))
                    throw std::runtime_error("Mesh material dependency is unavailable: " + external_guid.ToString());
                document._materials.push_back(external_guid.ToString());
                continue;
            }
            document._materials.emplace_back();
            auto &entry = document._embedded_materials.emplace_back();
            entry._local_id = Render::GetImportedMaterialLocalId(material);
            entry._name = material._name;
            entry._slot = static_cast<u16>(index);
            entry._legacy_slots = material._legacy_slots;
            if (material._local_id.empty())
                entry._legacy_slots.push_back(static_cast<u16>(index));
        }
        const auto extracted = ExtractMeshSubAssets(owner._guid, document);
        if (!extracted._errors.empty())
            throw std::invalid_argument("Invalid embedded material manifest: " + extracted._errors.front());
        Ref<Shader> standard_shader;
        Guid standard_shader_guid;
        if (!extracted._sub_assets.empty())
        {
            const auto shader_record = _impl->_database.Find("engine://Shaders/hlsl/defered_standard_lit.alasset");
            if (shader_record)
            {
                standard_shader_guid = shader_record->_guid;
                if (dependencies_prepared)
                    standard_shader = resolve_dependency.template operator()<Shader>(standard_shader_guid);
            }
            if (!dependencies_prepared)
                standard_shader = Shader::s_p_defered_standart_lit.lock();
            else if (!standard_shader)
                throw std::runtime_error("Embedded material requires its prepared standard Shader dependency");
        }
        Vector<SubAssetLoadResult> candidates;
        candidates.reserve(extracted._sub_assets.size());
        for (const auto &entry : extracted._sub_assets)
        {
            if (entry._slot >= cached.size())
                throw std::invalid_argument("Embedded material slot is outside the mesh material cache");
            const auto &material_info = cached[entry._slot];
            auto material = MakeRef<Material>(standard_shader.get(), "MAT_" + material_info._name + "_embedded");
            material->SetVector(StandardMaterialProperty::kAlbedo._value_name, Math::Colors::kWhite);
            material->SetFloat(StandardMaterialProperty::kRoughness._value_name, 1.0f);
            material->SetFloat(StandardMaterialProperty::kMetallic._value_name, 0.0f);
            if (!material)
                throw std::runtime_error("Could not create embedded material candidate");
            SubAssetLoadResult candidate;
            candidate._guid = entry._guid;
            candidate._local_id = entry._local_id;
            candidate._name = entry._name;
            candidate._aliases = entry._legacy_aliases;
            candidate._dependencies.emplace_back(owner._guid, EAssetDependencyType::kRuntime);
            if (standard_shader && !standard_shader_guid.IsEmpty())
                candidate._dependencies.emplace_back(standard_shader_guid, EAssetDependencyType::kRuntime);
            for (u8 texture_index = 0u; texture_index < 3u; ++texture_index)
            {
                const auto &texture_source = material_info._textures[texture_index];
                if (texture_source.empty())
                    continue;
                Ref<Texture2D> texture;
                if (const auto record = _impl->_database.Find(texture_source); record && record->_type == Texture2D::StaticType())
                {
                    texture = resolve_dependency.template operator()<Texture2D>(record->_guid);
                    if (!texture)
                        LOG_WARNING("ASSET_DEPENDENCY_FALLBACK asset={} material={} texture={} (retain standard material defaults)",
                                    owner._uri, entry._name, record->_guid.ToString());
                    candidate._dependencies.emplace_back(record->_guid, EAssetDependencyType::kRuntime);
                }
                else
                {
                    LOG_MODULE_DEBUG(ELogModule::kAsset, "Asset integrate owner work: embedded source Texture decode, owner={}, source={}",
                                     owner._uri, texture_source);
                    auto setting = TextureImportSetting::Default();
                    setting._is_srgb = texture_index != 1u;
                    texture = LoadExternalTexture(GetResSysPath(texture_source), setting);
                }
                if (texture)
                {
                    const auto property = texture_index == 0u ? StandardMaterialProperty::kAlbedo._tex_name :
                        texture_index == 1u ? StandardMaterialProperty::kNormal._tex_name : StandardMaterialProperty::kEmission._tex_name;
                    // SetTexture acquires the exact texture Ref; the child Material owns generated texture snapshots.
                    material->SetTexture(property, texture.get());
                }
            }
            material->SetVector(StandardMaterialProperty::kAlbedo._value_name, material_info._diffuse);
            material->SetFloat(StandardMaterialProperty::kRoughness._value_name, material_info._roughness);
            material->SetVector(StandardMaterialProperty::kEmission._value_name, material_info._emissive);
            candidate._object = std::move(material);
            candidates.push_back(std::move(candidate));
        }
        return candidates;
    }

    bool AssetSystem::IndexSubAssets(const AssetRecord &owner, const Path &system_path, bool register_owner, bool *document_identity_verified)
    {
        if (document_identity_verified)
            *document_identity_verified = false;
        RequireOwner();
        const auto registered_owner = _impl->_database.Find(owner._guid);
        if (_impl->_is_committing || _impl->_is_notifying || _impl->_is_shutting_down ||
            (registered_owner && (registered_owner->_guid != owner._guid || registered_owner->_sub_asset ||
                registered_owner->_type != owner._type || registered_owner->_uri != owner._uri || registered_owner->_domain != owner._domain)))
            return false;
        const bool adding_owner = !registered_owner;
        if (adding_owner)
        {
            auto validated_owner = owner;
            if (!register_owner || !_impl->_database.Validate(validated_owner, false) || validated_owner._sub_asset ||
                validated_owner._uri != owner._uri || !IsDocumentGuid(owner._guid.ToString()))
                return false;
        }
        SubAssetExtraction extracted;
        if (owner._type == SpriteAtlas::StaticType())
        {
            SpriteAtlasAssetDocument document;
            if (!LoadAssetDocument(system_path, document) || Guid(document._header._guid) != owner._guid ||
                FindAssetType(document._header._asset_type) != owner._type)
                return false;
            if (document_identity_verified)
                *document_identity_verified = document._header._format_version == kSerializedAssetDocumentVersion;
            extracted = ExtractSpriteAtlasSubAssets(owner._guid, document);
        }
        else if (IsTypeCompatible(Mesh::StaticType(), owner._type))
        {
            MeshAssetDocument document;
            if (!LoadAssetDocument(system_path, document) || Guid(document._header._guid) != owner._guid ||
                FindAssetType(document._header._asset_type) != owner._type)
                return false;
            if (document_identity_verified)
                *document_identity_verified = document._header._format_version == kSerializedAssetDocumentVersion;
            if (document._material_identity_version > 1u)
                return false;
            extracted = ExtractMeshSubAssets(owner._guid, document);
        }
        else if (!adding_owner)
            return true;
        if (extracted._missing_embedded_manifest)
            LOG_WARNING("EMBEDDED_MATERIAL_MANIFEST_MISSING: {}", owner._uri);
        for (const auto &error : extracted._errors)
            LOG_ERROR("SUB_ASSET_MANIFEST_INVALID: {}: {}", owner._uri, error);
        if (!extracted._errors.empty())
            return false;

        // Stage only this owner's metadata and records with dependencies on newly introduced aliases.
        // No payload is created, replaced, or published while indexing documents.
        decltype(_impl->_database._records) next_records, old_records;
        decltype(_impl->_database._edit_states) next_edits, old_edits;
        decltype(_impl->_database._uri_to_guid) next_uris, old_uris;
        decltype(_impl->_database._children) next_children, old_children;
        decltype(_impl->_database._aliases) next_aliases, old_aliases;
        decltype(_impl->_database._aliases_by_child) next_alias_children, old_alias_children;
        decltype(_impl->_database._dependents) next_dependents, old_dependents;
        std::set<Guid> incoming, record_keys, child_keys, alias_keys, dependent_keys;
        const std::set<Guid> owner_keys{owner._guid};
        const std::set<String> uri_keys = adding_owner ? std::set<String>{owner._uri} : std::set<String>{};
        std::map<Guid, Guid> identity_owners, desired_aliases;
        std::set<String> local_ids;
        Vector<Guid> identities, removed;
        Vector<AssetDependencyUpdate> dependency_updates;
        AssetRegistryCommitResult committed;
        bool installed = false;
        auto replace_nodes = [](auto &destination, auto &replacement, auto &backup, const auto &keys)
        {
            for (const auto &key : keys)
            {
                auto old_node = destination.extract(key);
                if (!old_node.empty())
                    backup.insert(std::move(old_node));
                auto next_node = replacement.extract(key);
                if (!next_node.empty())
                    destination.insert(std::move(next_node));
            }
        };
        auto restore_nodes = [](auto &destination, auto &backup, const auto &keys)
        {
            for (const auto &key : keys)
            {
                destination.erase(key);
                auto node = backup.extract(key);
                if (!node.empty())
                    destination.insert(std::move(node));
            }
        };
        auto rollback = [&]()
        {
            restore_nodes(_impl->_database._records, old_records, record_keys);
            restore_nodes(_impl->_database._edit_states, old_edits, record_keys);
            restore_nodes(_impl->_database._uri_to_guid, old_uris, uri_keys);
            restore_nodes(_impl->_database._children, old_children, owner_keys);
            restore_nodes(_impl->_database._aliases, old_aliases, alias_keys);
            restore_nodes(_impl->_database._aliases_by_child, old_alias_children, child_keys);
            restore_nodes(_impl->_database._dependents, old_dependents, dependent_keys);
        };
        try
        {
            if (adding_owner)
            {
                next_records.emplace(owner._guid, owner);
                next_uris.emplace(owner._uri, owner._guid);
                record_keys.insert(owner._guid);
                identities.push_back(owner._guid);
            }
            const auto previous_children = _impl->_database.Children(owner._guid);
            std::map<String, Guid> previous_locators;
            for (const auto &guid : previous_children)
            {
                record_keys.insert(guid);
                child_keys.insert(guid);
                previous_locators.emplace(_impl->_database._records.at(guid)._sub_asset->_local_id, guid);
                if (const auto aliases = _impl->_database._aliases_by_child.find(guid); aliases != _impl->_database._aliases_by_child.end())
                    alias_keys.insert(aliases->second.begin(), aliases->second.end());
            }
            for (const auto &child : extracted._sub_assets)
            {
                AssetRecord record;
                record._guid = child._guid;
                record._name = child._name;
                record._type = FindAssetType(child._type);
                record._domain = owner._domain;
                record._sub_asset = SubAssetLocation{owner._guid, child._local_id};
                record._dependencies = {{owner._guid, EAssetDependencyType::kRuntime}};
                record._dependency_state = EAssetDependencyState::kComplete;
                WString validated;
                const auto previous = _impl->_database._records.find(record._guid);
                const auto previous_locator = previous_locators.find(child._local_id);
                const bool correct_type = owner._type == SpriteAtlas::StaticType() ? record._type == Sprite::StaticType() :
                    record._type == Material::StaticType();
                if (record._guid.IsEmpty() || record._guid == owner._guid || !correct_type || child._local_id.empty() ||
                    child._local_id.find('\0') != String::npos || !Utf8ToWide(child._local_id, validated) ||
                    _impl->_database._aliases.contains(record._guid) || !incoming.insert(record._guid).second || !local_ids.insert(child._local_id).second ||
                    (previous_locator != previous_locators.end() && previous_locator->second != record._guid) ||
                    (previous != _impl->_database._records.end() && (!previous->second._sub_asset || previous->second._type != record._type ||
                        previous->second._sub_asset->_owner_guid != owner._guid || previous->second._sub_asset->_local_id != child._local_id)))
                    return false;
                const auto register_identity = [&](const Guid &identity)
                {
                    if (identity.IsEmpty() || identity == owner._guid)
                        return false;
                    const auto [found, inserted] = identity_owners.emplace(identity, record._guid);
                    if (!inserted && found->second != record._guid)
                        return false;
                    if (identity != record._guid && _impl->_database._records.contains(identity))
                        return false;
                    const auto existing = _impl->_database._aliases.find(identity);
                    return existing == _impl->_database._aliases.end() || existing->second == record._guid;
                };
                if (!register_identity(record._guid))
                    return false;
                for (const auto &alias : child._legacy_aliases)
                {
                    if (!register_identity(alias))
                        return false;
                    if (alias == child._guid)
                        continue;
                    desired_aliases.emplace(alias, child._guid);
                    alias_keys.insert(alias);
                    if (const auto affected = _impl->_database._dependents.find(alias); affected != _impl->_database._dependents.end())
                        for (const auto &[guid, dependency_type] : affected->second)
                            record_keys.insert(guid);
                }
                next_records.emplace(record._guid, std::move(record));
                record_keys.insert(child._guid);
                child_keys.insert(child._guid);
                identities.push_back(child._guid);
            }
            for (const auto &guid : previous_children)
                if (!incoming.contains(guid))
                    removed.push_back(guid);
            for (const auto &guid : record_keys)
            {
                if (!child_keys.contains(guid) && !next_records.contains(guid))
                    next_records.emplace(guid, _impl->_database._records.at(guid));
                if (next_records.contains(guid))
                {
                    const auto previous = _impl->_database._edit_states.find(guid);
                    next_edits.emplace(guid, previous == _impl->_database._edit_states.end() ? AssetEditState{} : previous->second);
                }
            }
            for (auto &[guid, metadata] : next_records)
            {
                std::map<Guid, EAssetDependencyType> normalized;
                for (const auto &dependency : metadata._dependencies)
                {
                    if (dependency._type != EAssetDependencyType::kRuntime && dependency._type != EAssetDependencyType::kBuild &&
                        dependency._type != EAssetDependencyType::kBuildAndRuntime)
                        return false;
                    if (dependency._guid.IsEmpty())
                        continue;
                    const auto alias = desired_aliases.find(dependency._guid);
                    Guid canonical = alias == desired_aliases.end() ? _impl->_database.CanonicalGuid(dependency._guid) : alias->second;
                    if (canonical.IsEmpty())
                        canonical = dependency._guid;
                    const auto [found, inserted] = normalized.emplace(canonical, dependency._type);
                    if (!inserted && found->second != dependency._type)
                        found->second = EAssetDependencyType::kBuildAndRuntime;
                }
                metadata._dependencies.clear();
                metadata._dependencies.reserve(normalized.size());
                for (const auto &[dependency_guid, dependency_type] : normalized)
                {
                    metadata._dependencies.emplace_back(dependency_guid, dependency_type);
                    dependent_keys.insert(dependency_guid);
                }
                dependency_updates.push_back({guid, metadata._dependencies});
            }
            for (const auto &guid : record_keys)
            {
                if (const auto previous = _impl->_database._records.find(guid); previous != _impl->_database._records.end())
                    for (const auto &dependency : previous->second._dependencies)
                        dependent_keys.insert(dependency._guid);
            }
            for (const auto &guid : dependent_keys)
                if (const auto previous = _impl->_database._dependents.find(guid); previous != _impl->_database._dependents.end())
                    next_dependents.emplace(guid, previous->second);
            for (const auto &guid : record_keys)
            {
                if (const auto previous = _impl->_database._records.find(guid); previous != _impl->_database._records.end())
                    for (const auto &dependency : previous->second._dependencies)
                        next_dependents[dependency._guid].erase(guid);
            }
            for (const auto &[guid, metadata] : next_records)
                for (const auto &dependency : metadata._dependencies)
                    next_dependents[dependency._guid][guid] = dependency._type;
            std::erase_if(next_dependents, [](const auto &entry) { return entry.second.empty(); });
            if (!incoming.empty())
                next_children.emplace(owner._guid, incoming);
            for (const auto &[alias, canonical] : desired_aliases)
            {
                next_aliases.emplace(alias, canonical);
                next_alias_children[canonical].insert(alias);
            }
            // Node transfer is allocation-free; if Registry cannot install its metadata group, restore the exact original nodes.
            _impl->_is_committing = true;
            replace_nodes(_impl->_database._records, next_records, old_records, record_keys);
            replace_nodes(_impl->_database._edit_states, next_edits, old_edits, record_keys);
            replace_nodes(_impl->_database._uri_to_guid, next_uris, old_uris, uri_keys);
            replace_nodes(_impl->_database._children, next_children, old_children, owner_keys);
            replace_nodes(_impl->_database._aliases, next_aliases, old_aliases, alias_keys);
            replace_nodes(_impl->_database._aliases_by_child, next_alias_children, old_alias_children, child_keys);
            replace_nodes(_impl->_database._dependents, next_dependents, old_dependents, dependent_keys);
            installed = true;
            committed = _impl->_asset_registry.CommitMetadata(identities, dependency_updates, removed);
            if (!committed._success)
            {
                rollback();
                installed = false;
                _impl->_is_committing = false;
                return false;
            }
        }
        catch (...)
        {
            if (installed)
                rollback();
            _impl->_is_committing = false;
            throw;
        }
        for (const auto &guid : removed)
        {
            _impl->_pending_reload_requests.erase(guid);
            _impl->_editor._import_settings.erase(guid);
        }
        _impl->_is_committing = false;
        return true;
    }
















        void AssetSystem::SubmitTaskSync(ResourceTask task)
        {
                if (!_impl->_database.IsOwnerThread())
                {
                    throw std::logic_error("ResourceMgr Catalog task submission requires its owner thread");
                }
                if (_impl->_is_shutting_down)
                        return;
                _impl->_sync_tasks.push([=]()
                                                 { task(); });
        }

        void AssetSystem::SubmitTaskSync(ResourceTask task, std::function<void(bool)> callback)
        {
                if (!_impl->_database.IsOwnerThread())
                {
                    throw std::logic_error("ResourceMgr Catalog task submission requires its owner thread");
                }
                if (_impl->_is_shutting_down)
                        return;
                _impl->_sync_tasks.push([=]()
                                                 { callback(task()); });
        }



    IAssetHandler *AssetSystem::FindAssetHandler(const Type *type) const
    {
        const auto it = _impl->_handlers.find(type);
        return it == _impl->_handlers.end() ? nullptr : it->second.get();
    }

    u64 AssetSystem::AddAssetReloadedListener(AssetReloadedCallback callback)
    {
        RequireOwner();
        if (!callback)
            return 0u;
        const auto id = ++_impl->_next_reload_listener_id;
        _impl->_reload_listeners.emplace(id, std::move(callback));
        return id;
    }

    void AssetSystem::RemoveAssetReloadedListener(u64 id)
    {
        RequireOwner();
        _impl->_reload_listeners.erase(id);
    }



    void AssetSystem::CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &out_stats, u32 max_objects)
    {
        out_stats = CpuAssetPayloadStats{};
        out_stats._available = true;
        out_stats._coverage_note = "Measured CPU-owned payload via ICpuPayloadProvider; per-object coverage describes each subset. "
            "Excludes object/allocator/node overhead, referenced assets, GPU/shared pool backing and driver memory. "
            "Only Registry resident asset snapshots are captured; non-asset defaults are excluded; RuntimeCookedPayloads are counted, not sized. "
            "No disk reads, serialization, compilation or GPU waits are performed.";
        RequireOwner();
        Vector<Ref<Object>> snapshot_objects;
        out_stats._asset_count = _impl->_database.Size();
        for (const auto &record : _impl->_database.Query())
        {
            if (record._sub_asset)
                ++out_stats._sub_asset_count;
        }
        out_stats._runtime_cooked_payload_count = _impl->_storage.CookedPayloadCount();
        for (const auto &entry : _impl->_asset_registry.QueryResident())
        {
            if (auto object = entry._handle.ResolveMutableSnapshot())
                snapshot_objects.push_back(std::move(object));
        }
        // Keep owners alive, then release the database lock before querying their existing synchronization paths.
        std::sort(snapshot_objects.begin(), snapshot_objects.end(), [](const auto &a, const auto &b) { return std::less<Object *>{}(a.get(), b.get()); });
        snapshot_objects.erase(std::unique(snapshot_objects.begin(), snapshot_objects.end(),
            [](const auto &a, const auto &b) { return a.get() == b.get(); }), snapshot_objects.end());
        out_stats._object_count = static_cast<u64>(snapshot_objects.size());
        out_stats._objects_included = max_objects != 0u;
        const u32 object_limit = std::min(max_objects, kMemoryInventoryMaxExportLimit);
        out_stats._objects_truncated = out_stats._objects_included && out_stats._object_count > object_limit;
        if (out_stats._objects_included) out_stats._objects.reserve(std::min<u64>(out_stats._object_count, object_limit));
        HashMap<String, size_t> type_indices;
        auto total = CpuPayloadUsage::Known("Measured provider payload");
        CpuPayloadContext payload_context;
        const auto add_row = [&](ObjectId object_id, const String &identity, const String &name, const String &type, const CpuPayloadUsage &usage)
        {
            auto [index, inserted] = type_indices.try_emplace(type, out_stats._types.size());
            if (inserted) { out_stats._types.emplace_back(); out_stats._types.back()._type = type; }
            auto &type_stats = out_stats._types[index->second];
            ++type_stats._object_count;
            if (usage._available)
            {
                ++type_stats._measured_count;
                ++out_stats._measured_object_count;
                type_stats._used_bytes += usage._used_bytes;
                type_stats._capacity_bytes += usage._capacity_bytes;
                total.AddUsage(usage);
            }
            else
            {
                ++type_stats._unavailable_count;
                ++out_stats._unavailable_object_count;
            }
            if (out_stats._objects_included && out_stats._objects.size() < object_limit)
            {
                CpuAssetPayloadObject row;
                row._object_id = object_id;
                row._identity = identity;
                row._name = name;
                row._type = type;
                row._coverage_note = usage._coverage_note;
                if (usage._available) { row._payload_bytes = usage._used_bytes; row._capacity_bytes = usage._capacity_bytes; }
                else row._unavailable_reason = usage._coverage_note;
                out_stats._objects.push_back(std::move(row));
            }
        };
        for (const auto &obj : snapshot_objects)
        {
            const auto *provider = dynamic_cast<const ICpuPayloadProvider *>(obj.get());
            const auto usage = provider != nullptr ? provider->GetCpuPayloadUsage(payload_context)
                : CpuPayloadUsage::Unavailable("Runtime type does not implement ICpuPayloadProvider");
            const auto *type = obj->GetType();
            add_row(obj->ID(), std::format("object:{}", obj->ID()), obj->Name(), type != nullptr ? type->FullName() : "Unavailable", usage);
        }
        out_stats._total_tracked_cpu_bytes = total._used_bytes;
        out_stats._total_tracked_cpu_capacity_bytes = total._capacity_bytes;
        if (!total._available) { out_stats._available = false; out_stats._unavailable_reason = total._coverage_note; }
        std::sort(out_stats._types.begin(), out_stats._types.end(), [](const auto &a, const auto &b) { return a._type < b._type; });
    }
    bool AssetSystem::ReadDocumentRecord(const String &uri, AssetRecord &record, String &error) const
    {
        RequireOwner();
        AssetDocumentHeader header;
        if (!LoadAssetDocumentHeader(_impl->_storage.ResolvePath(uri), header) ||
            header._format_version != kSerializedAssetDocumentVersion || !IsDocumentGuid(header._guid))
        {
            error = "Invalid asset document header";
            return false;
        }
        record._guid = Guid(header._guid);
        record._uri = uri;
        record._name = header._asset_name;
        record._type = FindAssetType(header._asset_type);
        record._domain = GetAssetPathDomain(uri);
        record._dependencies = header._dependencies;
        for (const auto &dependency : header._dependencies)
            record._dependency_origins.push_back({dependency._guid, {}, dependency._type, "Header.Dependencies"});
        std::ifstream input(_impl->_storage.ResolvePath(uri), std::ios::binary);
        if (input)
        {
            String document((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
            auto references = ExtractAssetDocumentReferences(AssetTypeName(record._type), document);
            if (!references._references.empty())
            {
                Vector<AssetDependencyOrigin> origins;
                origins.reserve(references._references.size());
                for (const auto &reference : references._references)
                {
                    const auto target = reference._guid.IsEmpty() ? _impl->_database.Find(reference._uri) : _impl->_database.Find(reference._guid);
                    const Guid identity = target ? target->_guid : reference._guid;
                    if (identity.IsEmpty() && reference._uri.empty())
                        continue;
                    origins.push_back({identity, reference._uri, reference._dependency_type, reference._origin_field});
                }
                if (!origins.empty())
                    record._dependency_origins = std::move(origins);
            }
        }
        const auto by_guid = _impl->_database.Find(record._guid);
        const auto by_uri = _impl->_database.Find(uri);
        if (record._guid.IsEmpty() || !record._type || !FindAssetHandler(record._type) ||
            (by_guid && (by_guid->_uri != uri || by_guid->_type != record._type || by_guid->_guid != record._guid)) ||
            (by_uri && (by_uri->_guid != record._guid || by_uri->_type != record._type)))
        {
            error = "Document GUID, URI or type conflicts with Catalog";
            return false;
        }
        return true;
    }

    void AssetSystem::RequireOwner() const
    {
        if (!_impl->_database.IsOwnerThread())
            throw std::logic_error("Asset operation requires its owner thread");
    }

    bool AssetSystem::IsTypeCompatible(const Type *requested, const Type *actual)
    {
        for (auto type = actual; type; type = type->BaseType())
        {
            if (type == requested)
                return true;
        }
        return requested == nullptr;
    }

    void AssetSystem::Unregister(const Guid &guid, bool invalidate_pins)
    {
        UnregisterBatch(std::span(&guid, 1u), invalidate_pins);
    }

    void AssetSystem::UnregisterBatch(std::span<const Guid> guids, bool invalidate_pins)
    {
        RequireOwner();
        if (guids.empty())
            return;
        if (_impl->_is_notifying)
        {
            Vector<Guid> deferred(guids.begin(), guids.end());
            _impl->_sync_tasks.push([this, deferred = std::move(deferred), invalidate_pins]() { UnregisterBatch(deferred, invalidate_pins); });
            return;
        }
        Vector<Guid> target_guids;
        Vector<Guid> owner_guids;
        Vector<Guid> registry_guids;
        target_guids.reserve(guids.size());
        owner_guids.reserve(guids.size());
        registry_guids.reserve(guids.size());
        std::set<Guid> seen_targets;
        for (const Guid &guid : guids)
        {
            const auto record = _impl->_database.Find(guid);
            if (!record)
                continue;
            if (record->_guid != guid)
            {
                _impl->_database.RemoveAlias(guid);
                continue;
            }
            if (!seen_targets.insert(record->_guid).second)
                continue;
            const Guid owner_guid = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            if (!invalidate_pins && !_impl->_unmounting_project && !_impl->_is_shutting_down &&
                (_impl->_asset_registry.QueryResidency(_impl->_asset_registry.FindHandle(owner_guid))._pin_count != 0u || _impl->_editor.EditState(owner_guid).IsDirty()))
            {
                LOG_WARNING("ASSET_UNREGISTER_BLOCKED asset={} reason=resident_pins", record->_uri);
                continue;
            }
            target_guids.push_back(record->_guid);
            owner_guids.push_back(owner_guid);
            if (!record->_sub_asset)
            {
                auto children = _impl->_database.Children(record->_guid);
                registry_guids.insert(registry_guids.end(), children.begin(), children.end());
            }
            registry_guids.push_back(record->_guid);
        }
        if (target_guids.empty())
            return;
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Unregister asset"))
        {
            _impl->_sync_tasks.push([this, target_guids = std::move(target_guids), invalidate_pins]()
                             { UnregisterBatch(target_guids, invalidate_pins); });
            return;
        }
        for (const Guid &owner_guid : owner_guids)
        {
            _impl->_loader->Invalidate(owner_guid);
            _impl->_dirty_pins.erase(owner_guid);
            _impl->_unused_since.erase(owner_guid);
        }
        // All group handles become invalid under one read gate. Payload destruction follows Catalog cleanup outside that gate.
        auto retired = _impl->_asset_registry.UnregisterGroup(registry_guids);
        for (const auto &removed : registry_guids)
        {
            _impl->_pending_reload_requests.erase(removed);
            _impl->_editor._import_settings.erase(removed);
            _impl->_editor._deferred_assets.erase(removed);
            _impl->_editor._new_deferred_assets.erase(removed);
            _impl->_editor._deferred_sources.erase(removed);
        }
        for (const Guid &target_guid : target_guids)
            _impl->_database.Unregister(target_guid);
    }

    void AssetSystem::NotifyPublishedGroup(std::span<const AssetPublishedEvent> events)
    {
        CpuDiagnosticScope diagnostic_scope("asset.notify_published");
        PROFILE_BLOCK_CPU("asset.notify_published");
        CpuDiagnosticCollector::Count("asset.published_events", events.size());
        RequireOwner();
        if (events.empty())
            return;
        struct NotificationScope
        {
            bool &_active;
            ~NotificationScope() { _active = false; }
        } scope{_impl->_is_notifying};
        _impl->_is_notifying = true;
        try
        {
            const auto listeners = _impl->_reload_listeners;
            try
            {
                _impl->_asset_registry.NotifyPublishedGroup(events);
            }
            catch (...)
            {
                LOG_ERROR("Asset publication listener failed after committed publication");
            }
            for (const auto &event : events)
            {
                if (event._reason == EAssetUpdateReason::kEvicted)
                    continue; // Registry observers receive eviction; successful-reload consumers keep their exact instance version.
                for (const auto &[id, callback] : listeners)
                {
                    try
                    {
                        callback(event._guid);
                    }
                    catch (...)
                    {
                        LOG_ERROR("Asset reload listener failed after committed publication");
                    }
                }
            }
        }
        catch (...)
        {
            // Notification/bookkeeping failure cannot undo or report failure for an already committed publication.
            try
            {
                LOG_ERROR("Asset notification delivery failed after committed publication");
            }
            catch (...) {}
        }
    }

    AssetOperationResult AssetSystem::CommitCandidate(AssetRecord record, AssetLoadResult candidate, EAssetUpdateReason reason,
                                                       u64 requested_revision, u64 expected_snapshot_revision,
                                                       Vector<AssetPublishedEvent> *deferred_events)
    {
        CpuDiagnosticScope diagnostic_scope("asset.commit_candidate");
        PROFILE_BLOCK_CPU("asset.commit_candidate");
        RequireOwner();
        if (_impl->_is_committing || _impl->_is_notifying || _impl->_is_shutting_down)
            return AssetFailure("reentrant_commit", "Asset mutation must be queued until the current owner operation completes");
        if (!candidate || !IsDocumentGuid(record._guid.ToString()) || record._sub_asset || !record._type ||
            candidate._document_guid != record._guid || FindAssetType(candidate._document_type) != record._type ||
            candidate._object->GetType() != record._type)
            return AssetFailure("asset_candidate_invalid", "Candidate document identity and concrete type must match the owner record");
        const auto previous_owner = _impl->_database.Find(record._guid);
        if (previous_owner && (previous_owner->_guid != record._guid || previous_owner->_uri != record._uri ||
                               previous_owner->_type != record._type || previous_owner->_domain != record._domain || previous_owner->_sub_asset))
            return AssetFailure("asset_identity_conflict", "Publication cannot replace a different registered owner identity");
        const auto handle = _impl->_asset_registry.FindHandle(record._guid);
        const auto owner_state = handle.ReadState();
        if ((requested_revision && requested_revision != owner_state._requested_revision) ||
            (expected_snapshot_revision && expected_snapshot_revision != owner_state._revision))
            return AssetFailure("stale_candidate", "The owner request or published revision has changed");
        const auto version_residency = candidate._residency;
        struct VersionTarget { Ref<Object> _object; Ref<AssetVersionResidency> _residency; Guid _owner; };
        Vector<VersionTarget> residency_targets;
        static_assert(std::is_nothrow_move_assignable_v<Guid>);
        if (version_residency)
        {
            residency_targets.push_back({candidate._object, SpecializeVersionResidency(candidate._object, version_residency), record._guid});
            for (const auto &child : candidate._sub_assets)
                if (child._object)
                    residency_targets.push_back({child._object, SpecializeVersionResidency(child._object, version_residency), record._guid});
        }
        record._name = candidate._name.empty() ? record._name : candidate._name;
        record._source_reference = candidate._source_reference;
        record._dependencies = candidate._dependencies;
        record._dependency_origins = candidate._dependency_origins;
        record._dependency_state = candidate._dependency_state;
        record._dependency_error.clear();
        const auto owner_validation = _impl->_database.Validate(record, previous_owner.has_value());
        if (!owner_validation)
            return AssetFailure(owner_validation._code.c_str(), owner_validation._message);

        // Prepare only this owner group and the external records whose alias dependencies change.
        // Node replacement below performs no allocation; original nodes remain available until Registry accepts the whole group.
        decltype(_impl->_database._records) next_records, old_records;
        decltype(_impl->_database._edit_states) next_edits, old_edits;
        decltype(_impl->_database._uri_to_guid) next_uris, old_uris;
        decltype(_impl->_database._children) next_children, old_children;
        decltype(_impl->_database._aliases) next_aliases, old_aliases;
        decltype(_impl->_database._aliases_by_child) next_alias_children, old_alias_children;
        decltype(_impl->_database._dependents) next_dependents, old_dependents;
        std::set<Guid> record_keys, child_keys, alias_keys, dependent_keys;
        std::set<String> uri_keys{record._uri};
        const std::set<Guid> owner_keys{record._guid};
        decltype(_impl->_editor._import_settings) next_import_settings, old_import_settings;
        Vector<AssetCommitEntry> entries;
        Vector<AssetDependencyUpdate> dependency_updates;
        Vector<Guid> removed;
        std::map<Guid, Guid> desired_aliases;
        std::set<Guid> incoming_children;
        AssetRegistryCommitResult committed;
        AssetOperationResult success{._success = true, ._guid = record._guid};
        bool installed = false;
        auto replace_nodes = [](auto &destination, auto &replacement, auto &backup, const auto &keys)
        {
            for (const auto &key : keys)
            {
                auto old_node = destination.extract(key);
                if (!old_node.empty())
                    backup.insert(std::move(old_node));
                auto new_node = replacement.extract(key);
                if (!new_node.empty())
                    destination.insert(std::move(new_node));
            }
        };
        auto restore_nodes = [](auto &destination, auto &backup, const auto &keys)
        {
            for (const auto &key : keys)
            {
                destination.erase(key);
                auto node = backup.extract(key);
                if (!node.empty())
                    destination.insert(std::move(node));
            }
        };
        auto rollback = [&]()
        {
            restore_nodes(_impl->_database._records, old_records, record_keys);
            restore_nodes(_impl->_database._edit_states, old_edits, record_keys);
            restore_nodes(_impl->_database._uri_to_guid, old_uris, uri_keys);
            restore_nodes(_impl->_database._children, old_children, owner_keys);
            restore_nodes(_impl->_database._aliases, old_aliases, alias_keys);
            restore_nodes(_impl->_database._aliases_by_child, old_alias_children, child_keys);
            restore_nodes(_impl->_database._dependents, old_dependents, dependent_keys);
            if (candidate._import_setting)
                restore_nodes(_impl->_editor._import_settings, old_import_settings, owner_keys);
        };
        try
        {
            const auto previous_children = _impl->_database.Children(record._guid);
            record_keys.insert(record._guid);
            for (const auto &guid : previous_children)
            {
                record_keys.insert(guid);
                child_keys.insert(guid);
                if (const auto aliases = _impl->_database._aliases_by_child.find(guid); aliases != _impl->_database._aliases_by_child.end())
                    alias_keys.insert(aliases->second.begin(), aliases->second.end());
            }
            AssetDatabase validation;
            const auto validated_owner = validation.Register(record);
            if (!validated_owner)
                return AssetFailure(validated_owner._code.c_str(), validated_owner._message);
            next_records.emplace(record._guid, record);
            for (const auto &child : candidate._sub_assets)
            {
                if (!child._object || child._guid.IsEmpty() || child._guid == record._guid ||
                    !incoming_children.insert(child._guid).second)
                    return AssetFailure("asset_child_identity_invalid", "Child candidates require unique identities and concrete objects");
                const bool atlas_child = record._type == SpriteAtlas::StaticType() && child._object->GetType() == Sprite::StaticType();
                const bool mesh_child = IsTypeCompatible(Mesh::StaticType(), record._type) && child._object->GetType() == Material::StaticType();
                if ((!atlas_child && !mesh_child) || (atlas_child && child._local_id != child._guid.ToString()) ||
                    (mesh_child && child._guid != Guid(std::format("{}:EmbeddedMaterial:{}", record._guid.ToString(), child._local_id))))
                    return AssetFailure("asset_child_identity_invalid", "Child type or stable local identity differs from its owner manifest");
                const auto previous = _impl->_database.Find(child._guid);
                if (previous && (previous->_guid != child._guid || !previous->_sub_asset || previous->_sub_asset->_owner_guid != record._guid ||
                    previous->_sub_asset->_local_id != child._local_id || previous->_type != child._object->GetType()))
                    return AssetFailure("asset_child_identity_conflict", "A child GUID already belongs to a different identity");
                AssetRecord metadata;
                metadata._guid = child._guid;
                metadata._name = child._name;
                metadata._type = child._object->GetType();
                metadata._domain = record._domain;
                metadata._sub_asset = SubAssetLocation{record._guid, child._local_id};
                metadata._dependencies = child._dependencies;
                metadata._dependency_state = EAssetDependencyState::kComplete;
                const auto valid = validation.Register(metadata);
                if (!valid)
                    return AssetFailure(valid._code.c_str(), valid._message);
                next_records.emplace(child._guid, std::move(metadata));
                record_keys.insert(child._guid);
                child_keys.insert(child._guid);
                for (const auto &alias : child._aliases)
                {
                    if (alias == child._guid)
                        continue;
                    if (alias.IsEmpty() || alias == record._guid || incoming_children.contains(alias) ||
                        _impl->_database._records.contains(alias) || !desired_aliases.emplace(alias, child._guid).second)
                        return AssetFailure("asset_alias_conflict", "Alias identities must be unique and cannot replace a canonical asset");
                    const auto previous_alias = _impl->_database._aliases.find(alias);
                    if (previous_alias != _impl->_database._aliases.end() && previous_alias->second != child._guid)
                        return AssetFailure("asset_alias_conflict", "An alias already belongs to another canonical child");
                    alias_keys.insert(alias);
                    const auto affected = _impl->_database._dependents.find(alias);
                    if (affected != _impl->_database._dependents.end())
                    {
                        for (const auto &[dependent, dependency_type] : affected->second)
                            record_keys.insert(dependent);
                    }
                }
            }
            for (const auto &[alias, canonical] : desired_aliases)
            {
                if (incoming_children.contains(alias))
                    return AssetFailure("asset_alias_conflict", "An alias cannot also identify a canonical candidate child");
            }
            for (const auto &guid : previous_children)
            {
                if (!incoming_children.contains(guid))
                    removed.push_back(guid);
            }
            for (const auto &guid : record_keys)
            {
                if (!next_records.contains(guid) && guid != record._guid && !child_keys.contains(guid))
                    next_records.emplace(guid, _impl->_database._records.at(guid));
                const auto state = _impl->_database._edit_states.find(guid);
                if (next_records.contains(guid))
                    next_edits.emplace(guid, state == _impl->_database._edit_states.end() ? AssetEditState{} : state->second);
            }
            auto normalize_dependencies = [&](Vector<AssetDependency> &dependencies)
            {
                std::map<Guid, EAssetDependencyType> normalized;
                for (const auto &dependency : dependencies)
                {
                    if (dependency._type != EAssetDependencyType::kRuntime && dependency._type != EAssetDependencyType::kBuild &&
                        dependency._type != EAssetDependencyType::kBuildAndRuntime)
                        return false;
                    if (dependency._guid.IsEmpty())
                        continue;
                    const auto desired = desired_aliases.find(dependency._guid);
                    const Guid guid = desired != desired_aliases.end() ? desired->second :
                        (alias_keys.contains(dependency._guid) ? dependency._guid : _impl->_database.ResolveAlias(dependency._guid));
                    const auto [found, inserted] = normalized.emplace(guid, dependency._type);
                    if (!inserted && found->second != dependency._type)
                        found->second = EAssetDependencyType::kBuildAndRuntime;
                }
                dependencies.clear();
                dependencies.reserve(normalized.size());
                for (const auto &[guid, type] : normalized)
                    dependencies.emplace_back(guid, type);
                return true;
            };
            auto normalize_origins = [&](Vector<AssetDependencyOrigin> &origins)
            {
                for (auto &origin : origins)
                {
                    if (origin._guid.IsEmpty() && !origin._uri.empty())
                    {
                        const auto target = _impl->_database.Find(origin._uri);
                        if (target)
                            origin._guid = target->_guid;
                    }
                    if (origin._guid.IsEmpty())
                        continue;
                    const auto desired = desired_aliases.find(origin._guid);
                    origin._guid = desired != desired_aliases.end() ? desired->second :
                        (alias_keys.contains(origin._guid) ? origin._guid : _impl->_database.ResolveAlias(origin._guid));
                }
            };
            for (auto &[guid, metadata] : next_records)
            {
                if (!normalize_dependencies(metadata._dependencies))
                    return AssetFailure("invalid_dependencies", "Candidate dependency classification is invalid");
                normalize_origins(metadata._dependency_origins);
                for (const auto &dependency : metadata._dependencies)
                    dependent_keys.insert(dependency._guid);
            }
            for (const auto &guid : record_keys)
            {
                const auto previous = _impl->_database._records.find(guid);
                if (previous != _impl->_database._records.end())
                {
                    for (const auto &dependency : previous->second._dependencies)
                        dependent_keys.insert(dependency._guid);
                }
            }
            for (const auto &guid : dependent_keys)
            {
                if (const auto previous = _impl->_database._dependents.find(guid); previous != _impl->_database._dependents.end())
                    next_dependents.emplace(guid, previous->second);
            }
            for (const auto &guid : record_keys)
            {
                if (const auto previous = _impl->_database._records.find(guid); previous != _impl->_database._records.end())
                {
                    for (const auto &dependency : previous->second._dependencies)
                    {
                        auto &reverse = next_dependents[dependency._guid];
                        reverse.erase(guid);
                    }
                }
            }
            for (const auto &[guid, metadata] : next_records)
            {
                for (const auto &dependency : metadata._dependencies)
                    next_dependents[dependency._guid][guid] = dependency._type;
                if (guid != record._guid && !incoming_children.contains(guid))
                    dependency_updates.push_back({guid, metadata._dependencies});
            }
            std::erase_if(next_dependents, [](const auto &entry) { return entry.second.empty(); });
            next_uris.emplace(record._uri, record._guid);
            if (!incoming_children.empty())
                next_children.emplace(record._guid, incoming_children);
            for (const auto &[alias, canonical] : desired_aliases)
            {
                next_aliases.emplace(alias, canonical);
                next_alias_children[canonical].insert(alias);
            }
            entries.reserve(candidate._sub_assets.size() + 1u);
            entries.push_back({record._guid, candidate._object, candidate._artifact_key, handle._slot_generation,
                               requested_revision, next_records.at(record._guid)._dependencies});
            for (const auto &child : candidate._sub_assets)
            {
                const auto child_handle = _impl->_asset_registry.FindHandle(child._guid);
                entries.push_back({child._guid, child._object, {}, child_handle._slot_generation, 0u,
                                   next_records.at(child._guid)._dependencies});
            }
            if (candidate._import_setting)
            {
                const auto &setting = *candidate._import_setting;
                if (const auto *typed = dynamic_cast<const TextureImportSetting *>(&setting))
                    next_import_settings.emplace(record._guid, *typed);
                else if (const auto *typed = dynamic_cast<const MeshImportSetting *>(&setting))
                    next_import_settings.emplace(record._guid, *typed);
                else if (const auto *typed = dynamic_cast<const ShaderImportSetting *>(&setting))
                    next_import_settings.emplace(record._guid, *typed);
                else
                    next_import_settings.emplace(record._guid, setting);
                _impl->_editor._import_settings.reserve(_impl->_editor._import_settings.size() + 1u);
                old_import_settings.reserve(1u);
            }
            // All allocations, semantic validation and rollback storage are ready before any Catalog node changes.
            _impl->_is_committing = true;
            replace_nodes(_impl->_database._records, next_records, old_records, record_keys);
            replace_nodes(_impl->_database._edit_states, next_edits, old_edits, record_keys);
            replace_nodes(_impl->_database._uri_to_guid, next_uris, old_uris, uri_keys);
            replace_nodes(_impl->_database._children, next_children, old_children, owner_keys);
            replace_nodes(_impl->_database._aliases, next_aliases, old_aliases, alias_keys);
            replace_nodes(_impl->_database._aliases_by_child, next_alias_children, old_alias_children, child_keys);
            replace_nodes(_impl->_database._dependents, next_dependents, old_dependents, dependent_keys);
            if (candidate._import_setting)
                replace_nodes(_impl->_editor._import_settings, next_import_settings, old_import_settings, owner_keys);
            installed = true;
            committed = _impl->_asset_registry.CommitGroup(record._guid, std::move(entries), removed, reason, dependency_updates);
            if (!committed._success)
            {
                rollback();
                installed = false;
                _impl->_is_committing = false;
                return AssetFailure(committed._code.c_str(), committed._message);
            }
        }
        catch (const std::exception &error)
        {
            if (installed)
                rollback();
            _impl->_is_committing = false;
            return AssetFailure("asset_commit_failed", error.what());
        }
        catch (...)
        {
            if (installed)
                rollback();
            _impl->_is_committing = false;
            throw;
        }
        _impl->_is_committing = false;
        for (auto &target : residency_targets)
        {
            target._object->_asset_residency = std::move(target._residency);
            target._object->_asset_version_owner = std::move(target._owner);
        }
        TrackRetired(committed._retired);
        if (deferred_events)
            *deferred_events = std::move(committed._events);
        else
            NotifyPublishedGroup(committed._events);
        return success;
    }

    bool AssetSystem::HasResidencyPath(const Guid &from, const Guid &to) const
    {
        std::set<Guid> visited;
        std::function<bool(const Guid &)> visit = [&](const Guid &node)
        {
            if (node == to)
                return true;
            if (!visited.insert(node).second)
                return false;
            const auto current = _impl->_asset_registry.FindHandle(node).ResolveMutableSnapshot();
            if (!current)
                return false;
            if (current->_asset_residency)
                for (const auto &next : current->_asset_residency->_owners)
                    if (visit(next))
                        return true;
            if (const auto material = std::dynamic_pointer_cast<Material>(current))
            {
                const auto bound_reaches = [&](const Guid &guid)
                {
                    const auto record = _impl->_database.Find(guid);
                    return record && visit(record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid);
                };
                if (bound_reaches(material->ShaderGuid()))
                    return true;
                for (const auto &[name, guid] : material->TextureGuids())
                    if (bound_reaches(guid))
                        return true;
            }
            return false;
        };
        return visit(from);
    }

    void AssetSystem::ValidateResidencyBinding(const Object &consumer, const Guid &dependency, const Object *exact) const
    {
        RequireOwner();
        const auto record = dependency.IsEmpty() ? std::optional<AssetRecord>{} : _impl->_database.Find(dependency);
        if (!record && !exact)
            return;
        if (record)
        {
            const Guid owner = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            if (!consumer._asset_version_owner.IsEmpty() && HasResidencyPath(owner, consumer._asset_version_owner))
                throw std::logic_error("Required residency binding would create an owner-group cycle");
        }
        // Inspect the actual supplied version, including a retired snapshot that has no current ObjectId mapping.
        // Active dependency pins identify group demand; inactive old-mount controls do not claim the new mount.
        std::set<ObjectId> visited;
        std::function<bool(const Object *)> reaches_consumer = [&](const Object *object)
        {
            if (!object)
                return false;
            if (object == &consumer)
                return true;
            if (!visited.insert(object->ID()).second)
                return false;
            if (object->_asset_residency)
            {
                const auto &residency = *object->_asset_residency;
                for (size_t index = 0u; index < residency._owners.size(); ++index)
                    if (!consumer._asset_version_owner.IsEmpty() && residency._owners[index] == consumer._asset_version_owner &&
                        index < residency._pins.size() && residency._pins[index].IsActive())
                        return true;
                for (const auto &snapshot : residency._snapshots)
                    if (reaches_consumer(snapshot.get()))
                        return true;
            }
            if (const auto *material = dynamic_cast<const Material *>(object))
            {
                const auto active_group_reaches = [&](const Object *bound, const AssetResidencyPin &pin)
                {
                    return bound && pin.IsActive() && !consumer._asset_version_owner.IsEmpty() &&
                           bound->_asset_version_owner == consumer._asset_version_owner;
                };
                if (active_group_reaches(material->_shader_ref.get(), material->_shader_pin) || reaches_consumer(material->_shader_ref.get()))
                    return true;
                for (const auto &[property, texture] : material->BoundTextures())
                {
                    const auto pin = material->_texture_pins.find(property);
                    if ((pin != material->_texture_pins.end() && active_group_reaches(texture.get(), pin->second)) || reaches_consumer(texture.get()))
                        return true;
                }
            }
            return false;
        };
        const auto current = record && !exact ? _impl->_asset_registry.FindHandle(record->_guid).ResolveMutableSnapshot() : Ref<Object>{};
        if (reaches_consumer(exact ? exact : current.get()))
            throw std::logic_error("Required residency binding would create an exact-version or active group cycle");
    }

    AssetResidencyPin AssetSystem::PinAsset(const Guid &guid, EAssetPinReason reason)
    {
        RequireOwner();
        if (_impl->_is_shutting_down)
            return {};
        const auto record = _impl->_database.Find(guid);
        if (!record)
            return {};
        const Guid owner = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
        _impl->_unused_since.erase(owner);
        return _impl->_asset_registry.AcquirePin(_impl->_asset_registry.FindHandle(owner), reason);
    }

    AssetReferenceBinding AssetSystem::BindAssetReference(const Guid &guid, EAssetPinReason reason)
    {
        RequireOwner();
        const auto record = _impl->_database.Find(guid);
        if (!record || _impl->_is_shutting_down)
            return {};
        return {record->_guid, _impl->_asset_registry.FindHandle(record->_guid), PinAsset(record->_guid, reason)};
    }

    Ref<AssetVersionResidency> AssetSystem::SpecializeVersionResidency(const Ref<Object> &object, const Ref<AssetVersionResidency> &residency)
    {
        const auto material = std::dynamic_pointer_cast<Material>(object);
        if (!material || !residency)
            return residency;
        // Material's actual binding fields own exact snapshots and per-binding pins, including later owner rebinding.
        // Keep only non-binding Required edges here so an obsolete bound Texture is not retained until Material destruction.
        std::set<Guid> bound_owners;
        const auto add_owner = [&](const Guid &guid)
        {
            const auto record = _impl->_database.Find(guid);
            if (record)
                bound_owners.insert(record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid);
        };
        add_owner(material->ShaderGuid());
        for (const auto &[name, guid] : material->TextureGuids())
            add_owner(guid);
        auto specialized = std::make_shared<AssetVersionResidency>();
        for (size_t index = 0u; index < residency->_owners.size(); ++index)
            if (!bound_owners.contains(residency->_owners[index]))
            {
                specialized->_owners.push_back(residency->_owners[index]);
                specialized->_pins.push_back(residency->_pins[index]);
            }
        for (size_t index = 0u; index < residency->_snapshots.size(); ++index)
            if (index >= residency->_snapshot_owners.size() || !bound_owners.contains(residency->_snapshot_owners[index]))
            {
                specialized->_snapshots.push_back(residency->_snapshots[index]);
                specialized->_snapshot_owners.push_back(index < residency->_snapshot_owners.size() ? residency->_snapshot_owners[index] : Guid::EmptyGuid());
            }
        return specialized;
    }

    void AssetSystem::InstallVersionResidency(const AssetLoadResult &candidate)
    {
        if (candidate._object && candidate._residency)
        {
            candidate._object->_asset_residency = candidate._residency;
            for (const auto &child : candidate._sub_assets)
                if (child._object)
                    child._object->_asset_residency = candidate._residency;
        }
    }

    void AssetSystem::RefreshDirtyResidency(const Guid &guid) noexcept
    {
        // Authoring transactions also install edit state directly; do not rely solely on Catalog's public mutation revision.
        _impl->_observed_catalog_revision = UINT64_MAX;
        try
        {
            const auto *record = _impl->_database.FindRecord(guid);
            if (!record)
                return;
            const Guid owner = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            if (!_impl->_is_shutting_down && _impl->_editor.EditState(owner).IsDirty() && _impl->_asset_registry.FindHandle(owner).Resolve())
            {
                if (!_impl->_dirty_pins.contains(owner))
                    _impl->_dirty_pins.emplace(owner, PinAsset(owner, EAssetPinReason::kEditorDirty));
            }
            else
                _impl->_dirty_pins.erase(owner);
        }
        catch (...)
        {
            ++_impl->_dirty_pin_failures; // Catalog IsDirty remains an unconditional eviction/reload/unregister safety guard.
        }
    }

    Ref<AssetVersionResidency> AssetSystem::PrepareVersionResidency(const Guid &owner, StringView type_name, StringView document, String &error)
    {
        const auto extracted = ExtractAssetDocumentReferences(type_name, document);
        return PrepareVersionResidency(owner, type_name, extracted, error);
    }

    Ref<AssetVersionResidency> AssetSystem::PrepareVersionResidency(const Guid &owner, StringView type_name,
                                                                    const AssetReferenceExtraction &extracted, String &error)
    {
        if (!extracted._errors.empty())
        {
            error = extracted._errors.front();
            return {};
        }
        auto residency = std::make_shared<AssetVersionResidency>();
        if (FindAssetType(type_name) == SceneAssetDocument::StaticType())
        {
            return residency; // Scene documents do not pin the assets of every possible instance.
        }
        std::set<Guid> seen, targets;
        for (const auto &reference : extracted._references)
        {
            if (reference._kind != EAssetReferenceKind::kRuntimeRequired || reference._guid.IsEmpty())
                continue;
            const auto record = _impl->_database.Find(reference._guid);
            if (!record)
                continue; // Preserve existing authored unresolved/fallback semantics; no new implicit load.
            const Guid dependency_owner = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            if (dependency_owner == owner || !targets.insert(record->_guid).second)
                continue;
            auto snapshot = _impl->_asset_registry.FindHandle(record->_guid).ResolveMutableSnapshot();
            if (!snapshot)
                continue;
            // Validate new dynamic Required edges using actual version demand, never build/OnDemand metadata edges.
            if (HasResidencyPath(dependency_owner, owner))
            {
                error = "Required residency cycle at " + reference._origin_field;
                return {};
            }
            if (seen.insert(dependency_owner).second)
            {
                residency->_owners.push_back(dependency_owner);
                residency->_pins.push_back(PinAsset(dependency_owner, EAssetPinReason::kDependency));
            }
            residency->_snapshots.push_back(std::move(snapshot));
            residency->_snapshot_owners.push_back(dependency_owner);
        }
        return residency;
    }

    void AssetSystem::SetResidencyBudget(AssetResidencyBudget budget)
    {
        RequireOwner();
        if (!std::isfinite(budget._grace_seconds) || budget._grace_seconds < 0.0)
            throw std::invalid_argument("Residency grace must be finite and nonnegative");
        _impl->_residency_budget = budget;
        _impl->_observed_catalog_revision = UINT64_MAX;
    }

    namespace
    {
        struct ResidencyBytes { u64 _cpu = 0u, _gpu = 0u, _unknown = 0u; bool _gpu_coverage_known = false; };
        ResidencyBytes MeasureResidency(const Ref<Object> &object, CpuPayloadContext &cpu_context, std::set<const GpuResource *> &gpu_seen)
        {
            ResidencyBytes bytes;
            if (const auto *provider = dynamic_cast<const ICpuPayloadProvider *>(object.get()))
            {
                const auto usage = provider->GetCpuPayloadUsage(cpu_context);
                if (usage._available)
                    bytes._cpu = usage._capacity_bytes;
                else
                    ++bytes._unknown;
            }
            else
                ++bytes._unknown;
            const auto add_gpu = [&](const GpuResource *resource)
            {
                if (resource && gpu_seen.insert(resource).second)
                    bytes._gpu += resource->GetSize();
            };
            add_gpu(dynamic_cast<const GpuResource *>(object.get()));
            if (const auto mesh = std::dynamic_pointer_cast<Mesh>(object))
            {
                bytes._gpu_coverage_known = true;
                add_gpu(mesh->GetVertexBuffer().get());
                for (u16 index = 0u; index < mesh->SubmeshCount(); ++index)
                    add_gpu(mesh->GetIndexBuffer(index).get());
            }
            else
                bytes._gpu_coverage_known = dynamic_cast<const GpuResource *>(object.get()) != nullptr;
            return bytes;
        }
    }

    void AssetSystem::TrackRetired(std::span<const Ref<Object>> objects) noexcept
    {
        try
        {
            for (const auto &object : objects)
                if (object && std::none_of(_impl->_retired_versions.begin(), _impl->_retired_versions.end(), [&](const auto &weak) { return weak.lock() == object; }))
                    _impl->_retired_versions.emplace_back(object);
        }
        catch (...)
        {
            ++_impl->_retirement_tracking_failures; // Diagnostics cannot turn an already committed publication/eviction into failure.
        }
    }

    AssetResidencyDiagnostics AssetSystem::ResidencyDiagnostics() const
    {
        RequireOwner();
        // Read-only Main payload/accounting snapshot: strong resident snapshots and backend telemetry locks protect their owners.
        // It neither revokes assets nor mutates native state, so it must not serialize an unrelated rendering frame.
        AssetResidencyDiagnostics diagnostics;
        diagnostics._evicted_groups = _impl->_evicted_groups;
        diagnostics._trim_scan_count = _impl->_trim_scan_count;
        diagnostics._retirement_tracking_failures = _impl->_retirement_tracking_failures;
        diagnostics._dirty_pin_failures = _impl->_dirty_pin_failures;
        CpuPayloadContext cpu_context;
        std::set<const GpuResource *> gpu_seen;
        std::set<ObjectId> objects;
        std::set<Guid> resident_owners;
        for (const auto &entry : _impl->_asset_registry.QueryResident())
        {
            const auto record = _impl->_database.Find(entry._guid);
            if (!record)
                continue;
            const Guid owner = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            const auto pin = _impl->_asset_registry.QueryResidency(_impl->_asset_registry.FindHandle(owner));
            const auto state = _impl->_asset_registry.FindHandle(owner).ReadState()._state;
            const bool blocked = pin._pin_count != 0u || state != EAssetLoadState::kReady || _impl->_editor.EditState(owner).IsDirty();
            if (resident_owners.insert(owner).second)
            {
                diagnostics._pin_count += pin._pin_count;
                if (pin._pin_count)
                    ++diagnostics._pinned_groups;
                if (!blocked)
                    ++diagnostics._evictable_groups;
            }
            auto object = entry._handle.ResolveMutableSnapshot();
            if (!object || !objects.insert(object->ID()).second)
                continue;
            const auto bytes = MeasureResidency(object, cpu_context, gpu_seen);
            diagnostics._cpu_payload_bytes += bytes._cpu;
            diagnostics._gpu_payload_bytes += bytes._gpu;
            diagnostics._unknown_cpu_payloads += bytes._unknown;
            if (blocked)
            {
                diagnostics._blocked_cpu_payload_bytes += bytes._cpu;
                diagnostics._blocked_gpu_payload_bytes += bytes._gpu;
            }
        }
        diagnostics._resident_groups = resident_owners.size();
        // These weak entries describe escaped concrete Objects, not GPU native fence-pending owners or physical residency.
        for (const auto &weak : _impl->_retired_versions)
            if (const auto object = weak.lock(); object && objects.insert(object->ID()).second)
            {
                const auto bytes = MeasureResidency(object, cpu_context, gpu_seen);
                diagnostics._retired_cpu_payload_bytes += bytes._cpu;
                diagnostics._retired_gpu_payload_bytes += bytes._gpu;
            }
        if (g_pGfxContext != nullptr)
        {
            const auto native = g_pGfxContext->QueryGpuMemorySnapshot(false);
            diagnostics._rhi_telemetry_available = native._available;
            for (const auto &memory_class : native._classes)
            {
                diagnostics._rhi_native_live_bytes += memory_class._live_bytes + memory_class._dedicated_bytes;
                diagnostics._rhi_native_retiring_bytes += memory_class._retiring_bytes;
            }
            const auto pending = GpuResourceRegistry::Get().GetPendingStats();
            diagnostics._rhi_pending_retire_count = pending._pending_retire_count;
            GpuResourceInventorySummary inventory;
            GpuResourceRegistry::Get().CaptureQuickSummary(inventory);
            diagnostics._rhi_retiring_resource_count = inventory._retiring_count;
        }
        return diagnostics;
    }

    AssetDiagnosticSnapshot AssetSystem::GetAssetDiagnostics(bool include_payload) const
    {
        RequireOwner();
        // Like ResidencyDiagnostics, this reads owner metadata and retained Object versions; published shader payloads use their own locks/atomics.
        // Logical payload accounting does not revoke Current, mutate native resources or prove physical GPU residency, so it adds no render drain.
        AssetDiagnosticSnapshot snapshot;
        auto &stats = snapshot._stats;
        const auto records = _impl->_database.Query();
        stats._registered_count = records.size();
        stats._retirement_tracking_failures = _impl->_retirement_tracking_failures;
        std::map<Guid, size_t> row_indices;
        snapshot._assets.reserve(records.size());
        for (const auto &record : records)
        {
            AssetDiagnosticEntry entry;
            entry._guid = record._guid;
            entry._owner_guid = record._sub_asset ? record._sub_asset->_owner_guid : record._guid;
            entry._uri = record._uri;
            entry._name = record._name;
            entry._type = record._type ? record._type->FullName() : String{};
            entry._domain = record._domain;
            const auto state = _impl->_asset_registry.FindHandle(record._guid).ReadState();
            entry._state = state._state;
            entry._revision = state._revision;
            entry._requested_revision = state._requested_revision;
            entry._last_error = state._last_error;
            const Guid owner_guid = entry._owner_guid;
            const auto owner_handle = _impl->_asset_registry.FindHandle(owner_guid);
            const auto metrics = _impl->_asset_registry.GetLoadMetrics(owner_handle);
            entry._last_load_reason = metrics._last_load_reason;
            entry._last_load_duration_ms = metrics._last_load_duration_ms;
            entry._artifact_hit_count = metrics._artifact_hit_count;
            entry._artifact_miss_count = metrics._artifact_miss_count;
            entry._residency = _impl->_asset_registry.QueryResidency(owner_handle);
            const auto owner_state = owner_handle.ReadState()._state;
            const auto edit_state = _impl->_database.GetEditState(owner_guid);
            if (entry._residency._pin_count != 0u)
                entry._eviction_block_reason = "Asset owner has active residency pins";
            else if (owner_state != EAssetLoadState::kReady)
                entry._eviction_block_reason = "Asset owner is not ready";
            else if (edit_state && edit_state->IsDirty())
                entry._eviction_block_reason = "Asset owner has unsaved edits";
            else
            {
                entry._eviction_block_reason = "Asset is not resident";
            }
            row_indices.emplace(record._guid, snapshot._assets.size());
            snapshot._assets.push_back(std::move(entry));
            if (state._state == EAssetLoadState::kFailed || state._last_update_failed)
                ++stats._failed_count;
        }

        const auto load_diagnostics = _impl->_loader->Diagnostics();
        stats._in_flight_count = load_diagnostics._in_flight_count;
        CpuPayloadContext cpu_context;
        stats._payload_measurement_available = include_payload;
        stats._gpu_payload_available = include_payload;
        std::set<const GpuResource *> gpu_seen;
        std::set<ObjectId> object_seen;
        std::set<Guid> resident_owners;
        for (const auto &resident : _impl->_asset_registry.QueryResident())
        {
            const auto found_row = row_indices.find(resident._guid);
            const auto record = _impl->_database.Find(resident._guid);
            if (found_row == row_indices.end() || !record)
                continue;
            auto &entry = snapshot._assets[found_row->second];
            entry._resident = true;
            const Guid owner_guid = record->_sub_asset ? record->_sub_asset->_owner_guid : record->_guid;
            const auto owner_handle = _impl->_asset_registry.FindHandle(owner_guid);
            const auto owner_state = owner_handle.ReadState()._state;
            const auto edit_state = _impl->_database.GetEditState(owner_guid);
            entry._evictable = entry._residency._pin_count == 0u && owner_state == EAssetLoadState::kReady && (!edit_state || !edit_state->IsDirty());
            if (entry._evictable)
                entry._eviction_block_reason.clear();
            else if (entry._residency._pin_count != 0u)
                entry._eviction_block_reason = "Asset owner has active residency pins";
            else if (owner_state != EAssetLoadState::kReady)
                entry._eviction_block_reason = "Asset owner is not ready";
            else
                entry._eviction_block_reason = "Asset owner has unsaved edits";

            if (resident_owners.insert(owner_guid).second)
            {
                ++stats._resident_count;
                if (entry._evictable)
                    ++stats._evictable_count;
            }
            if (!include_payload)
                continue;
            auto object = resident._handle.ResolveMutableSnapshot();
            if (!object || !object_seen.insert(object->ID()).second)
                continue;

            const auto bytes = MeasureResidency(object, cpu_context, gpu_seen);
            if (bytes._unknown)
                stats._untracked_cpu_payload_count += bytes._unknown;
            else
            {
                stats._cpu_live_payload_bytes += bytes._cpu;
                entry._cpu_payload_bytes = bytes._cpu;
            }
            if (bytes._gpu_coverage_known)
            {
                stats._gpu_live_payload_bytes += bytes._gpu;
                entry._gpu_payload_bytes = bytes._gpu;
            }
            else
                ++stats._untracked_gpu_payload_count;
            if (entry._evictable)
                stats._evictable_payload_bytes += (bytes._gpu_coverage_known ? bytes._gpu : 0u) + (bytes._unknown ? 0u : bytes._cpu);
        }

        if (include_payload)
        {
            for (const auto &weak : _impl->_retired_versions)
                if (const auto object = weak.lock(); object && object_seen.insert(object->ID()).second)
                {
                    const auto bytes = MeasureResidency(object, cpu_context, gpu_seen);
                    stats._retired_cpu_payload_bytes += bytes._cpu;
                    stats._untracked_cpu_payload_count += bytes._unknown;
                    if (bytes._gpu_coverage_known)
                        stats._retired_gpu_payload_bytes += bytes._gpu;
                    else
                        ++stats._untracked_gpu_payload_count;
                }
            stats._gpu_payload_complete = stats._untracked_gpu_payload_count == 0u;
            if (g_pGfxContext != nullptr)
            {
                const auto native = g_pGfxContext->QueryGpuMemorySnapshot(false);
                for (const auto &memory_class : native._classes)
                    stats._pending_retire_bytes += memory_class._retiring_bytes;
                const auto pending = GpuResourceRegistry::Get().GetPendingStats();
                stats._pending_retire_count = pending._pending_retire_count;
                stats._pending_retire_available = native._available;
            }
        }
        return snapshot;
    }

    u64 AssetSystem::BeginResidencyObservationBatch()
    {
        RequireOwner();
        if (_impl->_is_shutting_down || _impl->_unmounting_project || _impl->_next_residency_batch_token == UINT64_MAX)
            return 0u;
        const u64 token = ++_impl->_next_residency_batch_token;
        _impl->_residency_batch_tokens.insert(token);
        // Demand can change while observation is deferred. Start new grace intervals at the next observation.
        if (_impl->_residency_batch_tokens.size() == 1u)
        {
            _impl->_unused_since.clear();
            _impl->_earliest_unused_observation = std::chrono::steady_clock::time_point::max();
        }
        return token;
    }

    void AssetSystem::EndResidencyObservationBatch(u64 token)
    {
        RequireOwner();
        if (token == 0u || _impl->_residency_batch_tokens.erase(token) == 0u)
            return;
        if (_impl->_residency_batch_tokens.empty())
        {
            // A forced or budget scan may have started grace timers during the batch. Demand could have changed since then.
            _impl->_unused_since.clear();
            _impl->_earliest_unused_observation = std::chrono::steady_clock::time_point::max();
            _impl->_residency_batch_scan_pending = true;
        }
        // The next Tick performs observation outside publication and notification callbacks.
    }

    u64 AssetSystem::EvictUnused() { return TrimResidency(true); }

    u64 AssetSystem::TrimResidency(bool force)
    {
        CpuDiagnosticScope diagnostic_scope("asset.trim_residency");
        PROFILE_BLOCK_CPU("asset.trim_residency");
        RequireOwner();
        if (_impl->_is_shutting_down)
            return 0u;
        if (_impl->_is_notifying || _impl->_is_committing || _impl->_is_trimming)
            throw std::logic_error("Asset trim requires a nonreentrant owner stable point");
        struct TrimScope { bool &_active; ~TrimScope() { _active = false; } } trim_scope{_impl->_is_trimming};
        _impl->_is_trimming = true;
        const auto now = std::chrono::steady_clock::now();
        const u64 residency_epoch = _impl->_asset_registry.ResidencyEpoch();
        const u64 catalog_revision = _impl->_database.Revision();
        const bool budget_enabled = _impl->_residency_budget._cpu_payload_budget_bytes != 0u || _impl->_residency_budget._gpu_payload_budget_bytes != 0u;
        if (!force && !budget_enabled && !_impl->_residency_batch_tokens.empty())
        {
            _impl->_residency_batch_scan_pending = true;
            CpuDiagnosticCollector::Count("asset.trim_observation_deferred");
            return 0u;
        }
        const bool deadline_due = _impl->_earliest_unused_observation != std::chrono::steady_clock::time_point::max() &&
            std::chrono::duration<f64>(now - _impl->_earliest_unused_observation).count() >= _impl->_residency_budget._grace_seconds;
        // With mutable payload budgets enabled retain the existing per-tick pressure measurement/eviction behavior.
        if (!force && !budget_enabled && !_impl->_residency_batch_scan_pending && residency_epoch == _impl->_observed_residency_epoch && catalog_revision == _impl->_observed_catalog_revision && !deadline_due)
        {
            std::erase_if(_impl->_retired_versions, [](const auto &weak) { return weak.expired(); });
            return 0u;
        }
        ++_impl->_trim_scan_count;
        _impl->_residency_batch_scan_pending = false;
        CpuDiagnosticCollector::Count("asset.trim_scans");
        const u64 dirty_pin_failures_before = _impl->_dirty_pin_failures;
        struct Candidate { Guid _owner; std::chrono::steady_clock::time_point _unused; };
        Vector<Candidate> candidates;
        {
            CpuDiagnosticScope observation_scope("asset.trim_observe");
            for (const auto &entry : _impl->_asset_registry.QueryResident())
            {
                CpuDiagnosticCollector::Count("asset.trim_records_scanned");
                const auto *record = _impl->_database.FindRecord(entry._guid);
                if (!record || record->_sub_asset)
                    continue;
                RefreshDirtyResidency(record->_guid);
                if (entry._state != EAssetLoadState::kReady ||
                    _impl->_asset_registry.QueryResidency(entry._handle)._pin_count || _impl->_editor.EditState(record->_guid).IsDirty())
                {
                    _impl->_unused_since.erase(record->_guid);
                    continue;
                }
                const auto [unused, inserted] = _impl->_unused_since.try_emplace(record->_guid, now);
                candidates.push_back({record->_guid, unused->second});
            }
            std::sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b)
            { return a._unused != b._unused ? a._unused < b._unused : a._owner < b._owner; });
        }
        // Store the epochs from before observation: pin changes during the scan must remain visible on the next tick.
        _impl->_observed_residency_epoch = residency_epoch;
        _impl->_observed_catalog_revision = _impl->_dirty_pin_failures == dirty_pin_failures_before ? catalog_revision : UINT64_MAX;
        _impl->_earliest_unused_observation = candidates.empty() ? std::chrono::steady_clock::time_point::max() : candidates.front()._unused;
        const bool grace_due = std::any_of(candidates.begin(), candidates.end(), [&](const auto &candidate)
        { return std::chrono::duration<f64>(now - candidate._unused).count() >= _impl->_residency_budget._grace_seconds; });
        if (candidates.empty() || (!force && !budget_enabled && !grace_due))
        {
            std::erase_if(_impl->_retired_versions, [](const auto &weak) { return weak.expired(); });
            return 0u;
        }
        AssetResidencyDiagnostics totals;
        const auto measure_pressure = [&]()
        {
            if (_impl->_residency_budget._cpu_payload_budget_bytes || _impl->_residency_budget._gpu_payload_budget_bytes)
            {
                CpuDiagnosticScope pressure_scope("asset.trim_measure_pressure");
                CpuDiagnosticCollector::Count("asset.trim_pressure_measurements");
                totals = ResidencyDiagnostics();
            }
        };
        measure_pressure();
        const auto pressure = [&]()
        {
            return (_impl->_residency_budget._cpu_payload_budget_bytes && totals._cpu_payload_bytes > _impl->_residency_budget._cpu_payload_budget_bytes) ||
                   (_impl->_residency_budget._gpu_payload_budget_bytes && totals._gpu_payload_bytes > _impl->_residency_budget._gpu_payload_budget_bytes);
        };
        if (!force && !grace_due && !pressure())
        {
            std::erase_if(_impl->_retired_versions, [](const auto &weak) { return weak.expired(); });
            return 0u;
        }
        // Only a real eviction candidate requires a destructive boundary; an enabled but unpressured budget adds no CPU join.
        if (Render::g_pGfxContext != nullptr && !Render::g_pGfxContext->TryWaitForDestructiveRenderBoundary("Trim asset residency"))
        {
            if (force)
                _impl->_sync_tasks.push([this] { TrimResidency(true); });
            return 0u;
        }
        u64 evicted = 0u;
        for (const auto &candidate : candidates)
        {
            if (_impl->_editor.EditState(candidate._owner).IsDirty())
                continue;
            const f64 seconds = std::chrono::duration<f64>(now - candidate._unused).count();
            if (!force && !pressure())
            {
                const auto unused = _impl->_unused_since.find(candidate._owner);
                if (unused == _impl->_unused_since.end() || unused->second != candidate._unused || seconds < _impl->_residency_budget._grace_seconds)
                    continue; // A prior group's eviction observer may have acquired/released this group and cancelled its old timer.
            }
            auto group = _impl->_database.Children(candidate._owner);
            group.push_back(candidate._owner);
            auto result = _impl->_asset_registry.EvictGroup(group);
            if (!result._success)
                continue;
            TrackRetired(result._retired);
            _impl->_unused_since.erase(candidate._owner);
            ++_impl->_evicted_groups;
            CpuDiagnosticCollector::Count("asset.trim_evicted_groups");
            ++evicted;
            NotifyPublishedGroup(result._events);
            result._retired.clear(); // Never destroy Objects under Registry gate; cascading dependencies wait for next owner tick.
            measure_pressure();
        }
        std::erase_if(_impl->_retired_versions, [](const auto &weak) { return weak.expired(); });
        return evicted;
    }
}// namespace Ailu
