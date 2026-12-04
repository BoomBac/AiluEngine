#include "Src/Assets/AssetDocumentHelpers.h"
#include "Framework/Common/ResourceMgr.h"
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
#include "Assets/AssetDocument.h"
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
#include <cctype>
#include <cwctype>
#include <unordered_set>
#include <fstream>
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
		ResourceMgr *g_pResourceMgr = nullptr;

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

        void PopulateCreatedAssetMetadata(Asset &asset, const Ref<Object> &object)
        {
            asset._p_obj = object;
            asset.CandidateRecord()._type = object->GetType();
            asset.Name(PathUtils::GetFileName(asset.Record()._uri));
            asset._addi_info.clear();
            asset.CandidateRecord()._source_reference.clear();
            asset.CandidateRecord()._dependencies.clear();
            if (asset.CandidateRecord()._type == Mesh::StaticType() || asset.CandidateRecord()._type == SkeletonMesh::StaticType())
                asset._addi_info = std::format("_{}", object->Name());
            if (asset.CandidateRecord()._type == Shader::StaticType())
            {
                const auto [vs, ps] = static_cast<Shader *>(object.get())->GetShaderEntry();
                asset._addi_info = std::format("_{}_{}", vs, ps);
            }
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

		String SanitizeAssetFileName(const String &file_name)
		{
			String sanitized;
			sanitized.reserve(file_name.size());
			for (const unsigned char character: file_name)
			{
				if (character < ' ' || kWindowsInvalidFileNameChars.find(character) != StringView::npos)
					sanitized.push_back('_');
				else
					sanitized.push_back(character);
			}
			while (!sanitized.empty() && (sanitized.back() == ' ' || sanitized.back() == '.'))
				sanitized.pop_back();
			return sanitized.empty() ? "Asset" : sanitized;
		}

		String GetEmbeddedMaterialKey(const Mesh::ImportedMaterialInfo &material)
		{
			return Render::GetImportedMaterialLocalId(material);
		}

		std::optional<EMeshLoader> ResolveMeshLoader(const Path &path)
		{
			const String ext = StringUtils::ToLower(PathUtils::ToUtf8(path.extension()));
			if (ext == ".fbx")
				return EMeshLoader::kFbx;
			if (ext == ".gltf")
				return EMeshLoader::kGltf;
			return std::nullopt;
		}

		void CopyGltfDependencies(const Path &source_gltf_path, const fs::path &copied_gltf_path)
		{
			for (const auto &uri: GltfParser::CollectExternalDependencyUris(source_gltf_path))
			{
				const fs::path source_path = fs::path(source_gltf_path).parent_path() / PathUtils::FromUtf8(uri);
                const fs::path destination_path =
                        (copied_gltf_path.parent_path() / PathUtils::FromUtf8(uri)).lexically_normal();
                if (!destination_path.parent_path().empty())
					FileManager::CreateDirectory(destination_path.parent_path());
				FileManager::CopyFile(source_path, destination_path);
			}
		}

		bool TryLoadAssetDocumentHeader(const Path &sys_path, AssetDocumentHeader &header)
		{
			return LoadAssetDocumentHeader(sys_path, header);
		}

		String FormatLogicalPath(String path)
		{
			for (auto &ch: path)
			{
				if (ch == '\\')
					ch = '/';
			}
			return path;
		}

		String NormalizeLogicalDirectoryPath(const String &path)
		{
			String normalized = FormatLogicalPath(path);
			if (!normalized.empty() && normalized.back() != '/')
				normalized.push_back('/');
			return normalized;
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
				skeleton_mesh->SetSkeletonAsset(source_skeleton_mesh->GetSkeletonAsset().GetGuid(),
				                               source_skeleton_mesh->GetSkeletonAsset().Get());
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

        ResourceMgr::ResourceMgr()
        {
                AL_ASSERT_MSG(g_pResourceMgr == nullptr, "ResourceMgr already init!");
                g_pResourceMgr = this;
        }

        ResourceMgr::~ResourceMgr()
        {
                if (g_pResourceMgr == this)
                {
                        AssetReferenceRuntime::SetHandleResolver({});
                        g_pResourceMgr = nullptr;
                }
        }

        void ResourceMgr::Init()
        {
                AL_ASSERT_MSG(g_pResourceMgr == nullptr, "ResourceMgr already init!");
                g_pResourceMgr = AL_NEW_TAG(EMemoryTag::kResource, ResourceMgr);
        }

        void ResourceMgr::Shutdown()
        {
                s_fbx_source_import_cache.clear();
                AssetReferenceRuntime::SetHandleResolver({});
                AL_DELETE(g_pResourceMgr);
	}

	ResourceMgr &ResourceMgr::Get()
	{
		return *g_pResourceMgr;
	}
	ResourceMgr *ResourceMgr::TryGet()
	{
		return g_pResourceMgr;
	}

    void ResourceMgr::CheckResourceKey(StringView path)
    {
        WString validated;
        if (path.find('\0') != StringView::npos || !Utf8ToWide(path, validated))
            throw std::invalid_argument("ResourceMgr: invalid UTF-8 asset key");
    }
    Path ResourceMgr::GetResSysPath(const String &source)
    {
        return Get()._storage.ResolvePath(source);
    }

    Path ResourceMgr::GetResSysPath(EAssetDomain domain, const String &relative_path)
    {
        if (domain == EAssetDomain::kRuntime)
        {
            throw std::invalid_argument("ResourceMgr: runtime IDs have no filesystem location");
        }
        return GetResSysPath(kPathScheme[static_cast<size_t>(domain)] + relative_path);
    }

    String ResourceMgr::GetAssetUri(const Path &path)
    {
        return Get()._storage.GetUri(path);
    }

    String ResourceMgr::NormalizeAssetPath(const String &asset_path, EAssetDomain default_domain)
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

    EAssetDomain ResourceMgr::GetAssetPathDomain(const String &asset_path, EAssetDomain default_domain)
    {
        return AssetStorage::GetDomain(asset_path, default_domain);
    }

    bool ResourceMgr::TryNormalizeAssetUri(StringView input, String &out_uri, EAssetDomain default_domain)
    {
        return AssetStorage::NormalizeUri(input, out_uri, default_domain);
    }

    bool ResourceMgr::TryResolveAssetUri(StringView input, Path &out_path, EAssetDomain default_domain)
    {
        return Get()._storage.Resolve(input, out_path, default_domain);
    }

	String ResourceMgr::GetAssetTypeName(const Type *type)
	{
		return type ? type->FullName() : "null";
	}


	int ResourceMgr::Initialize(bool cpu_only)
	{
		ResourceMgrInitConfig config;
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

	int ResourceMgr::Initialize(const ResourceMgrInitConfig &config)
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
        if (!_storage.Configure(config, storage_error))
        {
            LOG_ERROR("ResourceMgr: {}", storage_error);
            return -1;
        }
        _cpu_only = config._cpu_only;
        _read_only = config._read_only;
        _project_mounted = config._mount_project;
        Render::ShaderArtifactCache::Get().ConfigurePackage({}, {});
        AssetReferenceRuntime::SetHandleResolver([](const Guid &guid)
        {
            return ResourceMgr::Get().GetOrCreateAssetHandle<Object>(guid);
        });
		FileManager::SetCurPath(_storage.Root(EAssetDomain::kEngine));
		_lut_global_resources_by_type[Material::StaticType()] = {};
		_lut_global_resources_by_type[Texture2D::StaticType()] = {};
		_lut_global_resources_by_type[Texture3D::StaticType()] = {};
		_lut_global_resources_by_type[Mesh::StaticType()] = {};
        _lut_global_resources_by_type[SkeletonMesh::StaticType()] = {};
        _lut_global_resources_by_type[SkeletonAsset::StaticType()] = {};
		_lut_global_resources_by_type[Shader::StaticType()] = {};
		_lut_global_resources_by_type[ComputeShader::StaticType()] = {};
		_lut_global_resources_by_type[Scene::StaticType()] = {};
		_lut_global_resources_by_type[AnimationClip::StaticType()] = {};
		_lut_global_resources_by_type[AnimationControllerAsset::StaticType()] = {};
		_lut_global_resources_by_type[Sprite::StaticType()] = {};
		_lut_global_resources_by_type[SpriteAtlas::StaticType()] = {};
		_lut_global_resources_by_type[InputActionAsset::StaticType()] = {};
		_lut_global_resources_by_type[AudioClip::StaticType()] = {};
                _lut_global_resources_by_type[GraphAsset::StaticType()] = {};
                _lut_global_resources_by_type[StaticDiffuseProbeData::StaticType()] = {};
		_lut_global_resources_by_type[ScriptAsset::StaticType()] = {};
		if (!_storage.ManifestPath().empty())
		{
			TimeMgr runtime_manifest_timer;
			runtime_manifest_timer.MarkLocal();
			if (config._runtime_manifest != nullptr)
				RegisterRuntimeManifest(*config._runtime_manifest, config._runtime_manifest_data_root);
			else
				LoadRuntimeManifest(_storage.ManifestPath());
			LOG_INFO("[StartupTiming] ResourceMgr stage=runtime_manifest ms={}",
					 runtime_manifest_timer.GetElapsedSinceLastLocalMark());
		}
		else
		{
			for (const auto &domain: _storage.Mounts())
				LoadAssetDB(domain);
		}
		log_initialize_stage("asset_database");
		if (ShouldInjectInitializationFailure("after_asset_database"))
			return InitializationFailure("after_asset_database");
		Vector<Guid> live_asset_guids;
		live_asset_guids.reserve(_database.Size());
		for (const auto &record : _database.Query())
            live_asset_guids.emplace_back(record._guid);
		if (_storage.Cache() != nullptr)
		{
			TimeMgr orphan_artifact_timer;
			orphan_artifact_timer.MarkLocal();
			_storage.Cache()->RemoveOrphanArtifacts(live_asset_guids);
			LOG_INFO("[StartupTiming] ResourceMgr stage=orphan_artifacts ms={}",
					 orphan_artifact_timer.GetElapsedSinceLastLocalMark());
		}
		_asset_handler_registry.Register(MakeScope<SpriteAssetHandler>());
		_asset_handler_registry.Register(MakeScope<SpriteAtlasAssetHandler>());
		_asset_handler_registry.Register(MakeScope<ScriptAssetHandler>());
		_asset_handler_registry.Register(MakeScope<ShaderAssetHandler>());
		_asset_handler_registry.Register(MakeScope<ComputeShaderAssetHandler>());
		_asset_handler_registry.Register(MakeScope<RayTracingShaderAssetHandler>());
		_asset_handler_registry.Register(MakeScope<TextureAssetHandler>());
		_asset_handler_registry.Register(MakeScope<MaterialAssetHandler>());
		_asset_handler_registry.Register(MakeScope<MeshAssetHandler>());
		_asset_handler_registry.Register(MakeScope<SkeletonMeshAssetHandler>());
		_asset_handler_registry.Register(MakeScope<SkeletonAssetHandler>());
		_asset_handler_registry.Register(MakeScope<SceneAssetHandler>());
		_asset_handler_registry.Register(MakeScope<PrefabAssetHandler>());
		_asset_handler_registry.Register(MakeScope<AnimationClipAssetHandler>());
		_asset_handler_registry.Register(MakeScope<AnimationControllerAssetHandler>());
		_asset_handler_registry.Register(MakeScope<BlendSpaceAssetHandler>());
		_asset_handler_registry.Register(MakeScope<InputActionAssetHandler>());
		_asset_handler_registry.Register(MakeScope<AudioClipAssetHandler>());
		_asset_handler_registry.Register(MakeScope<GraphAssetHandler>());
                _asset_handler_registry.Register(MakeScope<WidgetAssetHandler>());
                _asset_handler_registry.Register(MakeScope<VfxAssetHandler>());
                _asset_handler_registry.Register(MakeScope<StaticDiffuseProbeDataAssetHandler>());
		log_initialize_stage("asset_handlers");
		if (ShouldInjectInitializationFailure("after_handlers"))
			return InitializationFailure("after_handlers");
		if (_cpu_only)
		{
			Texture::s_p_default_white = nullptr;
			Texture::s_p_default_black = nullptr;
			Texture::s_p_default_gray = nullptr;
			Texture::s_p_default_normal = nullptr;
			LOG_INFO("ResourceMgr: CPU-only metadata initialization complete; GPU resources skipped");
			if (ShouldInjectInitializationFailure("after_cpu_metadata"))
				return InitializationFailure("after_cpu_metadata");
			return 0;
		}
		
		Vector<String> shader_asset_pathes = {
				"Shaders/hlsl/deferred_lighting.alasset",
				"Shaders/hlsl/wireframe.alasset",
				"Shaders/hlsl/gizmo.alasset",
				"Shaders/hlsl/cubemap_gen.alasset",
				"Shaders/hlsl/filter_irradiance.alasset",
                                "Shaders/hlsl/blit.alasset",
                                "Shaders/hlsl/skybox.alasset",
                                "Shaders/hlsl/texture_sky.alasset",
                                "Shaders/hlsl/PostProcess/bloom.alasset",
				"Shaders/hlsl/forwardlit.alasset",
				"Shaders/hlsl/default_ui.alasset",
				"Shaders/hlsl/color_picker_sv.alasset",
				"Shaders/hlsl/ui_shadow.alasset",
				"Shaders/hlsl/default_text.alasset",
				"Shaders/hlsl/voxel_drawer.alasset",
				"Shaders/hlsl/texture3d_drawer.alasset",
				"Shaders/hlsl/standard_volume.alasset",
				"Shaders/hlsl/motion_vector.alasset",
				"Shaders/hlsl/terrain.alasset",
				"Shaders/hlsl/default_sprite.alasset",
                "Shaders/hlsl/vfx_particle.alasset",
				"Shaders/hlsl/water.alasset"};
		Vector<String> shader_pathes = {
				"Shaders/hlsl/debug.alasset",
				"Shaders/hlsl/billboard.alasset",
				"Shaders/hlsl/ssao.alasset",
				"Shaders/hlsl/plane_grid.alasset",
				"Shaders/hlsl/cubemap_debug.alasset",
				"Shaders/hlsl/light_probe_preview.alasset",
				"Shaders/hlsl/taa.alasset",
				"Shaders/hlsl/pick_buffer.alasset",
				"Shaders/hlsl/select_buffer.alasset",
				"Shaders/hlsl/editor_outline.alasset",
				"Shaders/hlsl/sprite_pick_buffer.alasset",
				"Shaders/hlsl/sprite_select_buffer.alasset",
		};

		//        std::atomic<int> shader_load_count = shader_asset_pathes.size() + shader_pathes.size();
		//		{
		//			Shader::s_p_defered_standart_lit = Load<Shader>("Shaders/hlsl/defered_standard_lit.alasset");
		//            for (auto &p: shader_asset_pathes)
		//                Core::ThreadPool::Get().Enqueue([&](String p)
		//                                       { Load<Shader>(p); --shader_load_count ; }, p);
		//
		//            for (auto &p: shader_pathes)
		//                Core::ThreadPool::Get().Enqueue([&](String p)
		//                                       { CacheResource(p, LoadExternalShader(p)); --shader_load_count ; }, p);
		//			//Load<Shader>("Shaders/hlsl/forwardlit.alasset");
		//
		//			Load<ComputeShader>("Shaders/hlsl/Compute/cs_mipmap_gen.alasset");
		//		}
        TimeMgr shader_wait_timer;
        shader_wait_timer.MarkLocal();
        Shader::s_p_defered_standart_lit = Load<Shader>("Shaders/hlsl/defered_standard_lit.alasset");
        Vector<String> compute_shader_pathes = {
				"Shaders/hlsl/Compute/cs_mipmap_gen.alasset",
				"Shaders/hlsl/Compute/compute_skinning.alasset",
				"Shaders/hlsl/Compute/voxelize.alasset",
				"Shaders/hlsl/Compute/ssao_cs.alasset",
                                "Shaders/hlsl/Compute/taa.alasset",
                                "Shaders/hlsl/Compute/hzb.alasset",
                                "Shaders/hlsl/Compute/environment_sh_project.alasset",
                };
        // M1/M2 owner-thread bridge; M3 moves immutable preparation back to workers.
        for (const auto &path : shader_asset_pathes)
        {
            Load<Shader>(path);
        }
        for (const auto &path : shader_pathes)
        {
            Load<Shader>(path);
        }
        for (const auto &path : compute_shader_pathes)
        {
            Load<ComputeShader>(path);
        }
        LOG_INFO("[StartupTiming] ResourceMgr owner=shader_loads ms={}", shader_wait_timer.GetElapsedSinceLastLocalMark());
		{
			u8 *default_data = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, 4 * 4 * 4);
			memset(default_data, 255, 64);
			auto default_white = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_white->SetPixelData(default_data, 0);
			default_white->Name("default_white");
			default_white->Apply();
			CacheResource("Runtime/default_white", default_white);

			memset(default_data, 0, 64);
			for (int i = 3; i < 64; i += 4)
				default_data[i] = 255;
			auto default_black = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_black->SetPixelData(default_data, 0);
			default_black->Name("default_black");
			default_black->Apply();
			CacheResource("Runtime/default_black", default_black);
			memset(default_data, 128, 64);
			for (int i = 3; i < 64; i += 4)
				default_data[i] = 255;
			auto default_gray = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_gray->SetPixelData(default_data, 0);
			default_gray->Name("default_gray");
			default_gray->Apply();
			CacheResource("Runtime/default_gray", default_gray);
			memset(default_data, 255, 64);
			for (int i = 0; i < 64; i += 4)
			{
				default_data[i] = 128;
				default_data[i + 1] = 128;
			}
			auto default_normal = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_normal->SetPixelData(default_data, 0);
			default_normal->Name("default_normal");
			default_normal->Apply();
			CacheResource("Runtime/default_normal", default_normal);
			AL_FREE(default_data);
			Texture::s_p_default_white = default_white.get();
			Texture::s_p_default_black = default_black.get();
			Texture::s_p_default_gray = default_gray.get();
			Texture::s_p_default_normal = default_normal.get();
			//Load<Texture2D>(EnginePath::kEngineTexturePath + "small_cave_1k.alasset");
			TextureImportSetting setting;
			setting._is_srgb = false;
			setting._generate_mipmap = false;
			auto lut1 = LoadExternalTexture(GetResSysPath(EnginePath::kEngineTexturePath + "ltc_1.dds"), setting);
			auto lut2 = LoadExternalTexture(GetResSysPath(EnginePath::kEngineTexturePath + "ltc_2.dds"), setting);
			CacheResource("Runtime/ltc_lut1", lut1);
			CacheResource("Runtime/ltc_lut2", lut2);
            auto noise = LoadExternalTexture(GetResSysPath(EnginePath::kEngineTexturePath + "rgba-noise-medium.png"),
                                             setting);
            CacheResource("Textures/noise_medium.png", noise);
            Load<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset", &TextureImportSetting::Default());
            auto terrain_map = Load<Texture2D>(EnginePath::kEngineTexturePath + "terrain_height.alasset");
            CacheResource("Textures/TerrainHeight", terrain_map);
            terrain_map = Load<Texture2D>(EnginePath::kEngineTexturePath + "terrain_color.alasset");
            CacheResource("Textures/TerrainDiffuse", terrain_map);
		}
		log_initialize_stage("default_resources_and_texture_jobs");
		String mesh_path_cube = "Meshs/src_res/cube.alasset";
		String mesh_path_sphere = "Meshs/src_res/sphere.alasset";
		String mesh_path_plane = "Meshs/src_res/plane.alasset";
		String mesh_path_monkey = "Meshs/src_res/monkey.alasset";
		String mesh_path_capsule = "Meshs/src_res/capsule.alasset";
		String mesh_path_cone = "Meshs/src_res/cone.alasset";
		String mesh_path_cylinder = "Meshs/src_res/cylinder.alasset";
		String mesh_path_torus = "Meshs/src_res/torus.alasset";

		//		Load<Mesh>(mesh_path_cube);
		//        Load<Mesh>(mesh_path_sphere);
		//        Load<Mesh>(mesh_path_plane);
		//        Load<Mesh>(mesh_path_monkey);
		//        Load<Mesh>(mesh_path_capsule);
		//		Mesh::s_p_cube = std::static_pointer_cast<Mesh>(_global_resources[mesh_path_cube]);
		//		Mesh::s_p_shpere = std::static_pointer_cast<Mesh>(_global_resources[mesh_path_sphere]);
		//		Mesh::s_p_plane = std::static_pointer_cast<Mesh>(_global_resources[mesh_path_plane]);
		//		Mesh::s_p_capsule = std::static_pointer_cast<Mesh>(_global_resources[mesh_path_capsule]);

        Mesh::s_cube = Load<Mesh>(mesh_path_cube);
        Mesh::s_sphere = Load<Mesh>(mesh_path_sphere);
        Mesh::s_plane = Load<Mesh>(mesh_path_plane);
        Mesh::s_capsule = Load<Mesh>(mesh_path_capsule);
        Mesh::s_monkey = Load<Mesh>(mesh_path_monkey);
        Mesh::s_cone = Load<Mesh>(mesh_path_cone);
        Mesh::s_cylinder = Load<Mesh>(mesh_path_cylinder);
        Mesh::s_torus = Load<Mesh>(mesh_path_torus);
        Load<Mesh>("Meshs/src_res/terrain_plane.alasset");

		auto FullScreenQuad = MakeRef<Mesh>("FullScreenQuad");
		Vector<u32> indices = {0, 1, 2, 1, 3, 2};
		FullScreenQuad->SetVertices({{-1.0f, 1.0f, 0.0f},
									 {1.0f, 1.0f, 0.0f},
									 {-1.0f, -1.0f, 0.0f},
									 {1.0f, -1.0f, 0.0f}});
		FullScreenQuad->AddSubmesh(indices);
		FullScreenQuad->SetUVs({{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}}, 0);
		FullScreenQuad->Apply();
		CacheResource("Runtime/Mesh/FullScreenQuad", FullScreenQuad);
		auto FullScreenTriangle = MakeRef<Mesh>("FullScreenTriangle");
		FullScreenTriangle->SetVerticesCount(3);
		FullScreenTriangle->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0, 1, 2});
		FullScreenTriangle->Apply();
		CacheResource("Runtime/Mesh/FullScreenTriangle", FullScreenTriangle);
		Mesh::s_quad = std::static_pointer_cast<Mesh>(_global_resources["Runtime/Mesh/FullScreenQuad"]);
        Mesh::s_fullscreen_triangle =
                std::static_pointer_cast<Mesh>(_global_resources["Runtime/Mesh/FullScreenTriangle"]);
        TimeMgr resource_wait_timer;
        resource_wait_timer.MarkLocal();
        LOG_INFO("[StartupTiming] ResourceMgr owner=resource_jobs ms={}", resource_wait_timer.GetElapsedSinceLastLocalMark());
		log_initialize_stage("resource_jobs");
		//这里所有需要的shader应该加载完毕，此时再进行预热
		{
			TimeMgr pso_cache_timer;
			pso_cache_timer.MarkLocal();
			GraphicsPipelineStateMgr::BuildPSOCache();
			LOG_INFO("[StartupTiming] ResourceMgr stage=pso_cache ms={}",
					 pso_cache_timer.GetElapsedSinceLastLocalMark());
			TimeMgr material_timer;
			material_timer.MarkLocal();
			Load<Material>("Materials/StandardPBR.alasset");
			Material::s_standard_defered_lit = GetRef<Material>("Materials/StandardPBR.alasset");
			auto mat_creator = [this](const String &shader_path, const String &mat_path, const String &mat_name)
			{
				CacheResource(mat_path, MakeRef<Material>(Get<Shader>(shader_path), mat_name));
			};
			mat_creator("Shaders/hlsl/wireframe.alasset", "Runtime/Material/Wireframe", "Wireframe");
			mat_creator("Shaders/hlsl/skybox.alasset", "Runtime/Material/Skybox", "Skybox");
			mat_creator("Shaders/hlsl/cubemap_gen.alasset", "Runtime/Material/CubemapGen", "CubemapGen");
			mat_creator("Shaders/hlsl/filter_irradiance.alasset", "Runtime/Material/EnvmapFilter", "EnvmapFilter");
			mat_creator("Shaders/hlsl/blit.alasset", "Runtime/Material/Blit", "Blit");
			mat_creator("Shaders/hlsl/gizmo.alasset", "Runtime/Material/Gizmo", "GizmoDrawer");
			mat_creator("Shaders/hlsl/plane_grid.alasset", "Runtime/Material/GridPlane", "GridPlane");
            Get<Material>("Runtime/Material/GridPlane")->SetFloat("_grid_alpha", 1.0f);
			mat_creator("Shaders/hlsl/forwardlit.alasset", "Runtime/Material/ForwardLit", "ForwardLit");
			mat_creator("Shaders/hlsl/texture3d_drawer.alasset", "Runtime/Material/Texture3dDrawer", "Texture3dDrawer");
			Material::s_standard_forward_lit = GetRef<Material>("Runtime/Material/ForwardLit");
			Material::s_standard_forward_lit.lock()->SetVector("_AlbedoValue", Colors::kWhite);
			LOG_INFO("[StartupTiming] ResourceMgr stage=materials ms={}",
					 material_timer.GetElapsedSinceLastLocalMark());
		}
		//_default_font = Font::Create(GetResSysPath("Fonts/Open_Sans/open_sans_regular_65.fnt"));
		TimeMgr font_timer;
		font_timer.MarkLocal();
        _default_font = Font::Create(GetResSysPath("Fonts/msdf/Open_Sans/atlas.png"),
                                     GetResSysPath("Fonts/msdf/Open_Sans/atlas.json"));
        if (!_default_font)
		{
			LOG_ERROR("ResourceMgr initialization requires the native UI MSDF font atlas");
			return -1;
		}
		for (auto &p: _default_font->_pages)
		{
			auto setting = TextureImportSetting::Default();
			setting._is_srgb = false;
			setting._generate_mipmap = false;
			p._texture = LoadExternalTexture(p._file, setting);
			CacheResource(GetAssetUri(Path(p._file)), p._texture);
		}
		LOG_INFO("[StartupTiming] ResourceMgr stage=default_font ms={}", font_timer.GetElapsedSinceLastLocalMark());
		log_initialize_stage("initialize_complete");
		if (ShouldInjectInitializationFailure("after_gpu_runtime"))
			return InitializationFailure("after_gpu_runtime");
		return 0;
	}

        int ResourceMgr::MountProject(const ResourceMgrProjectMountConfig &config)
        {
                if (_is_shutting_down)
                {
                        LOG_ERROR("ResourceMgr::MountProject: ResourceMgr is shutting down");
                        return -1;
                }
                String storage_error;
                if (!_storage.MountProject(config, storage_error))
                {
                    LOG_ERROR("ResourceMgr::MountProject: {}", storage_error);
                    return -1;
                }
                _project_mounted = true;
                _read_only = config._read_only;
                LoadAssetDB(*_storage.FindMount(EAssetDomain::kProject));
                if (ShouldInjectInitializationFailure("mount_project"))
                {
                        UnmountProject(config._fallback_cache_root);
                        return InitializationFailure("mount_project");
                }
                if (_storage.Cache() != nullptr)
                {
                        Vector<Guid> live_asset_guids;
                        live_asset_guids.reserve(_database.Size());
                        for (const auto &record : _database.Query())
            live_asset_guids.emplace_back(record._guid);
                        _storage.Cache()->RemoveOrphanArtifacts(live_asset_guids);
                }
                return 0;
        }

        void ResourceMgr::UnmountProject(const Path &fallback_cache_root)
        {
                Vector<Scope<Asset>> retired_assets;
                Vector<Ref<Object>> retired_resources;
                _task_group.Wait();
                s_p_file_watch_service = nullptr;
                _asset_reload_listeners.clear();
                while (!s_pending_save_assets.empty())
                        s_pending_save_assets.pop();
                while (!_pending_delete_assets.empty())
                        _pending_delete_assets.pop();
                while (!_pending_artifact_cleanup_guids.empty())
                        _pending_artifact_cleanup_guids.pop();
                while (!_sync_tasks.empty())
                        _sync_tasks.pop();
                while (!_async_tasks.empty())
                        _async_tasks.pop();
                s_fbx_source_import_cache.clear();

                {
                        std::lock_guard<std::mutex> lock(_asset_db_mutex);
                        _pending_reload_requests.clear();
                        std::unordered_set<Guid, GuidHasher> removed_project_guids;
                        std::unordered_set<ObjectId> removed_object_ids;
                        for (auto it = _loaded_assets.begin(); it != _loaded_assets.end();)
                        {
                                Asset *asset = it->second.get();
                                const bool is_project = asset != nullptr &&
                                        (asset->Record()._domain == EAssetDomain::kProject || asset->Record()._uri.starts_with("project://"));
                                if (!is_project)
                                {
                                        ++it;
                                        continue;
                                }
                                removed_project_guids.insert(it->first);
                                if (asset->_p_obj != nullptr)
                                {
                                        removed_object_ids.insert(asset->_p_obj->ID());
                                        _object_to_asset.erase(asset->_p_obj->ID());
                                }

                                retired_assets.emplace_back(std::move(it->second));
                                it = _loaded_assets.erase(it);
                        }

                        std::unordered_set<ObjectId> surviving_object_ids;
                        for (const auto &[guid, asset] : _loaded_assets)
                                if (asset->_p_obj != nullptr)
                                        surviving_object_ids.insert(asset->_p_obj->ID());

                        for (const auto &record : _database.Query(AssetQuery{EAssetDomain::kProject}))
                        {
                            removed_project_guids.insert(record._guid);
                            if (!record._sub_asset)
                            {
                                auto children = ReleaseSubAssetPayloads(record._guid);
                                for (auto &child : children)
                                {
                                    retired_resources.emplace_back(std::move(child));
                                }
                            }
                        }
                        for (const auto &guid : removed_project_guids)
                        {
                            _asset_registry.Unregister(guid);
                            _database.Unregister(guid);
                        }

                        for (auto it = _global_resources.begin(); it != _global_resources.end();)
                        {
                                const bool is_project_key = it->first.starts_with("project://");
                                const bool is_project_obj = it->second != nullptr && removed_object_ids.contains(it->second->ID()) &&
                                                            !surviving_object_ids.contains(it->second->ID());
                                if (is_project_key || is_project_obj)
                                {
                                        if (it->second != nullptr)
                                                _object_to_asset.erase(it->second->ID());
                                        retired_resources.emplace_back(std::move(it->second));
                                        it = _global_resources.erase(it);
                                }
                                else
                                {
                                        ++it;
                                }
                        }
                        RebuildResourceLookups();
                        RebuildAssetObjectLookups();
                }

                {
                        std::lock_guard<std::mutex> lock(_importers_mutex);
                        for (auto it = _importers.begin(); it != _importers.end();)
                        {
                                if (it->first.starts_with("project://"))
                                        it = _importers.erase(it);
                                else
                                        ++it;
                        }
                }

                _storage.UnmountProject(fallback_cache_root);
                _project_mounted = false;
                _read_only = false;
        }

        void ResourceMgr::Finalize()
        {
		if (!_project_mounted || _read_only)
			return;
		if (Application::Instance() == nullptr || !Application::Get().IsBatchMode())
		{
			for (auto &[guid, asset]: _loaded_assets)
			{
				if (asset->Record()._domain == EAssetDomain::kProject && (asset->Record()._type == Scene::StaticType() || asset->Record()._type == Material::StaticType()))
					SaveAsset(asset.get());
			}
			SaveAssetDB(EAssetDomain::kProject);
		}
        }

        void ResourceMgr::BeginShutdown()
        {
                if (_is_shutting_down)
                        return;

                _is_shutting_down = true;
                _pending_reload_requests.clear();
                while (!_async_tasks.empty())
                        _async_tasks.pop();
                while (!_sync_tasks.empty())
                        _sync_tasks.pop();
                _task_group.Close();
        }

        void ResourceMgr::Drain()
        {
                _task_group.Wait();
        }

        void ResourceMgr::ReleaseRuntimeResources()
        {
                s_p_file_watch_service = nullptr;
                _asset_reload_listeners.clear();
                while (!s_pending_save_assets.empty())
                        s_pending_save_assets.pop();
                while (!_pending_delete_assets.empty())
                        _pending_delete_assets.pop();
                while (!_pending_artifact_cleanup_guids.empty())
                        _pending_artifact_cleanup_guids.pop();

                // Runtime drains resource/worker jobs before this boundary; release legacy clip owners before Allocator shutdown.
                AnimationClipLibrary::Clear();
                _default_font.reset();
                {
                    std::unique_lock runtime_lock(_runtime_resources_mutex);
                    _runtime_resource_objects.clear();
                    _runtime_resource_ids.clear();
                    _runtime_resources.clear();
                }
                _global_resources.clear();
                _lut_global_resources.clear();
                _lut_global_resources_by_type.clear();
                _sub_assets.clear();
                _sub_asset_guids.clear();
                 _storage.ClearCookedPayloads();
                _asset_registry.Clear();
                _object_to_asset.clear();
                _loaded_assets.clear();
                _database.Clear();
                {
                        std::lock_guard<std::mutex> lock(_importers_mutex);
                        _importers.clear();
                }
                _storage.Clear();
        }

        bool ResourceMgr::HasMountedDomain(EAssetDomain domain) const
        {
                return _storage.FindMount(domain) != nullptr;
        }

	void ResourceMgr::Tick(f32 delta_time)
	{
        if (!_database.IsOwnerThread())
        {
            throw std::logic_error("ResourceMgr::Tick requires the asset owner thread");
        }
        if (_is_shutting_down)
        {
            return;
        }
		while (!_pending_delete_assets.empty())
		{
			Asset *asset = _pending_delete_assets.front();
			const Guid asset_guid = asset->GetGuid();
			if (!_storage.Cache() || !_storage.Cache()->RemoveArtifacts(asset_guid))
				_pending_artifact_cleanup_guids.push(asset_guid);
			ReleaseSubAssetPayloads(asset_guid);
			UnRegisterAsset(asset);
			_pending_delete_assets.pop();
		}
		const size_t pending_cleanup_count = _pending_artifact_cleanup_guids.size();
		for (size_t index = 0u; index < pending_cleanup_count; ++index)
		{
			const Guid asset_guid = _pending_artifact_cleanup_guids.front();
			_pending_artifact_cleanup_guids.pop();
			if (!_storage.Cache() || !_storage.Cache()->RemoveArtifacts(asset_guid))
				_pending_artifact_cleanup_guids.push(asset_guid);
		}
                // A save commonly emits several file notifications. Keep only the latest reason and
                // wait for a quiet interval before invoking the loader; its ArtifactKey validation
                // then determines whether source import work is actually necessary.
                Vector<std::pair<Guid, EAssetUpdateReason>> reload_requests;
                {
                        std::lock_guard<std::mutex> lock(_asset_db_mutex);
                        const auto now = std::chrono::steady_clock::now();
                        for (auto iter = _pending_reload_requests.begin(); iter != _pending_reload_requests.end();)
                        {
                                if (now - iter->second._last_dirty < std::chrono::milliseconds(150))
                                {
                                        ++iter;
                                        continue;
                                }
                                reload_requests.emplace_back(iter->first, iter->second._reason);
                                iter = _pending_reload_requests.erase(iter);
                        }
                }
                for (const auto &[guid, reason]: reload_requests)
                {
                        auto iter = _loaded_assets.find(guid);
                        if (iter != _loaded_assets.end())
                                ReloadAsset(iter->second.get(), reason);
                }
		while (!_is_shutting_down && !_sync_tasks.empty())
		{
            auto task = std::move(_sync_tasks.front());
			_sync_tasks.pop();
            task();
		}
                while (!_is_shutting_down && !_async_tasks.empty())
                {
                        auto task = std::move(_async_tasks.front());
                        _async_tasks.pop();
                        task();
                }
	}

    void ResourceMgr::CommitAssetDependencies(const Guid &guid, Vector<AssetDependency> dependencies, EAssetDependencyState state, String error)
    {
        const auto committed = _database.SetDependencies(guid, std::move(dependencies), state, std::move(error));
        if (!committed)
            return;
        _asset_registry.SetDependencies(_asset_registry.GetOrCreateHandle<Object>(guid), _database.GetDependencies(guid)._dependencies);
    }

    AssetDependencyQuery ResourceMgr::GetAssetDependencies(const Guid &guid)
    {
        const auto record = _database.Find(guid);
        if (!record)
            return {EAssetDependencyState::kError, {}, "Asset GUID is not registered"};
        const auto known = _database.GetDependencies(record->_guid);
        if (known._state != EAssetDependencyState::kUnknown || record->_sub_asset)
            return known;
        const Path path = GetResSysPath(record->_uri);
        Vector<AssetReference> references;
        bool loaded = false;
        if (record->_type == Scene::StaticType())
        {
            SceneAssetDocument document;
            loaded = LoadAssetDocument(path, document);
            if (loaded)
                references = ExtractSceneAssetReferences(document);
        }
        else if (record->_type == PrefabAssetDocument::StaticType())
        {
            PrefabAssetDocument document;
            loaded = LoadAssetDocument(path, document);
            if (loaded)
                references = ExtractPrefabAssetReferences(document);
        }
        else
            return known; // M3 extends typed coverage; header-only data remains explicitly incomplete.
        if (!loaded)
        {
            CommitAssetDependencies(record->_guid, record->_dependencies, EAssetDependencyState::kError, "Typed document could not be read: " + record->_uri);
            return _database.GetDependencies(record->_guid);
        }
        Vector<AssetDependency> dependencies;
        for (const auto &reference : references)
        {
            if (!reference._guid.IsEmpty())
                dependencies.push_back({reference._guid, reference._dependency_type});
        }
        CommitAssetDependencies(record->_guid, std::move(dependencies), EAssetDependencyState::kComplete);
        return _database.GetDependencies(record->_guid);
    }

	bool ResourceMgr::SaveAsset(Asset *asset)
	{
		if (asset == nullptr || asset->_p_obj == nullptr)
		{
			LOG_WARNING("SaveAsset: Asset save failed!it hasn't a instanced object!");
			return false;
		}

        if (_storage.IsReadOnly(asset->Record()._domain))
        {
            return false;
        }
		AL_ASSERT(!asset->Record()._uri.empty());

		IAssetHandler *handler = FindAssetHandler(asset->Record()._type);
		if (handler == nullptr)
		{
			AL_ASSERT_MSG(false, "SaveAsset: No handler registered for asset type {}", GetAssetTypeName(asset->Record()._type));
			return false;
		}

		const Asset::Revision revision = asset->GetRevision();

		AssetSaveContext ctx;
		ctx._asset = asset;
		ctx._asset_path = asset->Record()._uri;
		ctx._resource_mgr = this;
		ctx._system_path = GetResSysPath(asset->Record()._uri);

		if (!handler->Save(ctx))
			return false;

		asset->MarkSaved(revision);
        if (GetAsset(asset->Record()._uri) == asset)
        {
            AssetDocumentHeader header;
            if (LoadAssetDocumentHeader(ctx._system_path.wstring(), header))
                CommitAssetDependencies(asset->GetGuid(), asset->Record()._type == ScriptAsset::StaticType() && asset->As<ScriptAsset>() != nullptr
                    ? asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies,
                    asset->Record()._type == ScriptAsset::StaticType() ? EAssetDependencyState::kComplete : EAssetDependencyState::kUnknown);
                GetAssetDependencies(asset->GetGuid());
        }

		//通知 FileWatcher 此修改来自引擎自身，接受为新 baseline，避免触发自身 Reload。
		if (FileWatchService *watcher = s_p_file_watch_service; watcher != nullptr)
			watcher->AcknowledgeWrite(ctx._system_path);

		return true;
	}

    bool ResourceMgr::PublishEditedAsset(Asset *asset, Ref<Object> candidate, u64 expected_revision, u64 expected_generation, String &error,
                                         const Vector<AssetDependency> &dependencies, AssetEditPublication *publication)
    {
        error.clear();
        if (Application::Instance() != nullptr && !Application::IsMainThread())
        {
            error = "Asset editing must run on the main thread";
            return false;
        }
        if (asset == nullptr || candidate == nullptr)
        {
            error = "An asset and a complete candidate snapshot are required";
            return false;
        }
        AssetPublishedEvent event;
        Ref<Object> retired_object;
        {
            std::lock_guard asset_lock(_asset_db_mutex);
            const auto owner = _loaded_assets.find(asset->GetGuid());
            if (owner == _loaded_assets.end() || owner->second.get() != asset || _read_only || asset->Record()._domain != EAssetDomain::kProject)
            {
                error = "Asset is not a registered writable project asset";
                return false;
            }
            if (candidate.get() == asset->_p_obj.get() || candidate->GetType() != asset->Record()._type)
            {
                error = "Editing requires a fresh snapshot of the same asset type";
                return false;
            }
            const auto handle = _asset_registry.GetOrCreateHandle<Object>(asset->GetGuid());
            if (asset->GetRevision() != expected_revision || handle.GetRevision() != expected_generation)
            {
                error = "Asset editing or published snapshot revision has changed";
                return false;
            }
            if (!_asset_registry.Publish(handle, candidate, {}, EAssetUpdateReason::kArtifactChanged, 0u, &event))
            {
                error = "Asset registry rejected the candidate snapshot";
                return false;
            }
            retired_object = std::move(asset->_p_obj);
            asset->_p_obj = std::move(candidate);
            asset->_artifact_key = {};
            const u64 edit_revision = asset->MarkModified();
            CommitAssetDependencies(asset->GetGuid(), dependencies, EAssetDependencyState::kComplete);
            if (publication != nullptr) *publication = {edit_revision, event._new_revision};
            _global_resources[asset->Record()._uri] = asset->_p_obj;
            RebuildResourceLookups();
            RebuildAssetObjectLookups();
        }
        NotifyAssetPublished(event);
        return true;
    }

        bool ResourceMgr::ReloadAsset(Asset *asset)
        {
                return ReloadAsset(asset, EAssetUpdateReason::kArtifactChanged);
        }

        bool ResourceMgr::ReloadAsset(Asset *asset, EAssetUpdateReason reason, bool force_reimport)
        {
		if (asset == nullptr || asset->Record()._type == nullptr || asset->Record()._uri.empty())
			return false;

		IAssetHandler *handler = FindAssetHandler(asset->Record()._type);
		if (handler == nullptr)
			return false;

		const Guid asset_guid = asset->GetGuid();
		auto handle = _asset_registry.GetOrCreateHandle<Object>(asset_guid);
		const u64 requested_revision = _asset_registry.MarkUpdating(handle);

		AssetLoadContext ctx;
		ctx._asset_path = asset->Record()._uri;
		ctx._resource_mgr = this;
		ctx._system_path = GetResSysPath(asset->Record()._uri);
                ctx._import_setting = GetImportSetting(asset->Record()._uri);
                ctx._derived_data_cache = _storage.Cache();
                 RuntimeCookedPayload runtime_payload;
                 if (GetRuntimeCookedPayload(asset->GetGuid(), runtime_payload))
                 {
                         ctx._runtime_payload_path = runtime_payload._path;
                         ctx._runtime_artifact_key = runtime_payload._artifact_key;
                         ctx._has_runtime_payload = true;
                 }
                ctx._force_reimport = force_reimport;
		AssetDocumentHeader header;
		const bool has_header = LoadAssetDocumentHeader(ctx._system_path, header);

        if (!has_header || Guid(header._guid) != asset_guid || FindAssetType(header._asset_type) != asset->Record()._type)
        {
            _asset_registry.MarkUpdateFailed(handle, "ASSET_IDENTITY_CONFLICT: reload header identity changed", requested_revision);
            return false;
        }

        ++_handler_load_count;
		Scope<Asset> reloaded = handler->Load(ctx);
		if (reloaded == nullptr || reloaded->_p_obj == nullptr || reloaded->GetGuid() != asset_guid || reloaded->Record()._type != asset->Record()._type)
		{
                        _asset_registry.MarkUpdateFailed(handle, "Asset handler did not create a candidate snapshot",
                                                         requested_revision);
			return false;
		}

                if (!RegisterAssetSubAssets(reloaded.get(), true))
                {
                    _asset_registry.MarkUpdateFailed(handle, "Subasset candidate validation failed", requested_revision);
                    return false;
                }
                // Reload always publishes a fresh runtime object. Existing Ref<Object> and registry
                // snapshots retain the last known good version until their users release them.
                AssetPublishedEvent published_event;
                Ref<Object> retired_object;
                {
                    std::lock_guard asset_lock(_asset_db_mutex);
                    const auto owner = _loaded_assets.find(asset_guid);
                    if (owner == _loaded_assets.end() || owner->second.get() != asset)
                    {
                        return false;
                    }
                    const auto previous = asset->Record();
                    auto metadata = reloaded->Record();
                    metadata._uri = previous._uri;
                    metadata._domain = previous._domain;
                    metadata._dependencies = previous._dependencies;
                    metadata._dependency_state = previous._dependency_state;
                    metadata._dependency_error = previous._dependency_error;
                    const auto metadata_result = _database.Update(std::move(metadata));
                    if (!metadata_result)
                    {
                        _asset_registry.MarkUpdateFailed(handle, metadata_result._message, requested_revision);
                        return false;
                    }
                    if (!_asset_registry.Publish(handle, reloaded->_p_obj, reloaded->_artifact_key, reason, requested_revision, &published_event))
                    {
                        _database.Update(previous);
                        _asset_registry.MarkUpdateFailed(handle, "Asset slot became invalid before publish", requested_revision);
                        return false;
                    }
                    retired_object = std::move(asset->_p_obj);
                    asset->CopyFrom(*reloaded);
                    _global_resources[asset->Record()._uri] = asset->_p_obj;
                    RebuildResourceLookups();
                    RebuildAssetObjectLookups();
                }
                const auto *script = asset->As<ScriptAsset>();
                CommitAssetDependencies(asset_guid, script != nullptr ? script->ResourceDependencies() : header._dependencies,
                                        script != nullptr ? EAssetDependencyState::kComplete : EAssetDependencyState::kUnknown);
                GetAssetDependencies(asset_guid);
                asset->RestoreRevision(asset->GetRevision());
                asset->MarkSaved(asset->GetRevision());
                IndexSubAssets(asset->Record(), ctx._system_path);
                RegisterAssetSubAssets(asset);
                NotifyAssetPublished(published_event);
                if (GetAsset(asset_guid) != asset)
                {
                    return false;
                }
                Vector<AssetReloadedCallback> reload_callbacks;
                for (const auto &listener : _asset_reload_listeners)
                {
                    if (listener._callback)
                    {
                        reload_callbacks.emplace_back(listener._callback);
                    }
                }
                for (auto &callback : reload_callbacks)
                {
                    if (GetAsset(asset_guid) != asset)
                    {
                        return false;
                    }
                    callback(asset);
                }
                return true;
        }

        bool ResourceMgr::ReimportAsset(Asset *asset)
	{
		if (asset == nullptr || asset->Record()._type == nullptr)
			return false;

		// The handler reads the serialized ImportSetting and derives its artifact key
		// from it, so reimporting naturally invalidates stale derived data.
                return ReloadAsset(asset, EAssetUpdateReason::kManualReimport, true);
        }

        void ResourceMgr::MarkAssetForReload(Asset *asset)
        {
            MarkAssetForReload(asset, EAssetUpdateReason::kSourceChanged);
        }

        void ResourceMgr::MarkAssetForReload(Asset *asset, EAssetUpdateReason reason)
        {
            if (asset == nullptr || asset->GetGuid().IsEmpty())
                return;
            std::lock_guard<std::mutex> lock(_asset_db_mutex);
            PendingAssetReload &request = _pending_reload_requests[asset->GetGuid()];
            request._reason = reason;
            request._last_dirty = std::chrono::steady_clock::now();
        }

	void ResourceMgr::SaveAllDirtyAssets()
	{
		Vector<Asset *> dirty_assets;
		for (auto &[guid, asset]: _loaded_assets)
		{
			if (asset->IsDirty())
				dirty_assets.emplace_back(asset.get());
		}
		for (Asset *asset: dirty_assets)
			SaveAsset(asset);
		SaveAssetDB(EAssetDomain::kProject);
	}

	void ResourceMgr::MarkAssetDirty(Asset *asset)
	{
		if (asset != nullptr)
			asset->MarkDirty();
	}

	void ResourceMgr::MarkAssetDirty(Object *obj)
	{
		if (Asset *asset = GetLinkedAsset(obj); asset != nullptr)
			asset->MarkDirty();
	}

	void ResourceMgr::SetFileWatchService(FileWatchService *service)
	{
		s_p_file_watch_service = service;
	}

	FileWatchService *ResourceMgr::GetFileWatchService()
	{
		return s_p_file_watch_service;
	}

	bool ResourceMgr::SaveAllUnsavedAssets()
	{
		auto pending = s_pending_save_assets;
		while (!pending.empty())
		{
            Asset *asset = pending.front();
            if (asset != nullptr && asset->IsDirty() && !SaveAsset(asset))
                return false;
			pending.pop();
		}
        if (!SaveAssetDB(EAssetDomain::kProject))
            return false;
        s_pending_save_assets.swap(pending);
        return true;
	}

	    Asset *ResourceMgr::GetLinkedAsset(Object *obj)
    {
        if (obj == nullptr)
            return nullptr;
        if (const auto existing = _object_to_asset.find(obj->ID()); existing != _object_to_asset.end())
            return existing->second;
        const auto child = _sub_asset_guids.find(obj);
        if (child == _sub_asset_guids.end())
            return nullptr;
        const auto record = _database.Find(child->second);
        return record && record->_sub_asset ? GetAsset(record->_sub_asset->_owner_guid) : nullptr;
    }

    void ResourceMgr::RegisterSubAsset(Asset *owner, const Guid &guid, Ref<Object> object, StringView name)
    {
        if (owner == nullptr || object == nullptr || guid.IsEmpty())
            return;
        const auto committed_owner = _loaded_assets.find(owner->GetGuid());
        if (committed_owner == _loaded_assets.end() || committed_owner->second.get() != owner)
            return;
        const auto owner_record = _database.Find(owner->GetGuid());
        if (!owner_record)
            return;
        auto record = _database.Find(guid);
        if (!record)
        {
            AssetRecord child;
            child._guid = guid;
            child._name = String(name);
            child._type = object->GetType();
            child._domain = owner_record->_domain;
            child._sub_asset = Ailu::SubAssetLocation{owner_record->_guid, guid.ToString()};
            child._dependencies = {{owner_record->_guid, EAssetDependencyType::kRuntime}};
            child._dependency_state = EAssetDependencyState::kComplete;
            const auto result = _database.Register(child);
            if (!result)
            {
                LOG_ERROR("RegisterSubAsset: {}: {}", result._code, result._message);
                return;
            }
            record = std::move(child);
        }
        if (!record->_sub_asset || record->_sub_asset->_owner_guid != owner->GetGuid() ||
            !IsTypeCompatible(record->_type, object->GetType()))
        {
            LOG_ERROR("RegisterSubAsset: identity/type conflict {}", guid.ToString());
            return;
        }
        Ref<Object> retired_object;
        if (const auto existing = _sub_assets.find(record->_guid); existing != _sub_assets.end())
        {
            _sub_asset_guids.erase(existing->second.get());
            retired_object = std::move(existing->second);
        }
        _sub_assets[record->_guid] = object;
        _sub_asset_guids[object.get()] = record->_guid;
    }

    Vector<Ref<Object>> ResourceMgr::ReleaseSubAssetPayloads(const Guid &owner_guid)
    {
        Vector<Ref<Object>> retired;
        for (const auto &guid : _database.Children(owner_guid))
        {
            const auto object = _sub_assets.find(guid);
            if (object != _sub_assets.end())
            {
                _sub_asset_guids.erase(object->second.get());
                retired.emplace_back(std::move(object->second));
                _sub_assets.erase(object);
            }
        }
        return retired;
    }

    void ResourceMgr::UnregisterSubAsset(const Guid &guid)
    {
        const auto canonical = _database.CanonicalGuid(guid);
        if (canonical != guid)
        {
            _database.RemoveAlias(guid);
            return;
        }
        Ref<Object> retired;
        const auto object = _sub_assets.find(canonical);
        if (object != _sub_assets.end())
        {
            _sub_asset_guids.erase(object->second.get());
            retired = std::move(object->second);
            _sub_assets.erase(object);
        }
        if (!canonical.IsEmpty())
            _asset_registry.Unregister(canonical);
        _database.Unregister(guid);
    }

    Vector<ResourceMgr::SubAssetEntry> ResourceMgr::GetSubAssets(const Type *type) const
    {
        Vector<SubAssetEntry> entries;
        AssetQuery query;
        query._type = type;
        for (const auto &record : _database.Query(query))
        {
            if (record._sub_asset)
                entries.push_back({record._guid, record._name, record._type});
        }
        return entries;
    }

    bool ResourceMgr::GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const
    {
        return _storage.FindCookedPayload(guid, out_payload);
    }

    Ref<Shader> ResourceMgr::LoadExternalShader(const Path &asset_path)
	{
		auto sys_path = asset_path;
		//auto s_setting = dynamic_cast<const ShaderImportSetting *>(setting);
		auto s = Shader::Create(sys_path.wstring());
		return s;
	}

	Ref<ComputeShader> ResourceMgr::LoadExternalComputeShader(const Path &asset_path)
	{
		auto sys_path = asset_path;
		//auto s_setting = dynamic_cast<const ShaderImportSetting *>(setting);
		return ComputeShader::Create(sys_path.wstring());
	}

	//TODO:移除
	std::mutex g_mesh_load_mutex;
	List<Ref<Mesh>> ResourceMgr::LoadExternalMesh(const Path &asset_path, const MeshImportSetting &setting,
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
		Ref<SkeletonAsset> skeleton_asset = source_skeleton_asset;
		if (!setting._skeleton.IsEmpty() && skeleton_asset != nullptr)
		{
			Ref<SkeletonAsset> target_skeleton = GetRef<SkeletonAsset>(setting._skeleton);
			if (target_skeleton == nullptr)
				target_skeleton = Load<SkeletonAsset>(setting._skeleton);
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

    Ref<Texture2D> ResourceMgr::LoadExternalTexture(const Path &asset_path, const ImportSetting &settings)
    {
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
        texture->Apply();
        LOG_INFO("[StartupTiming] ExternalTextureLoad path={} ms={}", PathUtils::ToUtf8(asset_path),
                 texture_load_timer.GetElapsedSinceLastLocalMark());
        return texture;
    }
	Ref<Object> ResourceMgr::Load(const String& asset_path,const ImportSetting* settings,const Type* type)
	{
        if (asset_path.starts_with("runtime://"))
        {
            auto runtime = FindRuntimeResource(asset_path);
            return runtime && IsTypeCompatible(type, runtime->GetType()) ? runtime : nullptr;
        }
        if (!_database.IsOwnerThread())
        {
            throw std::logic_error("ResourceMgr::Load requires the asset owner thread");
        }
        if (_is_shutting_down)
        {
            return nullptr;
        }
		if (_cpu_only && (type == Texture2D::StaticType() || type == Texture3D::StaticType() ||
			type == Mesh::StaticType() || type == SkeletonMesh::StaticType() ||
			type == Shader::StaticType() || type == ComputeShader::StaticType() ||
			type == Material::StaticType() || type == Scene::StaticType()))
		{
			LOG_ERROR("ResourceMgr::Load: graphics_unavailable for {}", asset_path);
			return nullptr;
		}
        const String normalized_asset_path = NormalizeAssetPath(asset_path);
        if (normalized_asset_path.empty())
        {
            LOG_ERROR("ResourceMgr::Load: Asset path is empty");
            return nullptr;
        }
        if (settings == nullptr || !settings->_is_reimport)
        {
            if (IsAssetLoaded(normalized_asset_path))
                return _global_resources.at(normalized_asset_path);
        }
        //LOG_WARNING("Begin load asset {}...", normalized_asset_path);
        TimeMgr timer;
        timer.Mark();
        //using Loader = std::function<Scope<Asset>(ResourceMgr *, const String &,const ImportSetting&)>;
        Path sys_path = ResourceMgr::GetResSysPath(normalized_asset_path);
        auto ext = PathUtils::ToUtf8(sys_path.extension());
        bool is_engine_asset = ext == ".alasset" || ext == ".almap";
        AL_ASSERT(is_engine_asset);
		AssetDocumentHeader header;
		if (!TryLoadAssetDocumentHeader(sys_path,header))
		{
			if (FileManager::Exist(sys_path))
                LOG_ERROR("Load asset {} failed: invalid asset document header (system path: {})",
                          normalized_asset_path, PathUtils::ToUtf8(sys_path));
            return nullptr;
		}
		auto src_type = FindAssetType(header._asset_type);
        auto asset_handler = _asset_handler_registry.Find(src_type);
        if (type == nullptr || src_type == nullptr || !IsTypeCompatible(type, src_type))
        {
            LOG_ERROR("Load asset {} failed with mismatched asset type {} after {}ms", normalized_asset_path,
                      GetAssetTypeName(type), timer.GetElapsedSinceLastMark());
            return nullptr;
        }
        if (asset_handler == nullptr)
        {
            LOG_ERROR("Load asset {} failed because no loader is registered for asset type {} after {}ms",
                      normalized_asset_path, GetAssetTypeName(type), timer.GetElapsedSinceLastMark());
            return nullptr;
        }
        const Guid header_guid(header._guid);
        const auto by_uri = _database.Find(normalized_asset_path);
        const auto by_guid = _database.Find(header_guid);
        if (header_guid.IsEmpty() || (by_uri && (by_uri->_guid != header_guid || by_uri->_type != src_type)) ||
            (by_guid && (by_guid->_uri != normalized_asset_path || by_guid->_type != src_type)))
        {
            LOG_ERROR("ASSET_IDENTITY_CONFLICT: {}", normalized_asset_path);
            return nullptr;
        }
        if (!by_uri)
        {
            AssetRecord record;
            record._guid = header_guid;
            record._uri = normalized_asset_path;
            record._name = header._asset_name;
            record._type = src_type;
            record._domain = GetAssetPathDomain(normalized_asset_path);
            record._dependencies = header._dependencies;
            const auto registered = _database.Register(record);
            if (!registered)
            {
                LOG_ERROR("Load catalog identity: {}: {}", registered._code, registered._message);
                return nullptr;
            }
            IndexSubAssets(record, sys_path);
        }
		if (settings == nullptr)
			settings = &ImportSetting::Default();
		AssetLoadContext load_ctx;
		load_ctx._asset_path = normalized_asset_path;
		load_ctx._resource_mgr = this;
		load_ctx._system_path = sys_path;
		load_ctx._import_setting = settings;
		load_ctx._derived_data_cache = _storage.Cache();
                RuntimeCookedPayload runtime_payload;
                if (GetRuntimeCookedPayload(Guid(header._guid), runtime_payload))
                {
                        load_ctx._runtime_payload_path = runtime_payload._path;
                        load_ctx._runtime_artifact_key = runtime_payload._artifact_key;
                        load_ctx._has_runtime_payload = true;
                }
		if (type == StaticClass<Render::Texture2D>() &&
			dynamic_cast<const TextureImportSetting *>(load_ctx._import_setting) == nullptr)
			load_ctx._import_setting = &TextureImportSetting::Default();

        if (!IsAssetLoaded(normalized_asset_path))
        {
            Scope<Asset> out_asset;
            ++_handler_load_count;
            out_asset = asset_handler->Load(load_ctx);
            if (out_asset != nullptr && RegisterAssetSubAssets(out_asset.get(), true))
            {
                auto &candidate_record = out_asset->CandidateRecord();
                const auto *script = out_asset->As<ScriptAsset>();
                candidate_record._dependencies = script != nullptr ? script->ResourceDependencies() : header._dependencies;
                candidate_record._dependency_state = script != nullptr ? EAssetDependencyState::kComplete : EAssetDependencyState::kUnknown;
                AssetPublishedEvent published_event;
                Asset *registered_asset = RegisterAsset(std::move(out_asset), true, &published_event);
                if (registered_asset == nullptr)
                {
                    return nullptr;
                }
                GetAssetDependencies(registered_asset->GetGuid());
                RegisterAssetSubAssets(registered_asset);
                NotifyAssetPublished(published_event);
                LOG_MODULE_DEBUG(ELogModule::kAsset, "Load asset {} succeed after {} ms", normalized_asset_path,
                                 timer.GetElapsedSinceLastMark());
            }
            else
            LOG_ERROR("Load asset {} failed after {} ms", normalized_asset_path, timer.GetElapsedSinceLastMark());
        }
        else
        {
            if (settings->_is_reimport)
            {
                ++_handler_load_count;
                asset_handler->Load(load_ctx);
                LOG_MODULE_DEBUG(ELogModule::kAsset, "Reload asset {} after {} ms", normalized_asset_path,
                                 timer.GetElapsedSinceLastMark());
            }
        }

		return _global_resources.contains(normalized_asset_path) ? _global_resources[normalized_asset_path] : nullptr;
	}

	Ref<Object> ResourceMgr::LoadSubAsset(const Guid &guid, const Type *requested_type)
    {
        const auto record = _database.Find(guid);
        if (!record || !record->_sub_asset || (requested_type != nullptr && !IsTypeCompatible(requested_type, record->_type)))
            return nullptr;
        auto cached = _sub_assets.find(record->_guid);
        if (cached != _sub_assets.end())
            return cached->second;
        const auto owner = _database.Find(record->_sub_asset->_owner_guid);
        if (!owner)
            return nullptr;
        if (owner->_type == SpriteAtlas::StaticType())
            Load<SpriteAtlas>(owner->_guid);
        else if (IsTypeCompatible(Mesh::StaticType(), owner->_type))
            Load<Mesh>(owner->_guid);
        else
            return nullptr;
        cached = _sub_assets.find(record->_guid);
        return cached != _sub_assets.end() ? cached->second : nullptr;
    }

    bool ResourceMgr::ResolveWritableAssetPath(StringView input, String &asset_uri, Path &system_path, String &error) const
    {
        asset_uri.clear();
        system_path.clear();
        error.clear();
        if (!_project_mounted || _read_only || _is_shutting_down)
        {
            error = "A writable mounted project is required";
            return false;
        }
        if (!input.starts_with("project://") || !TryNormalizeAssetUri(input, asset_uri, EAssetDomain::kProject) ||
            !asset_uri.starts_with("project://") || !TryResolveAssetUri(asset_uri, system_path, EAssetDomain::kProject))
        {
            error = "Expected a project:// asset document URI";
            return false;
        }
        std::error_code ec;
        system_path = fs::absolute(system_path, ec).lexically_normal();
        if (ec)
        {
            error = "Asset path cannot be resolved";
            return false;
        }
        fs::path cursor = system_path.root_path();
        for (const auto &part : system_path.relative_path())
        {
            const WString text = part.wstring();
            if (text.empty() || text.back() == L'.' || text.back() == L' ' ||
                std::any_of(text.begin(), text.end(), [](wchar_t value)
                    { return value < 32 || WStringView(L"<>:\"|?*").find(value) != WStringView::npos; }))
            {
                error = "Asset path contains an invalid Win32 filename component";
                return false;
            }
            WString base = text.substr(0u, text.find(L'.'));
            while (!base.empty() && base.back() == L' ') base.pop_back();
            std::transform(base.begin(), base.end(), base.begin(), [](wchar_t value) { return static_cast<wchar_t>(std::towupper(value)); });
            if (base == L"CON" || base == L"PRN" || base == L"AUX" || base == L"NUL" ||
                (base.size() == 4u && (base.starts_with(L"COM") || base.starts_with(L"LPT")) &&
                 ((base[3] >= L'1' && base[3] <= L'9') || base[3] == L'\u00b9' || base[3] == L'\u00b2' || base[3] == L'\u00b3')))
            {
                error = "Asset path names a reserved Win32 device";
                return false;
            }
            cursor /= part;
            const DWORD attributes = GetFileAttributesW(cursor.c_str());
            if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)
            {
                error = "Writable asset paths must not use reparse aliases";
                return false;
            }
        }
        return true;
    }

    Scope<Asset> ResourceMgr::BuildAssetCandidate(const String &asset_path, const Ref<Object> &object)
    {
        if (object == nullptr || object->GetType() == nullptr)
            return nullptr;
        if (auto *mesh = dynamic_cast<Mesh *>(object.get()))
        {
            String error;
            if (!ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, GetResSysPath(asset_path), error))
            {
                LOG_ERROR("Create asset material identity: {}", error);
                return nullptr;
            }
        }
        Guid guid = Guid::Generate();
        while (_database.Find(guid)) guid = Guid::Generate();
        auto candidate = MakeScope<Asset>(guid, object->GetType(), asset_path);
        candidate->CandidateRecord()._domain = GetAssetPathDomain(asset_path, EAssetDomain::kProject);
        PopulateCreatedAssetMetadata(*candidate, object);
        candidate->MarkDirty();
        return candidate;
    }

    AssetOperationResult ResourceMgr::CommitAssetCandidate(Scope<Asset> candidate, bool save_document)
    {
        if (candidate == nullptr || candidate->_p_obj == nullptr || candidate->Record()._type == nullptr)
            return AssetFailure("asset_candidate_invalid", "A typed runtime object is required");
        String uri, error;
        Path path;
        if (!ResolveWritableAssetPath(candidate->Record()._uri, uri, path, error))
            return AssetFailure("asset_path_invalid", error + ": " + candidate->Record()._uri);
        if (GetAsset(uri) != nullptr)
            return AssetFailure("asset_path_conflict", "An asset already owns " + uri);
        if (!GuidToAssetPath(candidate->GetGuid()).empty())
            return AssetFailure("asset_guid_conflict", "The GUID is already owned by " + GuidToAssetPath(candidate->GetGuid()));
        std::error_code ec;
        if (save_document && (fs::exists(path, ec) || ec))
            return AssetFailure("asset_file_exists", "A document already exists; register its original GUID explicitly: " + uri);
        if (save_document)
        {
            fs::create_directories(path.parent_path(), ec);
            if (ec) return AssetFailure("asset_directory_failed", "Could not create asset directory: " + uri);
            if (!SaveAsset(candidate.get()))
            {
                fs::remove(path, ec);
                return AssetFailure(ec ? "asset_rollback_failed" : "asset_save_failed", "Could not save asset: " + uri);
            }
        }
        if (!RegisterAssetSubAssets(candidate.get(), true))
        {
            if (save_document)
            {
                fs::remove(path, ec);
            }
            return AssetFailure(ec ? "asset_rollback_failed" : "asset_child_identity_invalid", "Subasset candidate validation failed: " + uri);
        }
        if (!SaveAssetDB(EAssetDomain::kProject, candidate.get()))
        {
            if (save_document) fs::remove(path, ec);
            return AssetFailure(ec ? "asset_rollback_failed" : "asset_database_save_failed", "Could not persist asset registration: " + uri);
        }
        AssetPublishedEvent published_event;
        Asset *asset = RegisterAsset(std::move(candidate), false, &published_event);
        if (asset == nullptr)
        {
            const bool restored = SaveAssetDB(EAssetDomain::kProject);
            if (save_document) fs::remove(path, ec);
            return AssetFailure(restored && !ec ? "asset_registration_failed" : "asset_rollback_failed", "Could not publish asset: " + uri);
        }
        AssetDocumentHeader header;
        if (LoadAssetDocumentHeader(path.wstring(), header))
            CommitAssetDependencies(asset->GetGuid(), asset->Record()._type == ScriptAsset::StaticType() && asset->As<ScriptAsset>() != nullptr
                    ? asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies,
                    asset->Record()._type == ScriptAsset::StaticType() ? EAssetDependencyState::kComplete : EAssetDependencyState::kUnknown);
                GetAssetDependencies(asset->GetGuid());
        IndexSubAssets(asset->Record(), path);
        RegisterAssetSubAssets(asset);
        const Guid published_guid = asset->GetGuid();
        NotifyAssetPublished(published_event);
        if (GetAsset(published_guid) != asset)
        {
            return AssetFailure("asset_observer_removed", "The publication observer removed the committed asset: " + uri);
        }
        AssetOperationResult result;
        result._success = true;
        result._asset = asset;
        return result;
    }

    AssetOperationResult ResourceMgr::CreateAndSaveAsset(const String &asset_path, Ref<Object> object)
    {
        String uri, error;
        Path path;
        if (!ResolveWritableAssetPath(asset_path, uri, path, error))
            return AssetFailure("asset_path_invalid", error + ": " + asset_path);
        if (object == nullptr || FindAssetHandler(object->GetType()) == nullptr)
            return AssetFailure("asset_type_unsupported", "No asset handler is registered for the candidate object");
        return CommitAssetCandidate(BuildAssetCandidate(uri, object), true);
    }

    AssetOperationResult ResourceMgr::RegisterAssetDocument(const String &asset_path, const Type *expected_type)
    {
        String uri, error;
        Path path;
        if (!ResolveWritableAssetPath(asset_path, uri, path, error))
            return AssetFailure("asset_path_invalid", error + ": " + asset_path);
        AssetDocumentHeader header;
        if (!LoadAssetDocumentHeader(path.wstring(), header) || header._format_version != kSerializedAssetDocumentVersion || !IsDocumentGuid(header._guid))
            return AssetFailure("asset_header_invalid", "A supported document header with a valid stable GUID is required: " + uri);
        const Type *type = FindAssetType(header._asset_type);
        IAssetHandler *handler = type != nullptr ? FindAssetHandler(type) : nullptr;
        if (handler == nullptr || (expected_type != nullptr && !IsTypeCompatible(expected_type, type)))
            return AssetFailure("asset_type_conflict", "The document type is unsupported or differs from the requested type: " + uri);
        const Guid guid(header._guid);
        if (const String &owner = GuidToAssetPath(guid); !owner.empty() && owner != uri)
            return AssetFailure("asset_guid_conflict", "The document GUID is already owned by " + owner + "; requested " + uri);
        if (Asset *existing = GetAsset(uri))
        {
            if (existing->GetGuid() != guid || existing->Record()._type != type)
                return AssetFailure("asset_path_conflict", "The registered URI and document identity differ: " + uri);
            if (existing->_p_obj == nullptr && Load(uri, nullptr, type) == nullptr)
                return AssetFailure("asset_load_failed", "The registered document could not be loaded: " + uri);
            Asset *current = GetAsset(guid);
            if (current == nullptr || current->Record()._uri != uri || current->Record()._type != type || current->_p_obj == nullptr)
            {
                return AssetFailure("asset_identity_changed", "The registered owner changed during its load notification: " + uri);
            }
            AssetOperationResult result;
            result._success = true;
            result._reused = true;
            result._asset = current;
            return result;
        }
        AssetLoadContext context;
        context._resource_mgr = this;
        context._asset_path = uri;
        context._system_path = path;
        context._import_setting = GetImportSetting(uri);
        context._derived_data_cache = _storage.Cache();
        ++_handler_load_count;
        auto candidate = handler->Load(context);
        if (candidate == nullptr || candidate->GetGuid() != guid || candidate->Record()._type != type)
            return AssetFailure("asset_load_failed", "The handler did not produce the declared candidate identity: " + uri);
        candidate->MarkSaved(candidate->GetRevision());
        return CommitAssetCandidate(std::move(candidate), false);
    }

    Asset *ResourceMgr::CreateAsset(const String &asset_path, Ref<Object> obj, bool overwrite, StringView source_reference)
    {
        if (obj == nullptr || obj->GetType() == nullptr)
            return nullptr;
        const String normalized_asset_path = NormalizeAssetPath(asset_path);
        if (normalized_asset_path.empty())
            return nullptr;
        Guid guid = Guid::EmptyGuid();
        {
            std::lock_guard asset_lock(_asset_db_mutex);
            if (const auto existing = _database.Find(normalized_asset_path))
            {
                if (!overwrite) return nullptr;
                guid = existing->_guid;
            }
        }
        if (guid.IsEmpty())
        {
            do
            {
                guid = Guid::Generate();
            }
            while (_database.Find(guid));
        }
        if (auto *mesh = dynamic_cast<Mesh *>(obj.get()))
        {
            String error;
            if (!ResolveEmbeddedMaterialIdentitiesForDocument(*mesh, Path(GetResSysPath(normalized_asset_path)), error))
            {
                LOG_ERROR("CreateAsset material identity: {}", error);
                return nullptr;
            }
        }
        auto candidate = MakeScope<Asset>(guid, obj->GetType(), normalized_asset_path);
        candidate->CandidateRecord()._domain = GetAssetPathDomain(normalized_asset_path, EAssetDomain::kProject);
        PopulateCreatedAssetMetadata(*candidate, obj);
        candidate->CandidateRecord()._source_reference = source_reference;
        AssetPublishedEvent published_event;
        Asset *registered = RegisterAsset(std::move(candidate), overwrite, &published_event);
        if (registered == nullptr)
            return nullptr;
        RegisterAssetSubAssets(registered);
        registered->MarkDirty();
        s_pending_save_assets.push(registered);
        const Guid published_guid = registered->GetGuid();
        NotifyAssetPublished(published_event);
        return GetAsset(published_guid);
    }

    bool ResourceMgr::DeleteAsset(Asset *asset)
    {
        if (asset == nullptr || !ExistInAssetDB(asset))
        {
            return false;
        }
        return DeleteAssetPath(asset->Record()._uri, false);
    }

    bool ResourceMgr::DeleteAssetDirectory(StringView asset_uri)
    {
        return DeleteAssetPath(asset_uri, true);
    }

	bool ResourceMgr::ExistInAssetDB(const Asset *asset) const
    {
        return asset != nullptr && _database.Find(asset->GetGuid()).has_value();
    }

	bool ResourceMgr::ExistInAssetDB(const String &asset_path) const
    {
        return _database.Find(NormalizeAssetPath(asset_path)).has_value();
    }

	AssetPath ResourceMgr::GetAssetPath(Object *obj) const
    {
        const auto guid = GetAssetGuid(obj);
        return guid.IsEmpty() ? String{} : GuidToAssetPath(guid);
    }

	const Guid &ResourceMgr::GetAssetGuid(Object *obj) const
	{
		if (obj == nullptr)
			return Guid::EmptyGuid();
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (auto runtime = _runtime_resource_objects.find(obj->ID()); runtime != _runtime_resource_objects.end())
                return runtime->second;
        }
		if (_object_to_asset.contains(obj->ID()))
		{
			return _object_to_asset.at(obj->ID())->GetGuid();
		}
		auto sub_asset_guid = _sub_asset_guids.find(obj);
		if (sub_asset_guid != _sub_asset_guids.end())
			return sub_asset_guid->second;
		return Guid::EmptyGuid();
	}

	AssetPath ResourceMgr::GuidToAssetPath(const Guid &guid) const
    {
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (const auto runtime = _runtime_resources.find(guid); runtime != _runtime_resources.end())
                return runtime->second._id;
        }
        auto record = _database.Find(guid);
        if (record && record->_sub_asset)
            record = _database.Find(record->_sub_asset->_owner_guid);
        return record ? record->_uri : String{};
    }



    Asset *ResourceMgr::GetAsset(const Guid &guid) const
    {
        const auto record = _database.Find(guid);
        if (!record || record->_sub_asset)
            return nullptr;
        const auto existing = _loaded_assets.find(record->_guid);
        if (existing != _loaded_assets.end())
            return existing->second.get();
        auto adapter = MakeScope<Asset>(record->_guid, record->_type, record->_uri);
        adapter->BindDatabase(const_cast<AssetDatabase *>(&_database));
        auto *result = adapter.get();
        _loaded_assets.emplace(record->_guid, std::move(adapter));
        return result;
    }

    Asset *ResourceMgr::GetAsset(StringView asset_uri) const
    {
        String key;
        if (!TryNormalizeAssetUri(asset_uri, key))
            return nullptr;
        const auto record = _database.Find(key);
        return record ? GetAsset(record->_guid) : nullptr;
    }

    namespace
    {
        String ResolveAuthoringSource(const AssetStorage &storage, StringView owner_uri, const String &source)
        {
            if (source.empty())
            {
                return {};
            }
            if (PathUtils::IsSystemPath(source))
            {
                const String uri = storage.GetUri(PathUtils::FromUtf8(source));
                return uri.empty() ? source : uri;
            }
            String normalized_source = source;
            std::replace(normalized_source.begin(), normalized_source.end(), '\\', '/');
            const String logical = normalized_source.find('/') != String::npos
                ? normalized_source : String(owner_uri.substr(0u, owner_uri.find_last_of('/') + 1u)) + normalized_source;
            String validated;
            String canonical;
            return AssetStorage::NormalizeUri(logical, validated, AssetStorage::GetDomain(owner_uri)) &&
                   PathUtils::NormalizeLogicalAssetUri(validated, canonical) ? canonical : String{};
        }

        struct AuthoringDocumentMove
        {
            AssetRecord _before;
            AssetRecord _after;
            Path _before_path;
            Path _after_path;
            String _before_bytes;
            String _after_bytes;
            String _source_key;
            String _source_uri;
            bool _written = false;
        };

        bool ReadAuthoringDocument(const AssetStorage &storage, const AssetRecord &record, AuthoringDocumentMove &document)
        {
            document._before = record;
            document._after = record;
            document._before_path = storage.ResolvePath(record._uri);
            document._after_path = document._before_path;
            std::ifstream input(document._before_path, std::ios::binary);
            if (!input)
            {
                return false;
            }
            document._before_bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
            if (input.bad())
            {
                return false;
            }
            rapidjson::Document json;
            json.Parse<rapidjson::kParseValidateEncodingFlag>(document._before_bytes.data(), document._before_bytes.size());
            if (json.HasParseError() || !json.IsObject())
            {
                return false;
            }
            for (const char *key : {"_file", "_source_file"})
            {
                const auto field = json.FindMember(key);
                if (field != json.MemberEnd() && field->value.IsString())
                {
                    const String source(field->value.GetString(), field->value.GetStringLength());
                    document._source_key = key;
                    document._source_uri = ResolveAuthoringSource(storage, record._uri, source);
                    if (!source.empty() && document._source_uri.empty())
                    {
                        return false;
                    }
                    break;
                }
            }
            return true;
        }

        bool RewriteAuthoringDocument(AuthoringDocumentMove &document, const String &source_uri)
        {
            rapidjson::Document json;
            json.Parse<rapidjson::kParseValidateEncodingFlag>(document._before_bytes.data(), document._before_bytes.size());
            if (json.HasParseError() || !json.IsObject())
            {
                return false;
            }
            bool changed = false;
            if (document._after._name != document._before._name && json.HasMember("_header") && json["_header"].IsObject())
            {
                auto &header = json["_header"];
                if (header.HasMember("_asset_name"))
                {
                    header["_asset_name"].SetString(document._after._name.c_str(), static_cast<rapidjson::SizeType>(document._after._name.size()),
                                                   json.GetAllocator());
                    changed = true;
                }
            }
            if (!document._source_key.empty() && !source_uri.empty())
            {
                auto &field = json[document._source_key.c_str()];
                const String original(field.GetString(), field.GetStringLength());
                const String stored_source = MakeStoredExternalAssetPath(source_uri, document._after._uri);
                if (original != stored_source)
                {
                    field.SetString(stored_source.c_str(), static_cast<rapidjson::SizeType>(stored_source.size()), json.GetAllocator());
                    changed = true;
                }
                document._after._source_reference = source_uri;
            }
            if (changed)
            {
                rapidjson::StringBuffer buffer;
                rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
                json.Accept(writer);
                document._after_bytes.assign(buffer.GetString(), buffer.GetSize());
            }
            return true;
        }
    }

    bool ResourceMgr::RenameAsset(Asset *asset, const String &new_name)
    {
        if (asset == nullptr || new_name.empty() || new_name == "." || new_name == ".." || new_name.find_first_of("\\/:*?\"<>|") != String::npos)
        {
            return false;
        }
        const auto record = asset->Record();
        const Path filename = PathUtils::FromUtf8(record._uri.substr(record._uri.find_last_of('/') + 1u));
        return MoveAsset(asset, record._uri.substr(0u, record._uri.find_last_of('/') + 1u) + new_name + PathUtils::ToUtf8(filename.extension()));
    }

    bool ResourceMgr::MoveAsset(Asset *asset, const String &new_asset_path)
    {
        if (asset == nullptr)
        {
            return false;
        }
        const auto owner = _loaded_assets.find(asset->GetGuid());
        if (owner == _loaded_assets.end() || owner->second.get() != asset)
        {
            return false;
        }
        return MoveAssetPath(asset->Record()._uri, new_asset_path, false);
    }

    bool ResourceMgr::MoveAssetDirectory(StringView source_uri, StringView target_uri)
    {
        return MoveAssetPath(source_uri, target_uri, true);
    }

    bool ResourceMgr::MoveAssetPath(StringView source_uri, StringView target_uri, bool directory)
    {
        String old_uri;
        String new_uri;
        String error;
        Path old_path;
        Path new_path;
        if (!ResolveWritableAssetPath(source_uri, old_uri, old_path, error) || !ResolveWritableAssetPath(target_uri, new_uri, new_path, error))
        {
            LOG_WARNING("Asset move rejected: {}", error);
            return false;
        }
        if (old_uri == new_uri)
        {
            return true;
        }
        while (old_uri.ends_with('/'))
        {
            old_uri.pop_back();
        }
        while (new_uri.ends_with('/'))
        {
            new_uri.pop_back();
        }
        const String old_prefix = old_uri + "/";
        const String new_prefix = new_uri + "/";
        std::error_code fs_error;
        if (old_uri == "project:" || new_uri == "project:" || new_uri.starts_with(old_prefix) ||
            (directory ? !fs::is_directory(old_path, fs_error) : !fs::is_regular_file(old_path, fs_error)) || fs_error ||
            fs::exists(new_path, fs_error) || fs_error || !fs::is_directory(new_path.parent_path(), fs_error) || fs_error)
        {
            return false;
        }
        Vector<AuthoringDocumentMove> documents;
        Vector<Guid> moved_guids;
        for (const auto &record : _database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
            {
                continue;
            }
            AuthoringDocumentMove document;
            if (!ReadAuthoringDocument(_storage, record, document))
            {
                LOG_WARNING("Asset move cannot validate source references in {}", record._uri);
                return false;
            }
            const bool moving = directory ? record._uri.starts_with(old_prefix) : record._uri == old_uri;
            if (moving)
            {
                document._after._uri = directory ? new_prefix + record._uri.substr(old_prefix.size()) : new_uri;
                document._after_path = _storage.ResolvePath(document._after._uri);
                if (!directory && PathUtils::GetFileName(record._uri, true) != PathUtils::GetFileName(new_uri, true))
                {
                    document._after._name = PathUtils::GetFileName(new_uri);
                }
                if (_database.Find(document._after._uri).has_value() || _global_resources.contains(document._after._uri))
                {
                    return false;
                }
                moved_guids.push_back(record._guid);
            }
            documents.push_back(std::move(document));
        }
        if (!directory && moved_guids.size() != 1u)
        {
            return false;
        }
        Path old_sidecar;
        Path new_sidecar;
        if (!directory)
        {
            const String sidecar_uri = old_uri + ".almesh";
            const auto owner = std::find_if(documents.begin(), documents.end(), [&](const auto &doc) { return doc._before._uri == old_uri; });
            const bool shared = std::any_of(documents.begin(), documents.end(), [&](const auto &doc)
            {
                return doc._before._uri != old_uri && doc._source_uri == sidecar_uri;
            });
            if (owner != documents.end() && owner->_source_uri == sidecar_uri && !shared)
            {
                String checked;
                if (!ResolveWritableAssetPath(sidecar_uri, checked, old_sidecar, error) ||
                    !ResolveWritableAssetPath(new_uri + ".almesh", checked, new_sidecar, error) ||
                    !fs::is_regular_file(old_sidecar, fs_error) || fs_error || fs::exists(new_sidecar, fs_error) || fs_error)
                {
                    return false;
                }
            }
        }
        for (auto &document : documents)
        {
            const bool moving = document._before._uri != document._after._uri;
            String source = document._source_uri;
            if (directory && source.starts_with(old_prefix))
            {
                source = new_prefix + source.substr(old_prefix.size());
            }
            else if (!old_sidecar.empty() && source == old_uri + ".almesh")
            {
                source = new_uri + ".almesh";
            }
            if ((moving || source != document._source_uri) && !RewriteAuthoringDocument(document, source))
            {
                return false;
            }
        }
        fs::rename(old_path, new_path, fs_error);
        if (fs_error)
        {
            LOG_WARNING("Asset move failed: {}", fs_error.message());
            return false;
        }
        bool sidecar_moved = false;
        if (!old_sidecar.empty())
        {
            fs::rename(old_sidecar, new_sidecar, fs_error);
            sidecar_moved = !fs_error;
        }
        bool committed = old_sidecar.empty() || sidecar_moved;
        Vector<AssetRecord> updated;
        for (auto &document : documents)
        {
            if (!committed)
            {
                break;
            }
            if (!document._after_bytes.empty())
            {
                committed = SaveAssetTextAtomically(document._after_bytes, document._after_path);
                document._written = committed;
            }
            if (committed && (document._before._uri != document._after._uri || !document._after_bytes.empty()))
            {
                const auto result = _database.Update(document._after);
                committed = result._success;
                if (committed)
                {
                    updated.push_back(document._before);
                }
            }
        }
        committed = committed && SaveAssetDB(EAssetDomain::kProject);
        if (!committed)
        {
            bool restored = true;
            for (const auto &record : updated)
            {
                restored = _database.Update(record)._success && restored;
            }
            for (const auto &document : documents)
            {
                if (document._written)
                {
                    restored = SaveAssetTextAtomically(document._before_bytes, document._after_path) && restored;
                }
            }
            if (sidecar_moved)
            {
                fs::rename(new_sidecar, old_sidecar, fs_error);
                restored = !fs_error && restored;
            }
            fs::rename(new_path, old_path, fs_error);
            restored = !fs_error && restored;
            LOG_ERROR("Asset move failed; rollback {}. source={} target={}", restored ? "completed" : "INCOMPLETE", old_uri, new_uri);
            return false;
        }
        {
            std::lock_guard asset_lock(_asset_db_mutex);
            for (const auto &document : documents)
            {
                const auto source_owner = _loaded_assets.find(document._before._guid);
                if (source_owner != _loaded_assets.end() && source_owner->second->_p_obj &&
                    document._source_uri != document._after._source_reference && !document._after._source_reference.empty())
                {
                    if (auto *script = dynamic_cast<ScriptAsset *>(source_owner->second->_p_obj.get()))
                    {
                        script->SourceFile(document._after._source_reference);
                    }
                    if (auto *audio = dynamic_cast<AudioClip *>(source_owner->second->_p_obj.get()))
                    {
                        audio->_runtime_path = PathUtils::ToUtf8(_storage.ResolvePath(document._after._source_reference));
                    }
                }
                if (document._before._uri == document._after._uri)
                {
                    continue;
                }
                auto node = _global_resources.extract(document._before._uri);
                if (!node.empty())
                {
                    node.key() = document._after._uri;
                    _global_resources.insert(std::move(node));
                }
                const auto loaded = _loaded_assets.find(document._before._guid);
                if (loaded != _loaded_assets.end() && loaded->second->_p_obj && document._before._name != document._after._name)
                {
                    loaded->second->_p_obj->Name(document._after._name);
                }
            }
            RebuildResourceLookups();
        }
        return true;
    }

    bool ResourceMgr::DeleteAssetPath(StringView source_uri, bool directory)
    {
        String uri;
        String error;
        Path path;
        if (!ResolveWritableAssetPath(source_uri, uri, path, error))
        {
            LOG_WARNING("Asset delete rejected: {}", error);
            return false;
        }
        String canonical;
        if (!PathUtils::NormalizeLogicalAssetUri(uri, canonical) || canonical == "project://")
        {
            return false;
        }
        uri = std::move(canonical);
        while (uri.ends_with('/'))
        {
            uri.pop_back();
        }
        const String prefix = uri + "/";
        Vector<Guid> removed_guids;
        Vector<AuthoringDocumentMove> documents;
        for (const auto &record : _database.Query(AssetQuery{EAssetDomain::kProject}))
        {
            if (record._sub_asset)
            {
                continue;
            }
            const bool removing = directory ? record._uri.starts_with(prefix) : record._uri == uri;
            if (removing)
            {
                removed_guids.push_back(record._guid);
            }
            AuthoringDocumentMove document;
            if (ReadAuthoringDocument(_storage, record, document))
            {
                documents.push_back(std::move(document));
            }
            else if (!removing)
            {
                LOG_WARNING("Asset delete cannot validate source references in {}", record._uri);
                return false;
            }
        }
        if (!directory && removed_guids.size() != 1u)
        {
            return false;
        }
        Path sidecar;
        for (const auto &document : documents)
        {
            const bool removing = std::find(removed_guids.begin(), removed_guids.end(), document._before._guid) != removed_guids.end();
            if (!removing && directory && document._source_uri.starts_with(prefix))
            {
                LOG_WARNING("Asset delete refused: {} still references source {}", document._before._uri, document._source_uri);
                return false;
            }
            if (removing && !directory && document._source_uri == uri + ".almesh")
            {
                const bool shared = std::any_of(documents.begin(), documents.end(), [&](const auto &other)
                {
                    return other._before._guid != document._before._guid && other._source_uri == document._source_uri;
                });
                if (!shared)
                {
                    String checked;
                    if (!ResolveWritableAssetPath(document._source_uri, checked, sidecar, error))
                    {
                        return false;
                    }
                }
            }
        }
        std::error_code fs_error;
        const bool exists = fs::exists(path, fs_error);
        if (fs_error || (exists && (directory ? !fs::is_directory(path, fs_error) : !fs::is_regular_file(path, fs_error))) || fs_error)
        {
            return false;
        }
        Path staged = path;
        staged += Path(".deleted-" + Guid::Generate().ToString());
        Path staged_sidecar = sidecar;
        if (!sidecar.empty())
        {
            staged_sidecar += Path(".deleted-" + Guid::Generate().ToString());
        }
        bool staged_document = false;
        bool staged_source = false;
        if (exists)
        {
            fs::rename(path, staged, fs_error);
            if (fs_error)
            {
                return false;
            }
            staged_document = true;
        }
        if (!sidecar.empty() && fs::exists(sidecar, fs_error) && !fs_error)
        {
            fs::rename(sidecar, staged_sidecar, fs_error);
            staged_source = !fs_error;
        }
        const bool saved = !fs_error && SaveAssetDB(EAssetDomain::kProject, nullptr, removed_guids);
        if (!saved)
        {
            bool restored = true;
            if (staged_source)
            {
                fs::rename(staged_sidecar, sidecar, fs_error);
                restored = !fs_error;
            }
            if (staged_document)
            {
                fs::rename(staged, path, fs_error);
                restored = !fs_error && restored;
            }
            LOG_ERROR("Asset delete failed; rollback {}. source={}", restored ? "completed" : "INCOMPLETE", uri);
            return false;
        }
        for (const Guid &guid : removed_guids)
        {
            if (Asset *asset = GetAsset(guid))
            {
                UnRegisterAsset(asset);
            }
            if (_storage.Cache() == nullptr || !_storage.Cache()->RemoveArtifacts(guid))
            {
                _pending_artifact_cleanup_guids.push(guid);
            }
        }
        if (staged_source)
        {
            fs::remove(staged_sidecar, fs_error);
            if (fs_error)
            {
                LOG_ERROR("Asset delete committed; staged sidecar cleanup failed at {}: {}", PathUtils::ToUtf8(staged_sidecar), fs_error.message());
            }
        }
        if (staged_document)
        {
            if (directory)
            {
                fs::remove_all(staged, fs_error);
            }
            else
            {
                fs::remove(staged, fs_error);
            }
            if (fs_error)
            {
                LOG_ERROR("Asset delete committed; staged file cleanup failed at {}: {}", PathUtils::ToUtf8(staged), fs_error.message());
            }
        }
        return true;
    }

	void ResourceMgr::RemoveFromAssetDB(const Asset *asset)
    {
        if (asset != nullptr)
            UnRegisterAsset(const_cast<Asset *>(asset));
    }

	bool ResourceMgr::IsAssetLoaded(const String &asset_path) const
	{
		const String normalized_asset_path = NormalizeAssetPath(asset_path);
		if (ExistInAssetDB(normalized_asset_path))
		{
			return _global_resources.contains(normalized_asset_path);
		}
		return false;
	}

	void ResourceMgr::LoadAssetDB(const AssetMount& domain)
	{
		JsonArchive ar;
		ar.Load(domain._database_path);
		if (!ar.IsLoaded())
		{
			LOG_ERROR("Load asset_db with path: {} failed!", PathUtils::ToUtf8(domain._database_path));
			return;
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
            const auto result = _database.Register(record);
            if (!result)
            {
                LOG_ERROR("LoadAssetDB: {}: {} uri={}", result._code, result._message, asset_path);
                continue;
            }
            _asset_registry.GetOrCreateHandle<Object>(record._guid);
            IndexSubAssets(record, GetResSysPath(record._uri));
		}
		ar.EndArray();
		ar.EndObject();
	}


	void ResourceMgr::LoadRuntimeManifest(const Path &manifest_path)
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

	void ResourceMgr::RegisterRuntimeManifest(const Build::PackageManifest &manifest, const Path &data_root)
	{
		TimeMgr manifest_setup_timer;
		manifest_setup_timer.MarkLocal();
        if (!manifest._pso_recipe_warning.empty())
            LOG_WARNING("Optional packaged PSO Recipe ignored: {}", manifest._pso_recipe_warning);
        if (!_cpu_only && manifest._has_pso_recipe)
            Render::GraphicsPipelineStateMgr::Get().LoadPackageRecipes(
                Build::PackageManifestReader::ResolveDataPath(data_root, manifest._pso_recipe._file._path));
		Render::ShaderArtifactCache::Get().ConfigurePackage(manifest, data_root);
		LOG_INFO("[StartupTiming] ResourceMgr stage=manifest_setup ms={}",
				 manifest_setup_timer.GetElapsedSinceLastLocalMark());
		TimeMgr manifest_records_timer;
		manifest_records_timer.MarkLocal();
		_storage.ClearCookedPayloads();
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
            const auto registered = _database.Register(metadata);
            if (!registered)
                throw std::runtime_error("RUNTIME_MANIFEST_IDENTITY_CONFLICT: " + registered._message);
            _asset_registry.GetOrCreateHandle<Object>(record._guid);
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
						_storage.SetCookedPayload(record._guid, std::move(payload));
				}
			}
            IndexSubAssets(metadata, GetResSysPath(metadata._uri));
		}
        for (const auto &child : manifest._sub_assets)
        {
            const auto record = _database.Find(child._guid);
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
void ResourceMgr::IndexSubAssets(const AssetRecord &owner, const Path &system_path)
    {
        SubAssetExtraction extracted;
        if (owner._type == SpriteAtlas::StaticType())
        {
            SpriteAtlasAssetDocument document;
            if (!LoadAssetDocument(system_path, document))
                return;
            extracted = ExtractSpriteAtlasSubAssets(owner._guid, document);
        }
        else if (IsTypeCompatible(Mesh::StaticType(), owner._type))
        {
            MeshAssetDocument document;
            if (!LoadAssetDocument(system_path, document))
                return;
            extracted = ExtractMeshSubAssets(owner._guid, document);
        }
        else
            return;
        if (extracted._missing_embedded_manifest)
            LOG_WARNING("EMBEDDED_MATERIAL_MANIFEST_MISSING: {}", owner._uri);
        for (const auto &error : extracted._errors)
            LOG_ERROR("SUB_ASSET_MANIFEST_INVALID: {}: {}", owner._uri, error);
        if (!extracted._errors.empty())
        {
            _database.SetDependencies(owner._guid, owner._dependencies, EAssetDependencyState::kError, extracted._errors.front());
            return;
        }
        // Validate every identity before changing the existing child set.
        for (const auto &child : extracted._sub_assets)
        {
            const auto previous = _database.Find(child._guid);
            const Type *type = FindAssetType(child._type);
            if (previous && (!previous->_sub_asset || previous->_sub_asset->_owner_guid != owner._guid ||
                             previous->_sub_asset->_local_id != child._local_id || previous->_type != type))
            {
                LOG_ERROR("SUB_ASSET_IDENTITY_CONFLICT: {}", child._guid.ToString());
                return;
            }
            for (const auto &alias : child._legacy_aliases)
            {
                const auto aliased = _database.Find(alias);
                if (aliased && aliased->_guid != child._guid)
                {
                    LOG_ERROR("SUB_ASSET_ALIAS_CONFLICT: {}", alias.ToString());
                    return;
                }
            }
        }
        std::set<Guid> retained;
        for (const auto &child : extracted._sub_assets)
        {
            AssetRecord record;
            record._guid = child._guid;
            record._name = child._name;
            record._type = FindAssetType(child._type);
            record._domain = owner._domain;
            record._sub_asset = Ailu::SubAssetLocation{owner._guid, child._local_id};
            record._dependencies = {{owner._guid, EAssetDependencyType::kRuntime}};
            record._dependency_state = EAssetDependencyState::kComplete;
            const auto result = _database.Find(record._guid) ? _database.Update(record) : _database.Register(record);
            if (!result)
            {
                LOG_ERROR("IndexSubAssets: {}: {}", result._code, result._message);
                return;
            }
            retained.insert(record._guid);
            for (const auto &alias : child._legacy_aliases)
            {
                if (alias != record._guid)
                {
                    const auto alias_result = _database.RegisterAlias(alias, record._guid, owner._guid, record._type);
                    if (!alias_result)
                        LOG_ERROR("IndexSubAssets: {}: {}", alias_result._code, alias_result._message);
                }
            }
        }
        for (const auto &guid : _database.Children(owner._guid))
        {
            if (!retained.contains(guid))
                UnregisterSubAsset(guid);
        }
    }

	bool ResourceMgr::RegisterAssetSubAssets(Asset *owner, bool validate_only)
    {
        if (owner == nullptr || owner->_p_obj == nullptr)
            return true;
        if (auto *atlas = dynamic_cast<SpriteAtlas *>(owner->_p_obj.get()))
        {
            const AssetRecord owner_record = owner->Record();
            const Path path = GetResSysPath(owner_record._uri);
            SpriteAtlasAssetDocument document;
            if (!LoadAssetDocument(path, document) || Guid(document._header._guid) != owner->GetGuid() ||
                document._sprites.size() != atlas->Sprites().size())
            {
                LOG_ERROR("Sprite atlas document/payload identity mismatch: {}", owner_record._uri);
                return false;
            }
            const auto extracted = ExtractSpriteAtlasSubAssets(owner->GetGuid(), document);
            if (!extracted._errors.empty() || extracted._sub_assets.size() != atlas->Sprites().size())
            {
                LOG_ERROR("Sprite atlas child identity validation failed: {}", owner_record._uri);
                return false;
            }
            std::set<Guid> child_guids;
            for (size_t index = 0u; index < extracted._sub_assets.size(); ++index)
            {
                const auto &child = extracted._sub_assets[index];
                const auto &sprite = atlas->Sprites()[index];
                const auto existing = _database.Find(child._guid);
                if (!child_guids.insert(child._guid).second || sprite == nullptr || sprite->Name() != child._name || (existing &&
                    (!existing->_sub_asset || existing->_sub_asset->_owner_guid != owner->GetGuid() ||
                     existing->_sub_asset->_local_id != child._local_id || existing->_type != Sprite::StaticType())))
                {
                    LOG_ERROR("Sprite atlas child locator/payload conflict: {}", owner_record._uri);
                    return false;
                }
            }
            if (validate_only)
            {
                return true;
            }
            IndexSubAssets(owner_record, path);
            for (const auto &child : extracted._sub_assets)
            {
                const auto indexed = _database.Find(child._guid);
                if (!indexed || !indexed->_sub_asset || indexed->_sub_asset->_owner_guid != owner->GetGuid())
                {
                    return false;
                }
            }
            ReleaseSubAssetPayloads(owner->GetGuid());
            for (size_t index = 0u; index < extracted._sub_assets.size(); ++index)
            {
                const auto &child = extracted._sub_assets[index];
                RegisterSubAsset(owner, child._guid, atlas->Sprites()[index], child._name);
            }
            return true;
        }
        if (validate_only)
        {
            return true;
        }
        ReleaseSubAssetPayloads(owner->GetGuid());
        auto *mesh = dynamic_cast<Mesh *>(owner->_p_obj.get());
        if (mesh == nullptr || mesh->GetCacheMaterials().empty())
            return true;
        CreateAndRegisterEmbeddedMaterial(mesh);
        MeshAssetDocument document;
        const auto &cached = mesh->GetCacheMaterials();
        for (u32 index = 0u; index < cached.size(); ++index)
        {
            const auto &material = cached[index];
            auto &entry = document._embedded_materials.emplace_back();
            entry._local_id = GetEmbeddedMaterialKey(material);
            entry._name = material._name;
            entry._slot = static_cast<u16>(index);
            entry._legacy_slots = material._legacy_slots;
            if (material._local_id.empty())
                entry._legacy_slots.push_back(static_cast<u16>(index));
        }
        document._material_identity_version = 1u;
        const auto extracted = ExtractMeshSubAssets(owner->GetGuid(), document);
        for (const auto &entry : extracted._sub_assets)
        {
            const auto material = GetEmbeddedMaterial(mesh, entry._slot);
            if (material == nullptr)
                continue;
            if (!_database.Find(entry._guid))
            {
                AssetRecord record;
                record._guid = entry._guid;
                record._name = entry._name;
                record._type = Material::StaticType();
                record._domain = owner->Record()._domain;
                record._sub_asset = Ailu::SubAssetLocation{owner->GetGuid(), entry._local_id};
                record._dependencies = {{owner->GetGuid(), EAssetDependencyType::kRuntime}};
                record._dependency_state = EAssetDependencyState::kComplete;
                if (!_database.Register(std::move(record)))
                    continue;
            }
            for (const auto &alias : entry._legacy_aliases)
            {
                if (alias != entry._guid)
                    _database.RegisterAlias(alias, entry._guid, owner->GetGuid(), Material::StaticType());
            }
            RegisterSubAsset(owner, entry._guid, material, entry._name);
        }
        return true;
    }

	bool ResourceMgr::SaveAssetDB(EAssetDomain domain, const Asset *pending_asset, std::span<const Guid> excluded_guids)
    {
        const auto *mount = _storage.FindMount(domain);
        if (mount == nullptr || _storage.IsReadOnly(domain))
        {
            return false;
        }
        Vector<AssetRecord> records;
        for (auto record : _database.Query(AssetQuery{domain}))
        {
            if (!record._sub_asset && (pending_asset == nullptr || record._guid != pending_asset->GetGuid()) &&
                std::find(excluded_guids.begin(), excluded_guids.end(), record._guid) == excluded_guids.end())
                records.emplace_back(std::move(record));
        }
        if (pending_asset != nullptr)
        {
            const auto record = pending_asset->Record();
            if (record._domain != domain || record._sub_asset)
                return false;
            records.push_back(record);
        }
        std::sort(records.begin(), records.end(), [](const AssetRecord &left, const AssetRecord &right) { return left._uri < right._uri; });
        JsonArchive archive;
        archive.BeginObject("assets");
        archive.BeginArray(records.size(), FStructedArchive::EStructedDataType::kStruct);
        for (size_t index = 0u; index < records.size(); ++index)
        {
            const auto &record = records[index];
            archive.BeginObject(std::to_string(index));
            archive.BeginObject("guid");
            archive.WriteString(record._guid.ToString());
            archive.EndObject();
            archive.BeginObject("path");
            archive.WriteString(record._uri);
            archive.EndObject();
            archive.BeginObject("type");
            archive.WriteString(record._type ? record._type->FullName() : String{});
            archive.EndObject();
            archive.EndObject();
        }
        archive.EndArray();
        archive.EndObject();
        return SaveAssetArchiveAtomically(archive, mount->_database_path);
    }

	Ref<Material> ResourceMgr::GetEmbeddedMaterial(Mesh *mesh, u16 slot)
	{
		auto id = std::format("EmbeddedMaterial/{}/{}", mesh->Name(), slot);
		if (auto it = _global_resources.find(id); it != _global_resources.end())
		{
			return std::dynamic_pointer_cast<Material>(it->second);
		}
		return nullptr;
	}

	void ResourceMgr::CreateAndRegisterEmbeddedMaterial(Mesh *mesh)
	{
		CreateAndRegisterEmbeddedMaterial(mesh, {});
	}

	void ResourceMgr::CreateAndRegisterEmbeddedMaterial(Mesh *mesh, std::span<const Guid> slot_material_assets)
	{
		if (mesh->GetCacheMaterials().empty())
			return;

		std::unordered_map<String, Ref<Material>> materials_by_key;
		u16 index = 0u;
		for (const auto &material_info : mesh->GetCacheMaterials())
		{
			// 优先使用导入时按槽位生成的材质资产，缺失时才用导入信息现造一个
			if (index < slot_material_assets.size() && !slot_material_assets[index].IsEmpty())
			{
				Ref<Material> slot_material = GetRef<Material>(slot_material_assets[index]);
				if (slot_material == nullptr)
					slot_material = Load<Material>(slot_material_assets[index]);
				if (slot_material != nullptr)
				{
					CacheResource(std::format("EmbeddedMaterial/{}/{}", mesh->Name(), index), slot_material,
									 true);
					++index;
					continue;
				}
			}

			const String material_key = GetEmbeddedMaterialKey(material_info);
			Ref<Material> material;
			if (auto existing = materials_by_key.find(material_key); existing != materials_by_key.end())
			{
				material = existing->second;
			}
			else
			{
				material = GetEmbeddedMaterial(mesh, index);
				if (material == nullptr)
				{
					material = Material::CreateStandard("MAT_" + material_info._name + "_embedded");
					for (u8 texture_index = 0u; texture_index < 3u; ++texture_index)
					{
						if (material_info._textures[texture_index].empty())
							continue;

						const String tex_file_name = PathUtils::GetFileName(material_info._textures[texture_index]);
						const auto asset_path = std::format("EmbeddedMaterial/{}/{}/{}", mesh->Name(), index,
							tex_file_name);
						auto tex = GetRef<Texture2D>(asset_path);
						if (!tex)
						{
							auto setting = TextureImportSetting::Default();
							setting._is_srgb = texture_index != 1u;
							tex = LoadExternalTexture(GetResSysPath(material_info._textures[texture_index]), setting);
							if (tex)
								CacheResource(asset_path, tex);
						}
						if (tex)
						{
							const auto property = texture_index == 0u
								? StandardMaterialProperty::kAlbedo._tex_name
								: texture_index == 1u ? StandardMaterialProperty::kNormal._tex_name
													  : StandardMaterialProperty::kEmission._tex_name;
							material->SetTexture(property, tex.get());
						}
					}
					material->SetVector(StandardMaterialProperty::kAlbedo._value_name, material_info._diffuse);
					material->SetFloat(StandardMaterialProperty::kRoughness._value_name, material_info._roughness);
					material->SetVector(StandardMaterialProperty::kEmission._value_name, material_info._emissive);
				}
				if (material != nullptr)
					materials_by_key.emplace(material_key, material);
			}

			if (material != nullptr)
				CacheResource(std::format("EmbeddedMaterial/{}/{}", mesh->Name(), index), material, true);
			++index;
		}
	}
    Asset *ResourceMgr::RegisterAsset(Scope<Asset> &&asset, bool override, AssetPublishedEvent *deferred_event)
    {
        if (asset == nullptr)
            return nullptr;
        AssetRecord record = asset->Record();
        record._uri = NormalizeAssetPath(record._uri, record._domain);
        record._domain = GetAssetPathDomain(record._uri, record._domain);
        const auto previous = _database.Find(record._guid);
        const auto uri_owner = _database.Find(record._uri);
        if (record._guid.IsEmpty() || record._uri.empty() || (previous && previous->_uri != record._uri) ||
            (uri_owner && uri_owner->_guid != record._guid) || (previous && previous->_type != record._type))
        {
            LOG_ERROR("RegisterAsset: identity_conflict guid={} uri={}", record._guid.ToString(), record._uri);
            return nullptr;
        }
        if (previous && !override)
            return nullptr;
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (_runtime_resources.contains(record._guid) ||
                (asset->_p_obj != nullptr && _runtime_resource_objects.contains(asset->_p_obj->ID())))
                return nullptr;
        }
        // A loader candidate contributes payload metadata; complete dependency edges survive an incomplete candidate.
        if (previous && previous->_dependency_state == EAssetDependencyState::kComplete &&
            record._dependency_state != EAssetDependencyState::kComplete)
        {
            record._dependencies = previous->_dependencies;
            record._dependency_state = previous->_dependency_state;
            record._dependency_error = previous->_dependency_error;
        }
        const auto result = previous ? _database.Update(record) : _database.Register(record);
        if (!result)
        {
            LOG_ERROR("RegisterAsset: {}: {}", result._code, result._message);
            return nullptr;
        }
        if (!previous)
            _database.SetEditState(record._guid, asset->EditState());
        AssetPublishedEvent event;
        bool published = false;
        Ref<Object> retired_object;
        Scope<Asset> retired_candidate;
        {
            std::lock_guard asset_lock(_asset_db_mutex);
            Asset *registered = nullptr;
            const auto existing = _loaded_assets.find(record._guid);
            if (existing != _loaded_assets.end())
            {
                registered = existing->second.get();
                retired_object = std::move(registered->_p_obj);
                registered->CopyFrom(*asset);
                retired_candidate = std::move(asset);
            }
            else
            {
                registered = asset.get();
                registered->BindDatabase(&_database);
                _loaded_assets.emplace(record._guid, std::move(asset));
            }
            if (registered->_p_obj != nullptr)
                _global_resources[record._uri] = registered->_p_obj;
            else
                _global_resources.erase(record._uri);
            RebuildResourceLookups();
            RebuildAssetObjectLookups();
            if (registered->_p_obj == nullptr && retired_object != nullptr)
                _asset_registry.Unregister(record._guid);
            const auto handle = _asset_registry.GetOrCreateHandle<Object>(record._guid);
            _asset_registry.SetDependencies(handle, _database.GetDependencies(record._guid)._dependencies);
            if (registered->_p_obj != nullptr)
                published = _asset_registry.Publish(handle, registered->_p_obj, registered->_artifact_key,
                                                    EAssetUpdateReason::kInitialLoad, 0u, &event);
        }
        if (published)
        {
            if (deferred_event != nullptr)
            {
                *deferred_event = event;
            }
            else
            {
                NotifyAssetPublished(event);
            }
        }
        const auto registered = _loaded_assets.find(record._guid);
        return registered != _loaded_assets.end() ? registered->second.get() : nullptr;
    }

    void ResourceMgr::UnRegisterAsset(Asset *asset)
    {
        if (asset == nullptr)
            return;
        Scope<Asset> retired_asset;
        Vector<Ref<Object>> retired_child_objects;
        {
            std::lock_guard asset_lock(_asset_db_mutex);
            const auto existing = _loaded_assets.find(asset->GetGuid());
            if (existing == _loaded_assets.end() || existing->second.get() != asset)
                return;
            Queue<Asset *> pending;
            while (!s_pending_save_assets.empty())
            {
                Asset *queued = s_pending_save_assets.front();
                s_pending_save_assets.pop();
                if (queued != asset) pending.push(queued);
            }
            s_pending_save_assets.swap(pending);
            const AssetRecord record = asset->Record();
            retired_child_objects = ReleaseSubAssetPayloads(record._guid);
            _global_resources.erase(record._uri);
            for (const auto &child_guid : _database.Children(record._guid))
            {
                _asset_registry.Unregister(child_guid);
            }
            _asset_registry.Unregister(record._guid);
            _database.Unregister(record._guid);
            retired_asset = std::move(existing->second);
            _loaded_assets.erase(existing);
            RebuildResourceLookups();
            RebuildAssetObjectLookups();
        }
    }

    void ResourceMgr::RebuildAssetObjectLookups()
    {
        _object_to_asset.clear();
        for (const auto &[guid, asset] : _loaded_assets)
            if (asset->_p_obj != nullptr)
                _object_to_asset.emplace(asset->_p_obj->ID(), asset.get());
    }

    void ResourceMgr::NotifyAssetPublished(const AssetPublishedEvent &event)
    {
        if (event._new_revision == 0u)
        {
            return;
        }
        try { _asset_registry.NotifyPublished(event); }
        catch (const std::exception &error)
        {
            LOG_ERROR("Asset slot {} publication committed; observer notification failed: {}", event._asset._index, error.what());
        }
        catch (...) { LOG_ERROR("Asset publication committed; observer notification failed with a non-standard exception"); }
    }

    Ref<Object> ResourceMgr::FindRuntimeResource(const Guid &guid) const
    {
        std::shared_lock runtime_lock(_runtime_resources_mutex);
        auto runtime = _runtime_resources.find(guid);
        return runtime == _runtime_resources.end() ? nullptr : runtime->second._object;
    }

    Ref<Object> ResourceMgr::FindRuntimeResource(const String &runtime_id) const
    {
        std::shared_lock runtime_lock(_runtime_resources_mutex);
        auto runtime = _runtime_resource_ids.find(runtime_id);
        return runtime == _runtime_resource_ids.end() ? nullptr : _runtime_resources.at(runtime->second)._object;
    }

    Ref<Object> ResourceMgr::FindRuntimeResource(ObjectId object_id) const
    {
        std::shared_lock runtime_lock(_runtime_resources_mutex);
        auto runtime = _runtime_resource_objects.find(object_id);
        return runtime == _runtime_resource_objects.end() ? nullptr : _runtime_resources.at(runtime->second)._object;
    }

    RuntimeResourceResult ResourceMgr::RegisterRuntimeResource(const String &runtime_id, Ref<Object> obj, const Guid &requested_guid)
    {
        auto failure = [&runtime_id](const char *code, String detail)
        {
            return RuntimeResourceResult{false, Guid::EmptyGuid(), code, runtime_id + ": " + detail};
        };
        if (Application::Instance() != nullptr && !Application::IsMainThread())
            return failure("runtime_wrong_thread", "register on the Application main thread");
        if (_is_shutting_down)
            return failure("runtime_shutting_down", "ResourceMgr is shutting down");
        WString validated;
        if (!runtime_id.starts_with("runtime://") || runtime_id.size() <= 10u || runtime_id.find('\0') != String::npos ||
            !Utf8ToWide(runtime_id, validated) || runtime_id.find_first_of("\\?#") != String::npos ||
            runtime_id.find("..") != String::npos)
            return failure("runtime_invalid_id", "expected a valid UTF-8 runtime://<name> identifier");
        if (obj == nullptr || obj->GetType() == nullptr)
            return failure("runtime_invalid_object", "a typed, shared runtime object is required");
        const Guid guid = requested_guid.IsEmpty() ? Guid::Generate() : requested_guid;
        if (!guid.IsValid())
            return failure("runtime_invalid_guid", "expected a valid GUID or empty auto-generation request");

        // Transients have their own pool, so publishing/releasing them cannot mutate persistent pool indices used by asynchronous loads.
        // Lock order is the existing asset mutex, then runtime mutex; listeners always run after both have been released.
        try
        {
            {
                std::lock_guard asset_lock(_asset_db_mutex);
                std::unique_lock runtime_lock(_runtime_resources_mutex);
                if (_runtime_resource_ids.contains(runtime_id) || _global_resources.contains(runtime_id) || _database.Find(runtime_id).has_value())
                    return failure("runtime_id_conflict", "identifier is already registered; release it before reopening");
                if (_runtime_resource_objects.contains(obj->ID()) || _lut_global_resources.contains(obj->ID()) ||
                    _object_to_asset.contains(obj->ID()) || _sub_asset_guids.contains(obj.get()))
                    return failure("runtime_object_conflict", "object already has a registered identity");
                if (_database.Find(guid).has_value() || _sub_assets.contains(guid) || _runtime_resources.contains(guid))
                    return failure("runtime_guid_conflict", "GUID is already registered");
                _runtime_resources.emplace(guid, RuntimeResourceRecord{runtime_id, obj});
                _runtime_resource_ids.emplace(runtime_id, guid);
                _runtime_resource_objects.emplace(obj->ID(), guid);
            }
            const auto handle = _asset_registry.GetOrCreateHandle<Object>(guid);
            if (!_asset_registry.Publish(handle, obj, {}))
                throw std::runtime_error("AssetRegistry rejected runtime publication");
        }
        catch (const std::exception &error)
        {
            _asset_registry.Unregister(guid);
            std::unique_lock runtime_lock(_runtime_resources_mutex);
            _runtime_resource_objects.erase(obj->ID());
            _runtime_resource_ids.erase(runtime_id);
            _runtime_resources.erase(guid);
            return failure("runtime_publish_failed", error.what());
        }
        return {true, guid, {}, {}};
    }

    bool ResourceMgr::ReleaseRuntimeResource(const Guid &guid)
    {
        if (Application::Instance() != nullptr && !Application::IsMainThread())
            return false;
        std::unique_lock runtime_lock(_runtime_resources_mutex);
        const auto runtime = _runtime_resources.find(guid);
        if (runtime == _runtime_resources.end())
            return false;
        _runtime_resource_ids.erase(runtime->second._id);
        _runtime_resource_objects.erase(runtime->second._object->ID());
        _asset_registry.Unregister(guid);
        Ref<Object> retired_object = std::move(runtime->second._object);
        _runtime_resources.erase(runtime);
        runtime_lock.unlock();
        return true;
    }

	void ResourceMgr::CacheResource(const String &asset_path, Ref<Object> obj, bool override)
	{
        CheckResourceKey(asset_path);

        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (_runtime_resource_ids.contains(asset_path))
                throw std::logic_error("CacheResource: transient ID is owned by RegisterRuntimeResource; release it first: " + asset_path);
        }
		if (obj == nullptr)
			return;
		std::lock_guard<std::mutex> lock(_asset_db_mutex);
		bool exist = _global_resources.contains(asset_path);
		if (exist && override || !exist)
		{
			_global_resources[asset_path] = obj;
			RebuildResourceLookups();
		}
		else
		{
			LOG_WARNING("CacheResource: skip register {}", obj->Name());
		}
	}


	void ResourceMgr::RebuildResourceLookups()
	{
		_lut_global_resources.clear();
		_lut_global_resources_by_type.clear();
		for (auto resource_it = _global_resources.begin(); resource_it != _global_resources.end(); ++resource_it)
		{
			if (resource_it->second == nullptr)
				continue;
			_lut_global_resources.insert_or_assign(resource_it->second->ID(), resource_it);
			const Type *resource_type = resource_it->second->GetType();
			if (resource_type != nullptr)
				_lut_global_resources_by_type[resource_type].push_back(resource_it);
		}
	}

	Ref<void> ResourceMgr::ImportResource(const Path &sys_path, const Path &target_dir, const ImportSetting &setting)
	{
		return ImportResourceImpl(sys_path, target_dir, &setting);
	}
        void ResourceMgr::SubmitTaskSync(ResourceTask task)
        {
                if (!_database.IsOwnerThread())
                {
                    throw std::logic_error("ResourceMgr Catalog task submission requires its owner thread");
                }
                if (_is_shutting_down)
                        return;
                _sync_tasks.push([=]()
                                                 { task(); });
        }

        void ResourceMgr::SubmitTaskSync(ResourceTask task, std::function<void(bool)> callback)
        {
                if (!_database.IsOwnerThread())
                {
                    throw std::logic_error("ResourceMgr Catalog task submission requires its owner thread");
                }
                if (_is_shutting_down)
                        return;
                _sync_tasks.push([=]()
                                                 { callback(task()); });
        }

        Ref<void> ResourceMgr::ImportResourceAsync(const Path &sys_path, const Path &target_dir,
                                                   const ImportSetting &setting, OnResourceTaskCompleted callback)
        {
                if (!_database.IsOwnerThread())
                {
                    throw std::logic_error("ResourceMgr Catalog task submission requires its owner thread");
                }
                if (_is_shutting_down)
                        return nullptr;
                _async_tasks.push([=]()
                                                  {
			callback(ImportResourceImpl(sys_path,target_dir,&setting));
			return nullptr; });
		return nullptr;
	}

    Ref<void> ResourceMgr::ImportResourceImpl(const Path &sys_path, const Path &target_dir,
                                              const ImportSetting *setting)
    {
		const ImportSetting *resolved_setting = setting ? setting : &ImportSetting::Default();
		fs::path p(sys_path), dir(target_dir);
		if (!FileManager::Exist(sys_path))
		{
			LOG_ERROR("Path {} not exist on the disk!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		if (!fs::exists(dir) || !fs::is_directory(dir))
		{
            LOG_ERROR("Target dir {} is's a directory or is not exist,please provide a valid path!",
                      PathUtils::ToUtf8(target_dir));
            return nullptr;
		}
		auto ext = p.extension().string();
		if (ext.empty() || (!kHDRImageExt.contains(ext) && !kLDRImageExt.contains(ext) && !kMeshExt.contains(ext) && !kAudioExt.contains(ext)))
		{
			LOG_ERROR("Path {} is not a supported file!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		auto res_copy_path = dir / p.filename();
        if (kHDRImageExt.contains(ext) || kLDRImageExt.contains(ext) || kAudioExt.contains(ext))
        {
            const String destination_uri = GetAssetUri(dir / Path(p.stem().wstring() + L".alasset"));
            String normalized, error;
            Path destination;
            std::error_code destination_error;
            if (!ResolveWritableAssetPath(destination_uri, normalized, destination, error) || GetAsset(normalized) != nullptr ||
                fs::exists(destination, destination_error) || destination_error)
            {
                LOG_ERROR("Import destination is unavailable or already owned: {} [{}]", destination_uri, error);
                return nullptr;
            }
        }
		if (resolved_setting->_is_copy)
		{
			FileManager::CopyFile(sys_path, res_copy_path);
			if (StringUtils::ToLower(ext) == ".gltf")
				CopyGltfDependencies(sys_path, res_copy_path);
		}
		String external_asset_path = GetAssetUri(res_copy_path);
		TimeMgr time_mgr;
		Ref<void> ret_res = nullptr;
		Queue<std::tuple<String, Ref<Object>>> loaded_objects;
		Vector<Ref<AnimationClip>> imported_clips;
		std::unordered_set<String> queued_asset_paths;
		// 网格导入时建立的材质对象 -> 资产 guid，以及每个网格按 submesh 顺序的材质槽
		Map<const Material *, Guid> material_asset_guids;
		Map<Mesh *, Vector<Ref<Material>>> mesh_slot_materials;
		std::unordered_map<u64, Ref<Material>> imported_materials_by_source_id;
		std::unordered_set<String> material_asset_names;
		auto queue_asset = [&](const String &asset_path, Ref<Object> object)
		{
			if (object == nullptr || !queued_asset_paths.emplace(asset_path).second)
				return;
			loaded_objects.push(std::make_tuple(asset_path, std::move(object)));
		};
		time_mgr.Mark();
		String created_asset_dir = NormalizeLogicalDirectoryPath(GetAssetUri(target_dir));
		if (ExistInAssetDB(external_asset_path))
		{
			LOG_WARNING("Asset with path {} already exist in database,skip import!", external_asset_path);
			return nullptr;
		}
		if (auto mesh_loader = ResolveMeshLoader(sys_path); mesh_loader.has_value())
		{
			auto mesh_import_setting = dynamic_cast<const MeshImportSetting *>(resolved_setting);
            mesh_import_setting = mesh_import_setting ? mesh_import_setting : &MeshImportSetting::Default();
            List<Ref<AnimationClip>> clips;
            const Path mesh_source_path = *mesh_loader == EMeshLoader::kGltf ? sys_path : res_copy_path;
			Ref<SkeletonAsset> skeleton_asset;
			auto mesh_list = std::move(LoadExternalMesh(mesh_source_path, *mesh_import_setting, clips, &skeleton_asset));
            if (skeleton_asset != nullptr && (mesh_import_setting->ShouldImportSkeleton() || !clips.empty()) &&
                mesh_import_setting->_skeleton.IsEmpty())
            {
                const String skeleton_asset_path = created_asset_dir +
				std::format("{}_Skeleton.alasset", PathUtils::ToUtf8(sys_path.stem()));
				queue_asset(skeleton_asset_path, skeleton_asset);
            }
            for (auto &mesh: mesh_list)
			{
				String imported_asset_path = created_asset_dir;
				imported_asset_path.append(std::format("{}.alasset",
					SanitizeAssetFileName(mesh->Name().c_str())));
				queue_asset(imported_asset_path, mesh);
				if (mesh_import_setting->ShouldImportMaterial())
				{
					Vector<Ref<Material>> slot_materials;
					slot_materials.reserve(mesh->GetCacheMaterials().size());
					for (auto it = mesh->GetCacheMaterials().begin(); it != mesh->GetCacheMaterials().end(); it++)
					{
						if (it->_source_id != 0u)
						{
							if (auto existing = imported_materials_by_source_id.find(it->_source_id);
								existing != imported_materials_by_source_id.end())
							{
								slot_materials.emplace_back(existing->second);
								continue;
							}
						}
						String material_asset_name = "MAT_" + it->_name;
						if (!material_asset_names.emplace(material_asset_name).second)
						{
							material_asset_name = it->_source_id != 0u ?
								std::format("{}_{}", material_asset_name, it->_source_id) :
								std::format("{}_{}_{}", material_asset_name, mesh->Name(), it->_slot);
							while (!material_asset_names.emplace(material_asset_name).second)
								material_asset_name.append("_1");
						}
						auto mat = Material::CreateStandard(material_asset_name);
						if (!it->_textures[0].empty())
						{
							auto albedo = ImportResource(PathUtils::FromUtf8(it->_textures[0]), target_dir);
							if (albedo != nullptr)
								mat->SetTexture(StandardMaterialProperty::kAlbedo._tex_name, std::static_pointer_cast<Texture>(albedo).get());
						}
						if (!it->_textures[1].empty())
						{
							auto normal_setting = TextureImportSetting::Default();
							normal_setting._is_srgb = false;
                            auto normal =
                                    ImportResource(PathUtils::FromUtf8(it->_textures[1]), target_dir, normal_setting);
                            if (normal != nullptr)
								mat->SetTexture(StandardMaterialProperty::kNormal._tex_name, std::static_pointer_cast<Texture>(normal).get());
						}
						if (!it->_textures[2].empty())
						{
							auto emissive = ImportResource(PathUtils::FromUtf8(it->_textures[2]), target_dir);
							if (emissive != nullptr)
								mat->SetTexture(StandardMaterialProperty::kEmission._tex_name, std::static_pointer_cast<Texture>(emissive).get());
						}
						mat->SetVector(StandardMaterialProperty::kAlbedo._value_name, it->_diffuse);
						mat->SetFloat(StandardMaterialProperty::kRoughness._value_name, it->_roughness);
						mat->SetVector(StandardMaterialProperty::kEmission._value_name, it->_emissive);
						imported_asset_path = created_asset_dir;
						imported_asset_path.append(std::format("{}.alasset",
							SanitizeAssetFileName(mat->_name.c_str())));
						if (it->_source_id != 0u)
							imported_materials_by_source_id.emplace(it->_source_id, mat);
						slot_materials.emplace_back(mat);
						queue_asset(imported_asset_path, mat);
					}
					mesh_slot_materials.emplace(mesh.get(), std::move(slot_materials));
				}
				else
					CreateAndRegisterEmbeddedMaterial(mesh.get());
			}
			for (auto &clip: clips)
			{
				imported_clips.emplace_back(clip);
				String imported_asset_path = created_asset_dir;
				imported_asset_path.append(std::format("{}.alasset",
					SanitizeAssetFileName(clip->Name().c_str())));
				queue_asset(imported_asset_path, clip);
			}
		}
        else if (kHDRImageExt.contains(ext) || kLDRImageExt.contains(ext))
        {
            auto tex_import_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
            tex_import_setting = tex_import_setting ? tex_import_setting : &TextureImportSetting::Default();
            auto tex = LoadExternalTexture(res_copy_path, *tex_import_setting);
            if (tex == nullptr)
            {
                LOG_ERROR("Failed to import texture {}", external_asset_path);
            }
            else
            {
                tex->Name(PathUtils::ToUtf8(p.stem()));
                String imported_asset_path = created_asset_dir;
                imported_asset_path.append(std::format("{}.alasset", tex->Name().c_str()));
				queue_asset(imported_asset_path, tex);
            }
		}
		else if (kAudioExt.contains(ext))
		{
            auto clip = MakeRef<AudioClip>();
            clip->Name(PathUtils::ToUtf8(p.stem()));
			clip->_runtime_path = PathUtils::ToUtf8(ResourceMgr::GetResSysPath(external_asset_path));
			clip->_load_mode = EAudioLoadMode::kMemory;
			String imported_asset_path = created_asset_dir;
			imported_asset_path.append(std::format("{}.alasset", clip->Name().c_str()));
			queue_asset(imported_asset_path, clip);
		}
		else
		{
		}
        // Single-output image/audio imports have all metadata available here and use the same candidate commit as authored assets.
        if (loaded_objects.size() == 1u && (kHDRImageExt.contains(ext) || kLDRImageExt.contains(ext) || kAudioExt.contains(ext)))
        {
            const auto &[path, object] = loaded_objects.front();
            String normalized, error;
            Path document;
            std::error_code document_error;
            if (!ResolveWritableAssetPath(path, normalized, document, error) || GetAsset(normalized) != nullptr ||
                fs::exists(document, document_error) || document_error)
            {
                LOG_ERROR("Import destination is unavailable or already owned: {} [{}]", path, error);
                return nullptr;
            }
            auto candidate = BuildAssetCandidate(path, object);
            if (candidate == nullptr) return nullptr;
            candidate->CandidateRecord()._source_reference = MakeStoredExternalAssetPath(external_asset_path, path);
            if (object->GetType() == Texture2D::StaticType() || object->GetType() == Texture3D::StaticType())
            {
                const auto *texture_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
                SetImportSetting(path, texture_setting != nullptr ? *texture_setting : TextureImportSetting::Default());
            }
            const auto committed = CommitAssetCandidate(std::move(candidate), true);
            if (!committed._success)
            {
                std::lock_guard<std::mutex> lock(_importers_mutex);
                _importers.erase(path);
                LOG_ERROR("{}: {}", committed._code, committed._message);
                return nullptr;
            }
            return object;
        }
        Vector<Asset *> new_outputs;
		Guid imported_skeleton_guid = Guid::EmptyGuid();
		Ref<SkeletonAsset> imported_skeleton_asset;
		Vector<SkeletonMesh *> imported_skeleton_meshes;
		while (!loaded_objects.empty())
		{
			auto &[path, obj] = loaded_objects.front();
            const bool existed = GetAsset(path) != nullptr;
			auto new_asset = CreateAsset(path, obj, true, MakeStoredExternalAssetPath(external_asset_path, path));
			if (new_asset == nullptr)
			{
				loaded_objects.pop();
				continue;
			}
            if (!existed) new_outputs.push_back(new_asset);
			if (ret_res == nullptr)
				ret_res = obj;
			if (auto *material = dynamic_cast<Material *>(obj.get()); material != nullptr)
				material_asset_guids.emplace(material, new_asset->GetGuid());
			if (dynamic_cast<SkeletonAsset *>(obj.get()) != nullptr)
			{
				imported_skeleton_guid = new_asset->GetGuid();
				imported_skeleton_asset = std::dynamic_pointer_cast<SkeletonAsset>(obj);
			}
			else if (auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(obj.get()))
			{
				imported_skeleton_meshes.emplace_back(skeleton_mesh);
			}
			if (obj->GetType() == Mesh::StaticType() || obj->GetType() == SkeletonMesh::StaticType())
			{
				auto mesh_import_setting = dynamic_cast<const MeshImportSetting *>(resolved_setting);
				mesh_import_setting = mesh_import_setting ? mesh_import_setting : &MeshImportSetting::Default();
				SetImportSetting(new_asset->Record()._uri, *mesh_import_setting);
			}
			else if (obj->GetType() == Texture2D::StaticType() || obj->GetType() == Texture3D::StaticType())
			{
				auto tex_import_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
				tex_import_setting = tex_import_setting ? tex_import_setting : &TextureImportSetting::Default();
				SetImportSetting(new_asset->Record()._uri, *tex_import_setting);
			}
			LOG_INFO("Create asset at path {}", path);
			RegisterAssetSubAssets(new_asset);
			loaded_objects.pop();
		}
		if (!imported_skeleton_guid.IsEmpty())
		{
			for (auto *skeleton_mesh : imported_skeleton_meshes)
				skeleton_mesh->SetSkeletonAsset(imported_skeleton_guid, imported_skeleton_asset);
			for (const Ref<AnimationClip> &clip : imported_clips)
				clip->SkeletonGuid(imported_skeleton_guid);
		}
		// 把生成的材质资产按 submesh 槽位记到网格上：文档保存后会带上这些引用
		for (auto &[mesh, slot_materials] : mesh_slot_materials)
		{
			Vector<Guid> slot_guids(slot_materials.size());
			for (u16 slot = 0u; slot < slot_materials.size(); ++slot)
			{
				if (slot_materials[slot] == nullptr)
					continue;
				auto guid_iter = material_asset_guids.find(slot_materials[slot].get());
				if (guid_iter == material_asset_guids.end())
					continue;
				slot_guids[slot] = guid_iter->second;
				mesh->SetCacheMaterialAssetGuid(slot, guid_iter->second);
			}
			CreateAndRegisterEmbeddedMaterial(mesh, slot_guids);
		}
        if (!SaveAllUnsavedAssets())
        {
            for (Asset *asset : new_outputs)
            {
                const String uri = asset->Record()._uri;
                const Path document = GetResSysPath(uri);
                UnRegisterAsset(asset);
                std::error_code error;
                fs::remove(document, error);
                if (error) LOG_ERROR("Import rollback could not remove {}: {}", uri, error.message());
            }
            if (!SaveAssetDB(EAssetDomain::kProject)) LOG_ERROR("Import rollback could not persist the remaining project index");
            LOG_ERROR("Import asset save failed; existing overwritten outputs and external source sidecars are not an atomic batch");
            return nullptr;
        }
		return ret_res;
	}

	IAssetHandler *ResourceMgr::FindAssetHandler(const Type *asset_type) const
	{
		return _asset_handler_registry.Find(asset_type);
	}

	u64 ResourceMgr::AddAssetReloadedListener(AssetReloadedCallback callback)
	{
		if (!callback)
			return 0u;

		const u64 listener_id = _next_asset_reload_listener_id++;
		_asset_reload_listeners.emplace_back(AssetReloadListener{listener_id, std::move(callback)});
		return listener_id;
	}

	void ResourceMgr::RemoveAssetReloadedListener(u64 listener_id)
	{
		if (listener_id == 0u)
			return;

		_asset_reload_listeners.erase(
			std::remove_if(_asset_reload_listeners.begin(), _asset_reload_listeners.end(),
				[listener_id](const AssetReloadListener &listener) { return listener._id == listener_id; }),
			_asset_reload_listeners.end());
	}

	const ImportSetting *ResourceMgr::GetImportSetting(const String &asset_path) const
	{
		thread_local std::optional<ImportSettingValue> import_setting_snapshot;
		std::lock_guard<std::mutex> lock(_importers_mutex);
		auto it = _importers.find(asset_path);
		if (it == _importers.end())
		{
			import_setting_snapshot.reset();
			return nullptr;
		}

		import_setting_snapshot = it->second;
		return std::visit(
			[](const auto &setting) -> const ImportSetting * { return &setting; },
			*import_setting_snapshot);
	}

	void ResourceMgr::SetImportSetting(const String &asset_path, const ImportSetting &setting)
	{
		std::lock_guard<std::mutex> lock(_importers_mutex);
		if (const auto *texture_setting = dynamic_cast<const TextureImportSetting *>(&setting))
		{
			_importers.insert_or_assign(asset_path, *texture_setting);
			return;
		}
		if (const auto *mesh_setting = dynamic_cast<const MeshImportSetting *>(&setting))
		{
			_importers.insert_or_assign(asset_path, *mesh_setting);
			return;
		}
		if (const auto *shader_setting = dynamic_cast<const ShaderImportSetting *>(&setting))
		{
			_importers.insert_or_assign(asset_path, *shader_setting);
			return;
		}
		_importers.insert_or_assign(asset_path, setting);
	}

    void ResourceMgr::CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &out_stats, u32 max_objects)
    {
        out_stats = CpuAssetPayloadStats{};
        out_stats._available = true;
        out_stats._coverage_note = "Measured CPU-owned payload via ICpuPayloadProvider; per-object coverage describes each subset. "
            "Excludes object/allocator/node overhead, referenced assets, GPU/shared pool backing and driver memory. "
            "Only ResourceMgr-held runtime objects and its default Font are captured; RuntimeCookedPayloads are counted, not sized. "
            "No disk reads, serialization, compilation or GPU waits are performed.";
        Vector<Ref<Object>> snapshot_objects;
        Ref<Font> snapshot_font;
        {
            std::lock_guard<std::mutex> lock(_asset_db_mutex);
            out_stats._asset_count = _database.Size();
            out_stats._sub_asset_count = static_cast<u64>(_sub_assets.size());
            out_stats._runtime_cooked_payload_count = static_cast<u64>(_storage.CookedPayloadCount());
            snapshot_font = _default_font;
            snapshot_objects.reserve(_global_resources.size() + _sub_assets.size());
            for (const auto &[path, obj] : _global_resources)
                if (obj != nullptr) snapshot_objects.push_back(obj);
            for (const auto &[guid, obj] : _sub_assets)
                if (obj != nullptr) snapshot_objects.push_back(obj);
        }
        // Keep owners alive, then release the database lock before querying their existing synchronization paths.
        std::sort(snapshot_objects.begin(), snapshot_objects.end(), [](const auto &a, const auto &b) { return std::less<Object *>{}(a.get(), b.get()); });
        snapshot_objects.erase(std::unique(snapshot_objects.begin(), snapshot_objects.end(),
            [](const auto &a, const auto &b) { return a.get() == b.get(); }), snapshot_objects.end());
        out_stats._object_count = static_cast<u64>(snapshot_objects.size()) + (snapshot_font ? 1u : 0u);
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
        if (snapshot_font)
            // Font is a provider, not an Object; keep its explicit key without inventing an ObjectId.
            add_row(kInvalidObjectId, "resource_mgr:default_font", "Default font", "Ailu::Render::Font", snapshot_font->GetCpuPayloadUsage());
        out_stats._total_tracked_cpu_bytes = total._used_bytes;
        out_stats._total_tracked_cpu_capacity_bytes = total._capacity_bytes;
        if (!total._available) { out_stats._available = false; out_stats._unavailable_reason = total._coverage_note; }
        std::sort(out_stats._types.begin(), out_stats._types.end(), [](const auto &a, const auto &b) { return a._type < b._type; });
    }
}// namespace Ailu
