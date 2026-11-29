#include "Framework/Common/ResourceMgr.h"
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
#include "Assets/AssetDocument.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Audio/AudioClip.h"
#include "Framework/Common/FileManager.h"
#include "Framework/Common/FileWatcher.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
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
#include "pch.h"

#include "Objects/JsonArchive.h"
#include "Objects/Serialize.h"
#include "Project/ProjectManager.h"
#include "Input/InputActionAsset.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/2D/Sprite.h"
#include "Render/2D/SpriteAtlas.h"
#include "Assets/AssetHandlers.h"
#include <cstdlib>
#include <cctype>
#include <cwctype>
#include <unordered_set>

using namespace Ailu::Render;

namespace Ailu
{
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
            asset._asset_type = object->GetType();
            asset.Name(PathUtils::GetFileName(asset._asset_path));
            asset._addi_info.clear();
            asset._external_asset_path.clear();
            asset._dependencies.clear();
            if (asset._asset_type == Mesh::StaticType() || asset._asset_type == SkeletonMesh::StaticType())
                asset._addi_info = std::format("_{}", object->Name());
            if (asset._asset_type == Shader::StaticType())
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

		template<typename TDocument>
		bool SaveAssetDocument(const Path &sys_path, TDocument &document)
		{
			Type *type = document.GetType();
			if (type == nullptr)
			{
				LOG_ERROR("Save asset document to {} failed, document type is nullptr", PathUtils::ToUtf8(sys_path));
				return false;
			}
			JsonArchive ar;
			for (auto &prop: type->GetProperties())
			{
				prop.Serialize(&document, ar);
			}
			return ar.Save(sys_path);
		}

		template<typename TDocument>
		bool LoadAssetDocument(const Path &sys_path, TDocument &document)
		{
			JsonArchive ar;
			ar.Load(sys_path);
			if (!ar.IsLoaded())
				return false;
			const Type *type = document.GetType();
			if (type == nullptr)
			{
				LOG_ERROR("Load asset document from {} failed, document type is nullptr", PathUtils::ToUtf8(sys_path));
				return false;
			}
			for (auto &prop: type->GetProperties())
			{
				prop.Deserialize(&document, ar);
			}
			return true;
		}

		bool TryLoadAssetDocumentHeader(const Path &sys_path, AssetDocumentHeader &header)
		{
			return LoadAssetDocumentHeader(sys_path, header);
		}

		String GetLinkedAssetGuidString(Object *obj)
		{
			if (obj == nullptr)
				return {};

			const Guid &guid = ResourceMgr::Get().GetAssetGuid(obj);
			return guid == Guid::EmptyGuid() ? String{} : guid.ToString();
		}

		void FillMaterialGuidList(const Vector<Ref<Material>> &materials, Vector<String> &out_guids)
		{
			out_guids.clear();
			out_guids.reserve(materials.size());
			for (const auto &material: materials)
			{
				out_guids.emplace_back(GetLinkedAssetGuidString(material.get()));
			}
		}

		void LoadMaterialRefs(const Vector<String> &material_guids, Mesh *mesh, Vector<Ref<Material>> &materials)
		{
			materials.clear();
			materials.reserve(material_guids.size());
			for (u32 index = 0u; index < material_guids.size(); ++index)
			{
				Ref<Material> loaded_material = nullptr;
				const String &material_guid_str = material_guids[index];
				if (!material_guid_str.empty())
				{
					const Guid material_guid(material_guid_str);
					ResourceMgr::Get().Load<Material>(material_guid);
					loaded_material = ResourceMgr::Get().GetRef<Material>(material_guid);
				}
				if (loaded_material == nullptr && mesh != nullptr)
				{
					loaded_material = ResourceMgr::Get().GetEmbeddedMaterial(mesh, static_cast<u16>(index));
				}
				if (loaded_material != nullptr)
				{
					materials.emplace_back(loaded_material);
				}
				else
				{
					LOG_WARNING("Load material slot {} failed for mesh {}", index, mesh != nullptr ? mesh->Name() : String("null"));
				}
			}
		}

		ECS::Entity RemapSceneEntityId(const HashMap<ECS::Entity, ECS::Entity> &old_to_new_entities, u64 legacy_entity_id)
		{
			if (legacy_entity_id == ECS::kInvalidEntity)
				return ECS::kInvalidEntity;

			const auto it = old_to_new_entities.find(static_cast<ECS::Entity>(legacy_entity_id));
			return it != old_to_new_entities.end() ? it->second : ECS::kInvalidEntity;
		}



		String MakeStoredExternalAssetPath(const String &external_asset_path)
		{
			if (external_asset_path.empty() || PathUtils::IsSystemPath(external_asset_path))
				return external_asset_path;
			return PathUtils::GetFileName(external_asset_path, true);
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
			clone->SetVertices(Vector<Vector3f>(source->GetVertices().begin(), source->GetVertices().end()));
			clone->SetNormals(Vector<Vector3f>(source->GetNormals().begin(), source->GetNormals().end()));
			clone->SetTangents(Vector<Vector4f>(source->GetTangents().begin(), source->GetTangents().end()));
			for (u8 channel = 0u; channel < Mesh::kMaxUVChannels; ++channel)
				clone->SetUVs(Vector<Vector2f>(source->GetUVs(channel).begin(), source->GetUVs(channel).end()), channel);
			for (u16 submesh_index = 0u; submesh_index < source->SubmeshCount(); ++submesh_index)
				clone->AddSubmesh(source->GetIndices(submesh_index));
			clone->SetBounds(source->BoundBox());
			for (const auto &material : source->GetCacheMaterials())
				clone->AddCacheMaterial(material);
			if (auto *source_skeleton_mesh = dynamic_cast<SkeletonMesh *>(source.get()))
			{
				auto *skeleton_mesh = dynamic_cast<SkeletonMesh *>(clone.get());
				skeleton_mesh->SetBoneIndices(Vector<Vector4D<u32>>(source_skeleton_mesh->GetBoneIndices().begin(),
				                                                  source_skeleton_mesh->GetBoneIndices().end()));
				skeleton_mesh->SetBoneWeights(Vector<Vector4f>(source_skeleton_mesh->GetBoneWeights().begin(),
				                                                  source_skeleton_mesh->GetBoneWeights().end()));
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
        if (PathUtils::IsSystemPath(source))
            return PathUtils::FromUtf8(source);
        Path path;
        if (!TryResolveAssetUri(source, path))
            throw std::invalid_argument("ResourceMgr: invalid or unmounted asset URI");
        return path;
    }

    Path ResourceMgr::GetResSysPath(EAssetDomain domain, const String &relative_path)
    {
        if (domain == EAssetDomain::kRuntime)
            throw std::invalid_argument("ResourceMgr: runtime IDs have no filesystem location");
        return GetResSysPath(kPathScheme[static_cast<size_t>(domain)] + relative_path);
    }

    String ResourceMgr::GetAssetUri(const Path &path)
    {
        const Path normalized = path.lexically_normal();
        const Path *roots[] = {&s_engine_res_root_path, &s_editor_res_root_path, &s_project_asset_root_path};
        for (size_t i = 0; i < kPathScheme.size(); ++i)
        {
            if (roots[i]->empty())
                continue;
            const Path relative = normalized.lexically_relative(roots[i]->lexically_normal());
            if (relative.empty() || relative.is_absolute() || *relative.begin() == "..")
                continue;
            String uri;
            const String suffix = relative == "." ? String{} : PathUtils::ToUtf8(relative);
            if (TryNormalizeAssetUri(kPathScheme[i] + suffix, uri, static_cast<EAssetDomain>(i)))
                return uri;
        }
        return {};
    }

    String ResourceMgr::NormalizeAssetPath(const String &asset_path, EAssetDomain default_domain)
    {
        if (asset_path.empty())
            return {};
        String path(asset_path);
        std::replace(path.begin(), path.end(), '\\', '/');
        if (default_domain == EAssetDomain::kRuntime)
            return path;
        String normalized;
        return TryNormalizeAssetUri(path, normalized, default_domain) ? normalized : String{};
    }

    EAssetDomain ResourceMgr::GetAssetPathDomain(const String &asset_path, EAssetDomain default_domain)
    {
        for (size_t i = 0; i < kPathScheme.size(); ++i)
            if (asset_path.starts_with(kPathScheme[i]))
                return static_cast<EAssetDomain>(i);
        return default_domain;
    }

    bool ResourceMgr::TryNormalizeAssetUri(StringView input, String &out_uri, EAssetDomain default_domain)
    {
        out_uri.clear();
        WString wide;
        if (input.empty() || input.find('\0') != StringView::npos || !Utf8ToWide(input, wide))
            return false;
        String path(input);
        std::replace(path.begin(), path.end(), '\\', '/');
        const bool has_scheme = PathUtils::IsLogicalAssetUri(path);
        if ((!has_scheme && (path.front() == '/' || path.find(':') != String::npos)) ||
            default_domain == EAssetDomain::kRuntime)
            return false;
        const size_t start = has_scheme ? path.find("://") + 3 : 0;
        size_t depth = 0;
        for (size_t position = start; position < path.size();)
        {
            const size_t separator = path.find('/', position);
            const size_t end = separator == String::npos ? path.size() : separator;
            const StringView segment(path.data() + position, end - position);
            if (segment == "..")
            {
                if (depth == 0)
                    return false;
                --depth;
            }
            else if (!segment.empty() && segment != ".")
            {
                // Reject native drive/ADS syntax in logical segments.
                if (segment.find(':') != StringView::npos)
                    return false;
                ++depth;
            }
            position = end == path.size() ? end : end + 1;
        }
        if (has_scheme)
        {
            size_t relative_start = start;
            while (relative_start < path.size() && path[relative_start] == '/')
                ++relative_start;
            out_uri = path.substr(0, start) + path.substr(relative_start);
        }
        else
            out_uri = kPathScheme[static_cast<size_t>(default_domain)] + path;
        return true;
    }

    bool ResourceMgr::TryResolveAssetUri(StringView input, Path &out_path, EAssetDomain default_domain)
    {
        out_path.clear();
        String uri;
        if (!TryNormalizeAssetUri(input, uri, default_domain))
            return false;
        const auto domain = GetAssetPathDomain(uri, default_domain);
        const Path *roots[] = {&s_engine_res_root_path, &s_editor_res_root_path, &s_project_asset_root_path};
        const Path &root = *roots[static_cast<size_t>(domain)];
        if (root.empty())
            return false;
        Path relative;
        if (!PathUtils::TryPathFromUtf8(StringView(uri).substr(uri.find("://") + 3), relative))
            return false;
        out_path = (root / relative).lexically_normal();
        return true;
    }

	void ResourceMgr::ConfigProject(Project *proj)
	{
		if (!proj)
		{
			LOG_ERROR("ResourceMgr::ConfigProject: proj is null");
			return;
		}
		s_project_root_path = Path(proj->RootDirectory());
		s_project_asset_root_path = Path(proj->AssetDirectory());
		s_project_library_root_path = Path(proj->LibraryDirectory());
		s_project_asset_database_path = s_project_library_root_path / "AssetDatabase.json";
	}

	String ResourceMgr::GetAssetTypeName(const Type *type)
	{
		return type ? type->FullName() : "null";
	}

	const Type *ResourceMgr::FindAssetType(const String &type_name)
	{
		if (type_name.empty())
			return nullptr;
		String name = type_name;
		// 兼容旧版 StandardMaterial 资产：该类型已删除，统一解析为 Material
		if (name == "Ailu::Render::StandardMaterial")
			return Material::StaticType();
		return Type::Find(name);
	}

	int ResourceMgr::Initialize(bool cpu_only)
	{
		ResourceMgrInitConfig config;
		config._engine_root = s_engine_res_root_path;
		config._editor_root = s_editor_res_root_path;
		config._cpu_only = cpu_only;
		config._validate_builtin_roots = false;
		if (ProjectManager::Get().HasOpenedProject())
		{
			const Project &project = ProjectManager::Get().CurrentProject();
			config._project_root = project.RootDirectory();
			config._project_asset_root = project.AssetDirectory();
			config._project_library_root = project.LibraryDirectory();
			config._project_database_path = s_project_asset_database_path;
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
		_cpu_only = config._cpu_only;
		_read_only = config._read_only;
		if (config._mount_project && (config._project_root.empty() || config._project_asset_root.empty() ||
		                              config._project_library_root.empty() || config._project_database_path.empty()))
		{
			LOG_ERROR("ResourceMgr: project mount requires both asset root and database path");
			return -1;
		}
		_project_mounted = config._mount_project;
		s_engine_res_root_path = config._engine_root.lexically_normal();
		s_editor_res_root_path = config._editor_root.lexically_normal();
		s_project_root_path = _project_mounted ? config._project_root.lexically_normal() : Path{};
		s_project_asset_root_path = _project_mounted ? config._project_asset_root.lexically_normal() : Path{};
		s_project_library_root_path = _project_mounted ? config._project_library_root.lexically_normal() : Path{};
		s_project_asset_database_path = _project_mounted ? config._project_database_path.lexically_normal() : Path{};
		Render::ShaderArtifactCache::Get().ConfigurePackage({}, {});
		AssetReferenceRuntime::SetHandleResolver([](const Guid &guid)
		{
			return ResourceMgr::Get().GetOrCreateAssetHandle<Object>(guid);
		});
		if (s_engine_res_root_path.empty())
		{
			LOG_ERROR("ResourceMgr: Engine resource root is required");
			return -1;
		}
		std::error_code path_error;
		if (config._validate_builtin_roots &&
		    (!std::filesystem::is_directory(s_engine_res_root_path, path_error) || path_error))
		{
			LOG_ERROR("ResourceMgr: Engine resource root is unavailable: {}", PathUtils::ToUtf8(s_engine_res_root_path));
			return -1;
		}
		if (config._validate_builtin_roots && s_runtime_manifest_path.empty() &&
		    !std::filesystem::is_regular_file(s_engine_res_root_path / "assetdb.alasset", path_error))
		{
			LOG_ERROR("ResourceMgr: Engine asset database is unavailable: {}",
			          PathUtils::ToUtf8(s_engine_res_root_path / "assetdb.alasset"));
			return -1;
		}
		if (config._validate_builtin_roots && config._mount_editor && !s_editor_res_root_path.empty())
		{
			path_error.clear();
			if (!std::filesystem::is_directory(s_editor_res_root_path, path_error) || path_error ||
			    !std::filesystem::is_regular_file(s_editor_res_root_path / "assetdb.alasset", path_error))
			{
				LOG_ERROR("ResourceMgr: Editor resources are unavailable under {}",
				          PathUtils::ToUtf8(s_editor_res_root_path));
				return -1;
			}
		}
		if (!_cpu_only && !_read_only && !config._cache_root.empty())
		{
			try
			{
				_derived_data_cache = MakeScope<DerivedDataCache>(config._cache_root.wstring());
			}
			catch (const std::exception &error)
			{
				LOG_ERROR("ResourceMgr: cache root is unavailable at {}: {}",
				          PathUtils::ToUtf8(config._cache_root), error.what());
				return -1;
			}
		}
		FileManager::SetCurPath(s_engine_res_root_path);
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
		_asset_domains.emplace_back(AssetMountDesc{
			EAssetDomain::kEngine,
			kPathScheme[0],
			s_engine_res_root_path,
			s_engine_res_root_path / "assetdb.alasset",
			true
		});
		if (config._mount_editor && !s_editor_res_root_path.empty())
		{
			_asset_domains.emplace_back(AssetMountDesc{
				EAssetDomain::kEditor,
				kPathScheme[1],
				s_editor_res_root_path,
				s_editor_res_root_path / "assetdb.alasset",
				true
			});
		}
		if (_project_mounted)
			_asset_domains.emplace_back(AssetMountDesc{EAssetDomain::kProject, kPathScheme[2], s_project_asset_root_path,
			                                           s_project_asset_database_path, true});
		if (!s_runtime_manifest_path.empty())
		{
			TimeMgr runtime_manifest_timer;
			runtime_manifest_timer.MarkLocal();
			if (config._runtime_manifest != nullptr)
				RegisterRuntimeManifest(*config._runtime_manifest, config._runtime_manifest_data_root);
			else
				LoadRuntimeManifest(s_runtime_manifest_path);
			LOG_INFO("[StartupTiming] ResourceMgr stage=runtime_manifest ms={}",
					 runtime_manifest_timer.GetElapsedSinceLastLocalMark());
		}
		else
		{
			for (const auto &domain: _asset_domains)
				LoadAssetDB(domain);
		}
		log_initialize_stage("asset_database");
		if (ShouldInjectInitializationFailure("after_asset_database"))
			return InitializationFailure("after_asset_database");
		Vector<Guid> live_asset_guids;
		live_asset_guids.reserve(_asset_db.size());
		for (const auto &[guid, asset]: _asset_db)
			live_asset_guids.emplace_back(guid);
		if (_derived_data_cache != nullptr)
		{
			TimeMgr orphan_artifact_timer;
			orphan_artifact_timer.MarkLocal();
			_derived_data_cache->RemoveOrphanArtifacts(live_asset_guids);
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
		//                                       { RegisterResource(p, LoadExternalShader(p)); --shader_load_count ; }, p);
		//			//Load<Shader>("Shaders/hlsl/forwardlit.alasset");
		//
		//			Load<ComputeShader>("Shaders/hlsl/Compute/cs_mipmap_gen.alasset");
		//		}
        JobSystem::Get().Dispatch(
                [](ResourceMgr *mgr)
                { Shader::s_p_defered_standart_lit = mgr->Load<Shader>("Shaders/hlsl/defered_standard_lit.alasset"); },
                this);
        Vector<String> compute_shader_pathes = {
				"Shaders/hlsl/Compute/cs_mipmap_gen.alasset",
				"Shaders/hlsl/Compute/compute_skinning.alasset",
				"Shaders/hlsl/Compute/voxelize.alasset",
				"Shaders/hlsl/Compute/ssao_cs.alasset",
                                "Shaders/hlsl/Compute/taa.alasset",
                                "Shaders/hlsl/Compute/hzb.alasset",
                                "Shaders/hlsl/Compute/environment_sh_project.alasset",
                };
		for (auto &p: shader_asset_pathes)
			JobSystem::Get().Dispatch([&](String p)
									  { Load<Shader>(p); },
									  p);
		for (auto &p: shader_pathes)
			JobSystem::Get().Dispatch([&](String p)
									  { Load<Shader>(p); },
									  p);
		for (auto &p: compute_shader_pathes)
			JobSystem::Get().Dispatch([&](String p)
									  { Load<ComputeShader>(p); }, p);
		TimeMgr shader_wait_timer;
		shader_wait_timer.MarkLocal();
		JobSystem::Get().Wait();//防止加载mesh时，shader未加载完成
		LOG_INFO("[StartupTiming] ResourceMgr wait=shader_jobs ms={}", shader_wait_timer.GetElapsedSinceLastLocalMark());
		{
			u8 *default_data = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, 4 * 4 * 4);
			memset(default_data, 255, 64);
			auto default_white = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_white->SetPixelData(default_data, 0);
			default_white->Name("default_white");
			default_white->Apply();
			RegisterResource("Runtime/default_white", default_white);

			memset(default_data, 0, 64);
			for (int i = 3; i < 64; i += 4)
				default_data[i] = 255;
			auto default_black = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_black->SetPixelData(default_data, 0);
			default_black->Name("default_black");
			default_black->Apply();
			RegisterResource("Runtime/default_black", default_black);
			memset(default_data, 128, 64);
			for (int i = 3; i < 64; i += 4)
				default_data[i] = 255;
			auto default_gray = Texture2D::Create(4, 4, ETextureFormat::kRGBA32);
			default_gray->SetPixelData(default_data, 0);
			default_gray->Name("default_gray");
			default_gray->Apply();
			RegisterResource("Runtime/default_gray", default_gray);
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
			RegisterResource("Runtime/default_normal", default_normal);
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
			RegisterResource("Runtime/ltc_lut1", lut1);
			RegisterResource("Runtime/ltc_lut2", lut2);
            auto noise = LoadExternalTexture(GetResSysPath(EnginePath::kEngineTexturePath + "rgba-noise-medium.png"),
                                             setting);
            RegisterResource("Textures/noise_medium.png", noise);
            JobSystem::Get().Dispatch(
                    [&](ResourceMgr *mgr)
                    {
                        mgr->Load<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset",
                                             &TextureImportSetting::Default());
                    },
                    this);
            JobSystem::Get().Dispatch([this](ResourceMgr *mgr)
									  { 
                                          auto terrain_map = mgr->Load<Texture2D>(
                                                  EnginePath::kEngineTexturePath + "terrain_height.alasset");
                                          RegisterResource("Textures/TerrainHeight", terrain_map);
                                          terrain_map = mgr->Load<Texture2D>(
                                                  EnginePath::kEngineTexturePath + "terrain_color.alasset");
                                          RegisterResource("Textures/TerrainDiffuse", terrain_map); }, this);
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

		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_cube = mgr->Load<Mesh>(mesh_path_cube); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_sphere = mgr->Load<Mesh>(mesh_path_sphere); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_plane = mgr->Load<Mesh>(mesh_path_plane); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_capsule = mgr->Load<Mesh>(mesh_path_capsule); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_monkey = mgr->Load<Mesh>(mesh_path_monkey); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_cone = mgr->Load<Mesh>(mesh_path_cone); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_cylinder = mgr->Load<Mesh>(mesh_path_cylinder); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { Mesh::s_torus = mgr->Load<Mesh>(mesh_path_torus); },
								  this);
		JobSystem::Get().Dispatch([&](ResourceMgr *mgr)
								  { mgr->Load<Mesh>("Meshs/src_res/terrain_plane.alasset"); },
								  this);

		auto FullScreenQuad = MakeRef<Mesh>("FullScreenQuad");
		Vector<u32> indices = {0, 1, 2, 1, 3, 2};
		FullScreenQuad->SetVertices({{-1.0f, 1.0f, 0.0f},
									 {1.0f, 1.0f, 0.0f},
									 {-1.0f, -1.0f, 0.0f},
									 {1.0f, -1.0f, 0.0f}});
		FullScreenQuad->AddSubmesh(indices);
		FullScreenQuad->SetUVs({{0.f, 0.f}, {1.f, 0.f}, {0.f, 1.f}, {1.f, 1.f}}, 0);
		FullScreenQuad->Apply();
		RegisterResource("Runtime/Mesh/FullScreenQuad", FullScreenQuad);
		auto FullScreenTriangle = MakeRef<Mesh>("FullScreenTriangle");
		FullScreenTriangle->SetVerticesCount(3);
		FullScreenTriangle->AddSubmesh(Vector<u32>{0, 1, 2});
		FullScreenTriangle->Apply();
		RegisterResource("Runtime/Mesh/FullScreenTriangle", FullScreenTriangle);
		Mesh::s_quad = std::static_pointer_cast<Mesh>(_global_resources["Runtime/Mesh/FullScreenQuad"]);
        Mesh::s_fullscreen_triangle =
                std::static_pointer_cast<Mesh>(_global_resources["Runtime/Mesh/FullScreenTriangle"]);
        TimeMgr resource_wait_timer;
        resource_wait_timer.MarkLocal();
        JobSystem::Get().Wait();
        LOG_INFO("[StartupTiming] ResourceMgr wait=resource_jobs ms={}", resource_wait_timer.GetElapsedSinceLastLocalMark());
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
				RegisterResource(mat_path, MakeRef<Material>(Get<Shader>(shader_path), mat_name));
			};
			mat_creator("Shaders/hlsl/wireframe.alasset", "Runtime/Material/Wireframe", "Wireframe");
			mat_creator("Shaders/hlsl/skybox.alasset", "Runtime/Material/Skybox", "Skybox");
			mat_creator("Shaders/hlsl/cubemap_gen.alasset", "Runtime/Material/CubemapGen", "CubemapGen");
			mat_creator("Shaders/hlsl/filter_irradiance.alasset", "Runtime/Material/EnvmapFilter", "EnvmapFilter");
			mat_creator("Shaders/hlsl/blit.alasset", "Runtime/Material/Blit", "Blit");
			mat_creator("Shaders/hlsl/gizmo.alasset", "Runtime/Material/Gizmo", "GizmoDrawer");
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
			RegisterResource(GetAssetUri(Path(p._file)), p._texture);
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
                if (_project_mounted)
                {
                        LOG_ERROR("ResourceMgr::MountProject: a project domain is already mounted");
                        return -1;
                }
                if (config._project_root.empty() || config._project_asset_root.empty() ||
                    config._project_library_root.empty() || config._project_database_path.empty())
                {
                        LOG_ERROR("ResourceMgr::MountProject: project mount requires root, asset, library, and database paths");
                        return -1;
                }

                const Path prev_project_root = s_project_root_path;
                const Path prev_project_asset_root = s_project_asset_root_path;
                const Path prev_project_library_root = s_project_library_root_path;
                const Path prev_project_database_path = s_project_asset_database_path;
                const bool prev_read_only = _read_only;

                s_project_root_path = config._project_root.lexically_normal();
                s_project_asset_root_path = config._project_asset_root.lexically_normal();
                s_project_library_root_path = config._project_library_root.lexically_normal();
                s_project_asset_database_path = config._project_database_path.lexically_normal();
                _read_only = config._read_only;

                if (!_cpu_only && !_read_only && !config._cache_root.empty())
                {
                        try
                        {
                                _derived_data_cache = MakeScope<DerivedDataCache>(config._cache_root.wstring());
                        }
                        catch (const std::exception &error)
                        {
                                LOG_ERROR("ResourceMgr::MountProject: cache root is unavailable at {}: {}",
                                          PathUtils::ToUtf8(config._cache_root), error.what());
                                s_project_root_path = prev_project_root;
                                s_project_asset_root_path = prev_project_asset_root;
                                s_project_library_root_path = prev_project_library_root;
                                s_project_asset_database_path = prev_project_database_path;
                                _read_only = prev_read_only;
                                return -1;
                        }
                }

                _project_mounted = true;
                _is_watching_directory = true;
                _asset_domains.emplace_back(AssetMountDesc{
                        EAssetDomain::kProject,
                        kPathScheme[2],
                        s_project_asset_root_path,
                        s_project_asset_database_path,
                        true
                });
                LoadAssetDB(_asset_domains.back());
                if (ShouldInjectInitializationFailure("mount_project"))
                {
                        UnmountProject(config._fallback_cache_root);
                        return InitializationFailure("mount_project");
                }
                if (_derived_data_cache != nullptr)
                {
                        Vector<Guid> live_asset_guids;
                        live_asset_guids.reserve(_asset_db.size());
                        for (const auto &[guid, asset] : _asset_db)
                                live_asset_guids.emplace_back(guid);
                        _derived_data_cache->RemoveOrphanArtifacts(live_asset_guids);
                }
                return 0;
        }

        void ResourceMgr::UnmountProject(const Path &fallback_cache_root)
        {
                _task_group.Wait();
                _is_watching_directory = false;
                s_p_file_watch_service = nullptr;
                _asset_reload_listeners.clear();
                _asset_changed_callbacks.clear();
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
                        std::unordered_set<u32> removed_object_ids;
                        for (auto it = _asset_db.begin(); it != _asset_db.end();)
                        {
                                Asset *asset = it->second.get();
                                const bool is_project = asset != nullptr &&
                                        (asset->_domain == EAssetDomain::kProject || asset->_asset_path.starts_with("project://"));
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
                                _asset_looktable.erase(asset->_asset_path);
                                _asset_registry.Unregister(it->first);
                                it = _asset_db.erase(it);
                        }

                        Vector<Guid> removed_sub_guids;
                        for (auto it = _sub_asset_locations.begin(); it != _sub_asset_locations.end();)
                        {
                                if (removed_project_guids.contains(it->second._owner_guid))
                                {
                                        removed_sub_guids.push_back(it->first);
                                        it = _sub_asset_locations.erase(it);
                                }
                                else
                                {
                                        ++it;
                                }
                        }
                        for (const Guid &sub_guid : removed_sub_guids)
                        {
                                auto sub_it = _sub_assets.find(sub_guid);
                                if (sub_it != _sub_assets.end())
                                {
                                        if (sub_it->second != nullptr)
                                                _sub_asset_guids.erase(sub_it->second.get());
                                        _sub_assets.erase(sub_it);
                                }
                        }

                        for (auto it = _global_resources.begin(); it != _global_resources.end();)
                        {
                                const bool is_project_key = it->first.starts_with("project://");
                                const bool is_project_obj = it->second != nullptr && removed_object_ids.contains(it->second->ID());
                                if (is_project_key || is_project_obj)
                                {
                                        if (it->second != nullptr)
                                                _object_to_asset.erase(it->second->ID());
                                        it = _global_resources.erase(it);
                                }
                                else
                                {
                                        ++it;
                                }
                        }
                        RebuildResourceLookups();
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

                std::erase_if(_asset_domains, [](const AssetMountDomain &mount)
                {
                        return mount._domain == EAssetDomain::kProject;
                });
                _project_mounted = false;
                _read_only = false;
                s_project_root_path.clear();
                s_project_asset_root_path.clear();
                s_project_library_root_path.clear();
                s_project_asset_database_path.clear();
                _derived_data_cache.reset();
                if (!_cpu_only && !fallback_cache_root.empty())
                {
                        try
                        {
                                _derived_data_cache = MakeScope<DerivedDataCache>(fallback_cache_root.wstring());
                        }
                        catch (const std::exception &)
                        {
                                _derived_data_cache.reset();
                        }
                }
        }

        void ResourceMgr::Finalize()
        {
		if (!_project_mounted || _read_only)
			return;
		_is_watching_directory = false;
		if (Application::Instance() == nullptr || !Application::Get().IsBatchMode())
		{
			for (auto &[guid, asset]: _asset_db)
			{
				if (asset->_domain == EAssetDomain::kProject && (asset->_asset_type == Scene::StaticType() || asset->_asset_type == Material::StaticType()))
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
                _is_watching_directory = false;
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
                _is_watching_directory = false;
                s_p_file_watch_service = nullptr;
                _asset_reload_listeners.clear();
                _asset_changed_callbacks.clear();
                while (!s_pending_save_assets.empty())
                        s_pending_save_assets.pop();
                while (!_pending_delete_assets.empty())
                        _pending_delete_assets.pop();
                while (!_pending_artifact_cleanup_guids.empty())
                        _pending_artifact_cleanup_guids.pop();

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
                _sub_asset_locations.clear();
                 _runtime_cooked_payloads.clear();
                _asset_registry.Clear();
                _object_to_asset.clear();
                _asset_looktable.clear();
                _asset_db.clear();
                {
                        std::lock_guard<std::mutex> lock(_importers_mutex);
                        _importers.clear();
                }
                _asset_domains.clear();
                _derived_data_cache.reset();
        }

        bool ResourceMgr::HasMountedDomain(EAssetDomain domain) const
        {
                return std::any_of(_asset_domains.begin(), _asset_domains.end(),
                                   [domain](const AssetMountDomain &mount) { return mount._domain == domain; });
        }

	void ResourceMgr::Tick(f32 delta_time)
	{
		while (!_pending_delete_assets.empty())
		{
			Asset *asset = _pending_delete_assets.front();
			const Guid asset_guid = asset->GetGuid();
			if (!_derived_data_cache || !_derived_data_cache->RemoveArtifacts(asset_guid))
				_pending_artifact_cleanup_guids.push(asset_guid);
			UnregisterSubAssets(asset_guid);
			UnRegisterResource(asset->_asset_path);
			UnRegisterAsset(asset);
			_pending_delete_assets.pop();
		}
		const size_t pending_cleanup_count = _pending_artifact_cleanup_guids.size();
		for (size_t index = 0u; index < pending_cleanup_count; ++index)
		{
			const Guid asset_guid = _pending_artifact_cleanup_guids.front();
			_pending_artifact_cleanup_guids.pop();
			if (!_derived_data_cache || !_derived_data_cache->RemoveArtifacts(asset_guid))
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
                        auto iter = _asset_db.find(guid);
                        if (iter != _asset_db.end())
                                ReloadAsset(iter->second.get(), reason);
                }
		while (!_sync_tasks.empty())
		{
			_sync_tasks.front()();
			_sync_tasks.pop();
		}
                while (!_async_tasks.empty())
                {
                        _task_group.Dispatch(std::move(_async_tasks.front()));
                        _async_tasks.pop();
                }
	}

	bool ResourceMgr::SaveAsset(Asset *asset)
	{
		if (asset == nullptr || asset->_p_obj == nullptr)
		{
			LOG_WARNING("SaveAsset: Asset save failed!it hasn't a instanced object!");
			return false;
		}

        if (_read_only && asset->_domain == EAssetDomain::kProject)
            return false;
		AL_ASSERT(!asset->_asset_path.empty());

		IAssetHandler *handler = FindAssetHandler(asset->_asset_type);
		if (handler == nullptr)
		{
			AL_ASSERT_MSG(false, "SaveAsset: No handler registered for asset type {}", GetAssetTypeName(asset->_asset_type));
			return false;
		}

		const Asset::Revision revision = asset->GetRevision();

		AssetSaveContext ctx;
		ctx._asset = asset;
		ctx._asset_path = asset->_asset_path;
		ctx._resource_mgr = this;
		ctx._system_path = GetResSysPath(asset->_asset_path);

		if (!handler->Save(ctx))
			return false;

		asset->MarkSaved(revision);
        if (GetAsset(asset->_asset_path) == asset)
        {
            AssetDocumentHeader header;
            if (LoadAssetDocumentHeader(ctx._system_path.wstring(), header))
                _asset_registry.SetDependencies(_asset_registry.GetOrCreateHandle<Object>(asset->GetGuid()),
                    asset->_asset_type == ScriptAsset::StaticType() && asset->As<ScriptAsset>() != nullptr
                        ? asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies);
        }

		//通知 FileWatcher 此修改来自引擎自身，接受为新 baseline，避免触发自身 Reload。
		if (FileWatchService *watcher = s_p_file_watch_service; watcher != nullptr)
			watcher->AcknowledgeWrite(ctx._system_path);

		return true;
	}

        bool ResourceMgr::ReloadAsset(Asset *asset)
        {
                return ReloadAsset(asset, EAssetUpdateReason::kArtifactChanged);
        }

        bool ResourceMgr::ReloadAsset(Asset *asset, EAssetUpdateReason reason, bool force_reimport)
        {
		if (asset == nullptr || asset->_asset_type == nullptr || asset->_asset_path.empty())
			return false;

		IAssetHandler *handler = FindAssetHandler(asset->_asset_type);
		if (handler == nullptr)
			return false;

		auto handle = _asset_registry.GetOrCreateHandle<Object>(asset->GetGuid());
		const u64 requested_revision = _asset_registry.MarkUpdating(handle);

		AssetLoadContext ctx;
		ctx._asset_path = asset->_asset_path;
		ctx._resource_mgr = this;
		ctx._system_path = GetResSysPath(asset->_asset_path);
                ctx._import_setting = GetImportSetting(asset->_asset_path);
                ctx._derived_data_cache = _derived_data_cache.get();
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

		Scope<Asset> reloaded = handler->Load(ctx);
		if (reloaded == nullptr || reloaded->_p_obj == nullptr)
		{
                        _asset_registry.MarkUpdateFailed(handle, "Asset handler did not create a candidate snapshot",
                                                         requested_revision);
			return false;
		}

                // Reload always publishes a fresh runtime object. Existing Ref<Object> and registry
                // snapshots retain the last known good version until their users release them.
                Ref<const Object> candidate = reloaded->_p_obj;
                if (!_asset_registry.Publish(handle, candidate, reloaded->_artifact_key, reason, requested_revision))
                {
                        _asset_registry.MarkUpdateFailed(handle, "Asset slot became invalid before publish", requested_revision);
                        return false;
                }
                {
			std::lock_guard<std::mutex> lock(_asset_db_mutex);
			if (asset->_p_obj != nullptr)
				_object_to_asset.erase(asset->_p_obj->ID());
			asset->_p_obj = std::move(reloaded->_p_obj);
			asset->_asset_type = reloaded->_asset_type;
			asset->_name = reloaded->_name;
			asset->_addi_info = reloaded->_addi_info;
			asset->_external_asset_path = reloaded->_external_asset_path;
			_object_to_asset[asset->_p_obj->ID()] = asset;
                        _global_resources[asset->_asset_path] = asset->_p_obj;
                        RebuildResourceLookups();
                }
		if (has_header)
			_asset_registry.SetDependencies(handle, asset->_asset_type == ScriptAsset::StaticType() && asset->As<ScriptAsset>() != nullptr
                ? asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies);
		asset->RestoreRevision(asset->GetRevision());
		asset->MarkSaved(asset->GetRevision());
		UnregisterSubAssets(asset->GetGuid());
		IndexSubAssets(asset, ctx._system_path);
		RegisterEmbeddedMaterialSubAssets(asset);
		Vector<AssetReloadedCallback> reload_callbacks;
		reload_callbacks.reserve(_asset_reload_listeners.size());
		for (const auto &listener : _asset_reload_listeners)
			if (listener._callback)
				reload_callbacks.emplace_back(listener._callback);
		for (auto &callback : reload_callbacks)
			callback(asset);
		return true;
	}

	bool ResourceMgr::ReimportAsset(Asset *asset)
	{
		if (asset == nullptr || asset->_asset_type == nullptr)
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
		for (auto &[guid, asset]: _asset_db)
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
		std::lock_guard<std::mutex> lock(_asset_db_mutex);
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

	void ResourceMgr::MigrateLegacyAssetDocuments(const Path &root_asset_dir)
	{

	}

	Asset *ResourceMgr::GetLinkedAsset(Object *obj)
	{
		if (obj == nullptr)
			return nullptr;
		if (_object_to_asset.contains(obj->ID()))
			return _object_to_asset[obj->ID()];
		auto sub_asset_guid = _sub_asset_guids.find(obj);
		if (sub_asset_guid != _sub_asset_guids.end())
		{
			auto location = _sub_asset_locations.find(sub_asset_guid->second);
			if (location != _sub_asset_locations.end())
			{
				auto owner = _asset_db.find(location->second._owner_guid);
				return owner != _asset_db.end() ? owner->second.get() : nullptr;
			}
		}
		return nullptr;
	}

	void ResourceMgr::RegisterSubAsset(Asset *owner, const Guid &guid, Ref<Object> object, StringView name)
	{
		if (owner == nullptr || object == nullptr || guid.IsEmpty())
			return;

		auto existing = _sub_asset_locations.find(guid);
		if (existing != _sub_asset_locations.end() && existing->second._owner_guid != owner->GetGuid())
		{
			LOG_ERROR("RegisterSubAsset: GUID {} is already owned by another asset", guid.ToString());
			return;
		}

		_sub_asset_locations[guid] = SubAssetLocation{owner->GetGuid(), String(name), object->GetType()};
		_sub_assets[guid] = object;
		_sub_asset_guids[object.get()] = guid;
	}

	void ResourceMgr::UnregisterSubAssets(const Guid &owner_guid)
	{
		for (auto location = _sub_asset_locations.begin(); location != _sub_asset_locations.end();)
		{
			if (location->second._owner_guid != owner_guid)
			{
				++location;
				continue;
			}

			auto object = _sub_assets.find(location->first);
			if (object != _sub_assets.end())
			{
				_sub_asset_guids.erase(object->second.get());
				_sub_assets.erase(object);
			}
			location = _sub_asset_locations.erase(location);
		}
	}

	void ResourceMgr::UnregisterSubAsset(const Guid &guid)
	{
		auto object = _sub_assets.find(guid);
		if (object != _sub_assets.end())
		{
			_sub_asset_guids.erase(object->second.get());
			_sub_assets.erase(object);
		}
		_sub_asset_locations.erase(guid);
	}

	Vector<ResourceMgr::SubAssetEntry> ResourceMgr::GetSubAssets(const Type *type) const
	{
		Vector<SubAssetEntry> entries;
		entries.reserve(_sub_asset_locations.size());
		for (const auto &[guid, location] : _sub_asset_locations)
		{
			if (type != nullptr && !IsTypeCompatible(type, location._type))
				continue;
			entries.push_back(SubAssetEntry{guid, location._name, location._type});
		}
		return entries;
	}


	void ResourceMgr::ConfigEditorResRoot(const Path &root)
	{
		s_editor_res_root_path = root.lexically_normal();
	}

	void ResourceMgr::ConfigEngineResRoot(const Path &root)
	{
		s_engine_res_root_path = root.lexically_normal();
	}
	void ResourceMgr::ConfigRuntimeManifest(const Path &path)
	{
		s_runtime_manifest_path = path.lexically_normal();
	}

        bool ResourceMgr::GetRuntimeCookedPayload(const Guid &guid, RuntimeCookedPayload &out_payload) const
        {
                const auto iter = _runtime_cooked_payloads.find(guid);
                if (iter == _runtime_cooked_payloads.end())
                        return false;
                out_payload = iter->second;
                return true;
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

		auto parser = TStaticAssetLoader<EResourceType::kStaticMesh, EMeshLoader>::GetParser(*loader);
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
		auto sys_path = asset_path;
		if (!FileManager::Exist(sys_path))
		{
			LOG_ERROR("External texture file {} does not exist!", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		String ext = PathUtils::ToUtf8(asset_path.extension());
		Scope<ITextureParser> tex_parser = nullptr;
		if (kLDRImageExt.contains(ext))
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kPNG));
		}
		else if (kHDRImageExt.contains(ext))
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kHDR));
		}
		else if (ext == ".DDS" || ext == ".dds")
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kDDS));
		}
		else
		{
			LOG_ERROR("Unsupported external texture extension '{}' for {}", ext.c_str(), PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		const auto *texture_settings = dynamic_cast<const TextureImportSetting *>(&settings);
		if (texture_settings == nullptr)
		{
			LOG_ERROR("Invalid import settings for external texture {}", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
        TimeMgr texture_load_timer;
        texture_load_timer.MarkLocal();
        LOG_INFO("Start load image file {}...", PathUtils::ToUtf8(sys_path));
		auto tex = tex_parser->Parser(sys_path.wstring(), *texture_settings);
		if (tex == nullptr)
		{
			LOG_ERROR("External texture parser returned no texture for {}", PathUtils::ToUtf8(sys_path));
			return nullptr;
		}
		tex->Apply();
        LOG_INFO("[StartupTiming] ExternalTextureLoad path={} ms={}", PathUtils::ToUtf8(sys_path),
                 texture_load_timer.GetElapsedSinceLastLocalMark());
		return tex;
	}
	bool ResourceMgr::LoadExternalTexture(const Path &asset_path, Ref<Texture2D> &tex, const ImportSetting &settings)
	{
		auto sys_path = asset_path;
		String ext = PathUtils::ToUtf8(asset_path.extension());
		Scope<ITextureParser> tex_parser = nullptr;
		if (kLDRImageExt.contains(ext))
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kPNG));
		}
		else if (kHDRImageExt.contains(ext))
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kHDR));
		}
		else if (ext == ".DDS" || ext == ".dds")
		{
			tex_parser = std::move(TStaticAssetLoader<EResourceType::kImage, EImageLoader>::GetParser(EImageLoader::kDDS));
		}
		else
		{
			LOG_ERROR("Unsupported external texture extension '{}' for {}", ext.c_str(), PathUtils::ToUtf8(sys_path));
			return false;
		}
		const auto *texture_settings = dynamic_cast<const TextureImportSetting *>(&settings);
		if (texture_settings == nullptr)
		{
			LOG_ERROR("Invalid import settings for external texture {}", PathUtils::ToUtf8(sys_path));
			return false;
		}
		if (tex == nullptr)
		{
			LOG_ERROR("Cannot import external texture {} into a null texture", PathUtils::ToUtf8(sys_path));
			return false;
		}
		LOG_INFO("Start load image file {}...", PathUtils::ToUtf8(sys_path));
		const bool ret = tex_parser->Parser(sys_path.wstring(), tex, *texture_settings);
		if (!ret)
		{
			LOG_ERROR("External texture parser failed for {}", PathUtils::ToUtf8(sys_path));
			return false;
		}
		tex->Apply();
		return true;
	}

	Ref<Object> ResourceMgr::Load(const String& asset_path,const ImportSetting* settings,const Type* type)
	{
        if (asset_path.starts_with("runtime://"))
        {
            auto runtime = FindRuntimeResource(asset_path);
            return runtime && IsTypeCompatible(type, runtime->GetType()) ? runtime : nullptr;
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
        auto asset_handler = _asset_handler_registry.Find(type);
        if (type == nullptr || !IsTypeCompatible(src_type, type))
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
		if (settings == nullptr)
			settings = &ImportSetting::Default();
		AssetLoadContext load_ctx;
		load_ctx._asset_path = normalized_asset_path;
		load_ctx._resource_mgr = this;
		load_ctx._system_path = sys_path;
		load_ctx._import_setting = settings;
		load_ctx._derived_data_cache = _derived_data_cache.get();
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
            out_asset = std::move(asset_handler->Load(load_ctx));
            if (out_asset != nullptr)
            {
				RegisterResource(normalized_asset_path, out_asset->_p_obj);
				Asset *registered_asset = RegisterAsset(std::move(out_asset));
				auto handle = _asset_registry.GetOrCreateHandle<Object>(registered_asset->GetGuid());
				_asset_registry.SetDependencies(handle, registered_asset->_asset_type == ScriptAsset::StaticType()
                    ? registered_asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies);
				RegisterEmbeddedMaterialSubAssets(registered_asset);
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
                asset_handler->Load(load_ctx);
                LOG_MODULE_DEBUG(ELogModule::kAsset, "Reload asset {} after {} ms", normalized_asset_path,
                                 timer.GetElapsedSinceLastMark());
            }
        }

		return _global_resources.contains(normalized_asset_path) ? _global_resources[normalized_asset_path] : nullptr;
	}

	Ref<Object> ResourceMgr::LoadSubAsset(const Guid &guid, const Type *requested_type)
	{
		auto cached = _sub_assets.find(guid);
		if (cached != _sub_assets.end() && cached->second != nullptr)
		{
			return requested_type == nullptr || IsTypeCompatible(requested_type, cached->second->GetType())
				? cached->second
				: nullptr;
		}

		auto location = _sub_asset_locations.find(guid);
		if (location == _sub_asset_locations.end())
			return nullptr;

		if (requested_type != nullptr && location->second._type != nullptr &&
			!IsTypeCompatible(requested_type, location->second._type))
			return nullptr;

		const Guid owner_guid = location->second._owner_guid;
		const Asset *owner = _asset_db.contains(owner_guid) ? _asset_db.at(owner_guid).get() : nullptr;
		if (owner == nullptr)
			return nullptr;

		if (owner->_asset_type == SpriteAtlas::StaticType())
		{
			if (Load<SpriteAtlas>(owner_guid) == nullptr)
				return nullptr;
		}
		else if (IsTypeCompatible(Mesh::StaticType(), owner->_asset_type))
		{
			if (Load<Mesh>(owner_guid) == nullptr)
				return nullptr;
		}
		else
			return nullptr;

		cached = _sub_assets.find(guid);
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
        while (_asset_db.contains(guid)) guid = Guid::Generate();
        auto candidate = MakeScope<Asset>(guid, object->GetType(), asset_path);
        candidate->_domain = GetAssetPathDomain(asset_path, EAssetDomain::kProject);
        PopulateCreatedAssetMetadata(*candidate, object);
        candidate->MarkDirty();
        return candidate;
    }

    AssetOperationResult ResourceMgr::CommitAssetCandidate(Scope<Asset> candidate, bool save_document)
    {
        if (candidate == nullptr || candidate->_p_obj == nullptr || candidate->_asset_type == nullptr)
            return AssetFailure("asset_candidate_invalid", "A typed runtime object is required");
        String uri, error;
        Path path;
        if (!ResolveWritableAssetPath(candidate->_asset_path, uri, path, error))
            return AssetFailure("asset_path_invalid", error + ": " + candidate->_asset_path);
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
        if (!SaveAssetDB(EAssetDomain::kProject, candidate.get()))
        {
            if (save_document) fs::remove(path, ec);
            return AssetFailure(ec ? "asset_rollback_failed" : "asset_database_save_failed", "Could not persist asset registration: " + uri);
        }
        Asset *asset = RegisterAsset(std::move(candidate), false);
        if (asset == nullptr)
        {
            const bool restored = SaveAssetDB(EAssetDomain::kProject);
            if (save_document) fs::remove(path, ec);
            return AssetFailure(restored && !ec ? "asset_registration_failed" : "asset_rollback_failed", "Could not publish asset: " + uri);
        }
        RegisterResource(uri, asset->_p_obj);
        AssetDocumentHeader header;
        if (LoadAssetDocumentHeader(path.wstring(), header))
            _asset_registry.SetDependencies(_asset_registry.GetOrCreateHandle<Object>(asset->GetGuid()),
                    asset->_asset_type == ScriptAsset::StaticType() && asset->As<ScriptAsset>() != nullptr
                        ? asset->As<ScriptAsset>()->ResourceDependencies() : header._dependencies);
        IndexSubAssets(asset, path);
        RegisterEmbeddedMaterialSubAssets(asset);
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
            if (existing->GetGuid() != guid || existing->_asset_type != type)
                return AssetFailure("asset_path_conflict", "The registered URI and document identity differ: " + uri);
            if (existing->_p_obj == nullptr && Load(uri, nullptr, type) == nullptr)
                return AssetFailure("asset_load_failed", "The registered document could not be loaded: " + uri);
            AssetOperationResult result;
            result._success = true;
            result._reused = true;
            result._asset = existing;
            return result;
        }
        AssetLoadContext context;
        context._resource_mgr = this;
        context._asset_path = uri;
        context._system_path = path;
        context._import_setting = GetImportSetting(uri);
        context._derived_data_cache = _derived_data_cache.get();
        auto candidate = handler->Load(context);
        if (candidate == nullptr || candidate->GetGuid() != guid || candidate->_asset_type != type)
            return AssetFailure("asset_load_failed", "The handler did not produce the declared candidate identity: " + uri);
        candidate->MarkSaved(candidate->GetRevision());
        return CommitAssetCandidate(std::move(candidate), false);
    }

	Asset *ResourceMgr::CreateAsset(const String &asset_path, Ref<Object> obj, bool overwrite)
	{
		const String normalized_asset_path = NormalizeAssetPath(asset_path);
        if (normalized_asset_path.empty())
            return nullptr;
		bool is_already_exist = _asset_looktable.contains(normalized_asset_path);
		if (is_already_exist && !overwrite)
		{
			LOG_WARNING("CreateAsset: Asset: {} already exist!", normalized_asset_path);
			return nullptr;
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
		if (is_already_exist)
		{
			auto existing_guid = _asset_looktable.at(normalized_asset_path);
			auto existing_it = _asset_db.find(existing_guid);
			if (existing_it != _asset_db.end())
			{
				Asset *existing_asset = existing_it->second.get();
				const Type *asset_type = obj != nullptr ? obj->GetType() : nullptr;
				AL_ASSERT(asset_type != nullptr);

				if (existing_asset->_p_obj != nullptr)
					_object_to_asset.erase(existing_asset->_p_obj->ID());
				UnregisterSubAssets(existing_asset->GetGuid());
				UnRegisterResource(normalized_asset_path);
                PopulateCreatedAssetMetadata(*existing_asset, obj);
				if (obj != nullptr)
					_object_to_asset[obj->ID()] = existing_asset;
				RegisterResource(normalized_asset_path, obj);
				RegisterEmbeddedMaterialSubAssets(existing_asset);
				existing_asset->MarkDirty();
				s_pending_save_assets.push(existing_asset);
				return existing_asset;
			}
			_asset_looktable.erase(normalized_asset_path);
		}
		Guid new_guid = Guid::Generate();
		Scope<Asset> new_asset = nullptr;
		{
			std::lock_guard<std::mutex> l(_asset_db_mutex);
			while (_asset_db.contains(new_guid))
			{
				new_guid = Guid::Generate();
			}
		}
		const Type *asset_type = obj != nullptr ? obj->GetType() : nullptr;
		AL_ASSERT(asset_type != nullptr);
		new_asset = MakeScope<Asset>(new_guid, asset_type, normalized_asset_path);
		new_asset->_domain = GetAssetPathDomain(normalized_asset_path, EAssetDomain::kProject);
        PopulateCreatedAssetMetadata(*new_asset, obj);
		AL_ASSERT(new_asset != nullptr);
		if (obj)
		{
			new_asset->_p_obj = obj;
			_object_to_asset.emplace(obj->ID(), new_asset.get());
		}
		RegisterResource(normalized_asset_path, obj);
		Asset *registered_asset = RegisterAsset(std::move(new_asset));
		if (registered_asset == nullptr)
			return nullptr;
		RegisterEmbeddedMaterialSubAssets(registered_asset);
		//新创建 Asset 视为 Dirty，等待首次保存。
		registered_asset->MarkDirty();
		s_pending_save_assets.push(registered_asset);
		return registered_asset;
	}

	void ResourceMgr::DeleteAsset(Asset *asset)
	{
		if (asset != nullptr && ExistInAssetDB(asset))
			_pending_delete_assets.push(asset);
	}

	bool ResourceMgr::ExistInAssetDB(const Asset *asset) const
	{
		return _asset_db.contains(asset->GetGuid());
	}

	bool ResourceMgr::ExistInAssetDB(const String &asset_path) const
	{
		return _asset_looktable.contains(NormalizeAssetPath(asset_path));
	}

	const AssetPath &ResourceMgr::GetAssetPath(Object *obj) const
	{
		if (obj == nullptr)
			return kEmptyAssetPath;
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (auto runtime = _runtime_resource_objects.find(obj->ID()); runtime != _runtime_resource_objects.end())
                return _runtime_resources.at(runtime->second)._id;
        }
		if (_object_to_asset.contains(obj->ID()))
		{
			return _object_to_asset.at(obj->ID())->_asset_path;
		}
		auto sub_asset_guid = _sub_asset_guids.find(obj);
		if (sub_asset_guid != _sub_asset_guids.end())
		{
			auto location = _sub_asset_locations.find(sub_asset_guid->second);
			if (location != _sub_asset_locations.end())
			{
				auto owner = _asset_db.find(location->second._owner_guid);
				if (owner != _asset_db.end())
					return owner->second->_asset_path;
			}
		}
		return kEmptyAssetPath;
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

	const AssetPath &ResourceMgr::GuidToAssetPath(const Guid &guid) const
	{
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (auto runtime = _runtime_resources.find(guid); runtime != _runtime_resources.end())
                return runtime->second._id;
        }
		if (_asset_db.contains(guid))
		{
			return _asset_db.at(guid)->_asset_path;
		}
		auto sub_asset = _sub_asset_locations.find(guid);
		if (sub_asset != _sub_asset_locations.end())
		{
			auto owner = _asset_db.find(sub_asset->second._owner_guid);
			if (owner != _asset_db.end())
				return owner->second->_asset_path;
		}
		return kEmptyAssetPath;
	}



    Asset *ResourceMgr::GetAsset(StringView asset_uri) const
    {
        // Existing registry keys may include legacy runtime identifiers. Preserve their exact identity.
        const auto exact = _asset_looktable.find(String(asset_uri));
        if (exact != _asset_looktable.end())
        {
            const auto asset = _asset_db.find(exact->second);
            return asset == _asset_db.end() ? nullptr : asset->second.get();
        }
        String key;
        if (!TryNormalizeAssetUri(asset_uri, key))
            return nullptr;
        const auto entry = _asset_looktable.find(key);
        if (entry == _asset_looktable.end())
            return nullptr;
        const auto asset = _asset_db.find(entry->second);
        return asset == _asset_db.end() ? nullptr : asset->second.get();
    }

    bool ResourceMgr::RenameAsset(Asset *asset, const String &new_name)
    {
        if (asset == nullptr)
            return false;
        const size_t slash = asset->_asset_path.find_last_of('/');
        const size_t dot = asset->_asset_path.find_last_of('.');
        const String extension = dot != String::npos && (slash == String::npos || dot > slash)
                                     ? asset->_asset_path.substr(dot) : String{};
        const String new_uri = asset->_asset_path.substr(0, slash + 1) + new_name + extension;
        if (!MoveAsset(asset, new_uri))
            return false;
        asset->Name(new_name);
        return true;
    }

    bool ResourceMgr::MoveAsset(Asset *asset, const String &new_asset_path)
    {
        if (asset == nullptr)
            return false;
        const auto owner = _asset_db.find(asset->GetGuid());
        if (owner == _asset_db.end() || owner->second.get() != asset)
            return false;
        const String normalized_path = NormalizeAssetPath(new_asset_path, asset->_domain);
        if (normalized_path.empty())
            return false;
        CheckResourceKey(normalized_path);
        const String new_key = normalized_path;
        const String old_key = asset->_asset_path;
        if (ExistInAssetDB(normalized_path))
        {
            LOG_WARNING("MoveAsset to path {} failed, try another name!", normalized_path);
            return false;
        }
        if (asset->_p_obj != nullptr)
        {
            UnRegisterResource(asset->_asset_path);
            RegisterResource(normalized_path, asset->_p_obj);
        }
        std::lock_guard<std::mutex> lock(_asset_db_mutex);
        _asset_looktable.erase(old_key);
        asset->_asset_path = new_key;
        asset->_domain = GetAssetPathDomain(normalized_path, asset->_domain);
        _asset_looktable.emplace(new_key, asset->GetGuid());
        if (asset->_p_obj)
            _object_to_asset[asset->_p_obj->ID()] = asset;
        // A URI change does not replace the runtime snapshot or invalidate its stable handle/dependencies.
        return true;
    }
	void ResourceMgr::RemoveFromAssetDB(const Asset *asset)
	{
		if (ExistInAssetDB(asset))
		{
			_asset_db.erase(asset->GetGuid());
			_asset_looktable.erase(asset->_asset_path);
		}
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

	void ResourceMgr::LoadAssetDB(const AssetMountDomain& domain)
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

			const Type *asset_type = FindAssetType(type_name);
			auto asset = MakeScope<Asset>(Guid(guid_str), asset_type, asset_path);
			asset->Name(PathUtils::GetFileName(asset_path));
			asset->_domain = domain._domain;
			//先占位，不进行资源加载，实际有使用时才加载。
			Asset *registered_asset = RegisterAsset(std::move(asset));
			if (registered_asset != nullptr && registered_asset->_asset_type == SpriteAtlas::StaticType())
				IndexSubAssets(registered_asset, GetResSysPath(registered_asset->_asset_path));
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
		_runtime_cooked_payloads.clear();
		for (const auto &record : manifest._assets)
		{
			const Type *asset_type = FindAssetType(record._type);
			auto asset = MakeScope<Asset>(record._guid, asset_type, ToChar(record._logical_path));
			asset->Name(PathUtils::GetFileName(ToChar(record._logical_path)));
			asset->_domain = record._domain;
			Asset *registered_asset = RegisterAsset(std::move(asset));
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
						_runtime_cooked_payloads.emplace(record._guid, std::move(payload));
				}
			}
			if (registered_asset != nullptr && registered_asset->_asset_type == SpriteAtlas::StaticType())
				IndexSubAssets(registered_asset, GetResSysPath(registered_asset->_asset_path));
		}
		LOG_INFO("[StartupTiming] ResourceMgr stage=manifest_records ms={}",
				 manifest_records_timer.GetElapsedSinceLastLocalMark());
	}
void ResourceMgr::IndexSubAssets(const Asset *owner, const Path &system_path)
	{
		if (owner == nullptr)
			return;

		SpriteAtlasAssetDocument document;
		if (!LoadAssetDocument(system_path, document))
			return;

		for (const auto &entry : document._sprites)
		{
			if (entry._guid.IsEmpty())
				continue;
			auto existing = _sub_asset_locations.find(entry._guid);
			if (existing != _sub_asset_locations.end() && existing->second._owner_guid != owner->GetGuid())
			{
				LOG_ERROR("IndexSubAssets: duplicate SpriteAtlas sub-asset GUID {}", entry._guid.ToString());
				continue;
			}
			_sub_asset_locations[entry._guid] = SubAssetLocation{
				owner->GetGuid(), entry._name, Sprite::StaticType()};
		}
	}

	void ResourceMgr::RegisterEmbeddedMaterialSubAssets(Asset *owner)
	{
		if (owner == nullptr || owner->_p_obj == nullptr)
			return;

		auto *mesh = dynamic_cast<Mesh *>(owner->_p_obj.get());
		if (mesh == nullptr || mesh->GetCacheMaterials().empty())
			return;

		CreateAndRegisterEmbeddedMaterial(mesh);

		const auto &cached_materials = mesh->GetCacheMaterials();
		std::unordered_set<String> registered_material_keys;
		for (u32 index = 0u; index < cached_materials.size(); ++index)
		{
			const auto material = GetEmbeddedMaterial(mesh, static_cast<u16>(index));
			if (material == nullptr)
				continue;

			const auto &cached_material = cached_materials[index];
			if (!registered_material_keys.emplace(GetEmbeddedMaterialKey(cached_material)).second)
				continue;

			const String material_local_id = GetEmbeddedMaterialKey(cached_material);
			const Guid material_guid(std::format("{}:EmbeddedMaterial:{}", owner->GetGuid().ToString(), material_local_id));
			const String material_name = std::format("{}/Material[{}]/{}", mesh->Name(), index, cached_material._name);
			// Keep the previous slot-based identity loadable for already serialized references.
            Vector<u16> legacy_slots = cached_material._legacy_slots;
            if (cached_material._local_id.empty()) legacy_slots.emplace_back(static_cast<u16>(index));
            for (const auto slot : legacy_slots)
            {
                const Guid legacy_material_guid(std::format("{}:EmbeddedMaterial:{}", owner->GetGuid().ToString(), slot));
                if (legacy_material_guid != material_guid)
                    RegisterSubAsset(owner, legacy_material_guid, material, material_name);
            }
			RegisterSubAsset(owner, material_guid, material, material_name);
		}
	}

	bool ResourceMgr::SaveAssetDB(EAssetDomain domain, const Asset *pending_asset)
	{
        if (domain == EAssetDomain::kProject && _read_only)
            return false;
		// Find the matching AssetMountDomain
		const AssetMountDomain *mount_domain = nullptr;
		for (auto &d: _asset_domains)
		{
			if (d._domain == domain)
			{
				mount_domain = &d;
				break;
			}
		}
		if (mount_domain == nullptr)
		{
			LOG_ERROR("SaveAssetDB: domain {} not found in _asset_domains", (int)domain);
			return false;
		}

        if (pending_asset != nullptr && pending_asset->_domain != domain)
        {
            LOG_ERROR("SaveAssetDB: candidate {} does not belong to domain {}", pending_asset->_asset_path, static_cast<int>(domain));
            return false;
        }
        // Collect only index metadata. A candidate replaces the same GUID in the serialized index without mutating the live database.
        Vector<std::pair<Guid, const Asset *>> domain_assets;
		for (auto &[guid, asset]: _asset_db)
		{
            if (asset->_domain == domain && (pending_asset == nullptr || guid != pending_asset->GetGuid()))
                domain_assets.emplace_back(guid, asset.get());
        }
        if (pending_asset != nullptr)
            domain_assets.emplace_back(pending_asset->GetGuid(), pending_asset);

        JsonArchive ar;
		ar.BeginObject("assets");
		ar.BeginArray(domain_assets.size(), FStructedArchive::EStructedDataType::kStruct);

		for (size_t i = 0; i < domain_assets.size(); ++i)
		{
			auto &[guid, asset] = domain_assets[i];

			ar.BeginObject(std::to_string(i));

			ar.BeginObject("guid");
			ar.WriteString(guid.ToString());
			ar.EndObject();

			ar.BeginObject("path");
			ar.WriteString(NormalizeAssetPath(asset->_asset_path, asset->_domain));
			ar.EndObject();

			ar.BeginObject("type");
			ar.WriteString(asset->_asset_type ? asset->_asset_type->FullName() : String{});
			ar.EndObject();

			ar.EndObject(); // end of array item
		}

		ar.EndArray();
		ar.EndObject();
		return SaveAssetArchiveAtomically(ar, mount_domain->_database_path);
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
					RegisterResource(std::format("EmbeddedMaterial/{}/{}", mesh->Name(), index), slot_material,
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
								RegisterResource(asset_path, tex);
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
				RegisterResource(std::format("EmbeddedMaterial/{}/{}", mesh->Name(), index), material, true);
			++index;
		}
	}
	Asset *ResourceMgr::RegisterAsset(Scope<Asset> &&asset, bool override)
	{

        if (asset == nullptr)
            return nullptr;
		std::lock_guard<std::mutex> lock(_asset_db_mutex);
        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (_runtime_resources.contains(asset->GetGuid()) || _runtime_resource_ids.contains(asset->_asset_path))
            {
                LOG_ERROR("RegisterAsset: transient identities belong to RegisterRuntimeResource: {}", asset->_asset_path);
                return nullptr;
            }
        }
		const String normalized_uri = NormalizeAssetPath(asset->_asset_path, asset->_domain);
        if (normalized_uri.empty())
            return nullptr;
        CheckResourceKey(normalized_uri);
        asset->_asset_path = normalized_uri;
		asset->_domain = GetAssetPathDomain(asset->_asset_path, asset->_domain);
        const String asset_key = asset->_asset_path;
        const auto existing_key = _asset_looktable.find(asset_key);
        if (existing_key != _asset_looktable.end() && existing_key->second != asset->GetGuid())
        {
            LOG_ERROR("RegisterAsset: URI {} is already owned by another GUID", asset->_asset_path);
            return nullptr;
        }

		auto is_exist = ExistInAssetDB(asset.get());
		if (is_exist && !override)
		{
			LOG_WARNING("Asset {} already exist in database,it will be destory...", asset->_asset_path);
			return nullptr;
		}
		if (is_exist)
		{
			auto exist_asset = _asset_db[asset->GetGuid()].get();
			if (exist_asset->_asset_path != asset->_asset_path)
			{
				Guid new_guid = Guid::Generate();
				while (_asset_db.contains(new_guid))
				{
					new_guid = Guid::Generate();
				}
				is_exist = false;
				LOG_WARNING("Asset {} guid conflict, assign a new one!", asset->_asset_path);
				asset->AssignGuid(new_guid);
			}
		}
		if (asset->GetGuid() == Guid::EmptyGuid())
		{
			Guid new_guid = Guid::Generate();
			while (_asset_db.contains(new_guid))
			{
				new_guid = Guid::Generate();
			}
			asset->AssignGuid(new_guid);
		}
		auto guid = asset->GetGuid();
		auto asset_path = asset->_asset_path;
		//延迟加载的资产
		if (is_exist && _asset_db[guid]->_p_obj == nullptr)
		{
			_asset_db[guid]->CopyFrom(*asset.get());
		}
		else
		{
			_asset_db[guid].swap(asset);
		}

		auto cache_asset = _asset_db[guid].get();
		if (cache_asset->_p_obj)
		{
			_object_to_asset[cache_asset->_p_obj->ID()] = cache_asset;
		}
		_asset_looktable[asset_key] = guid;
		auto handle = _asset_registry.GetOrCreateHandle<Object>(guid);
		if (cache_asset->_p_obj != nullptr)
                        _asset_registry.Publish(handle, std::static_pointer_cast<const Object>(cache_asset->_p_obj),
                                                cache_asset->_artifact_key);
		return cache_asset;
	}

	void ResourceMgr::UnRegisterAsset(Asset *asset)
	{
        if (asset == nullptr)
            return;
		std::lock_guard<std::mutex> lock(_asset_db_mutex);
        Queue<Asset *> pending;
        while (!s_pending_save_assets.empty())
        {
            Asset *queued = s_pending_save_assets.front();
            s_pending_save_assets.pop();
            if (queued != asset) pending.push(queued);
        }
        s_pending_save_assets.swap(pending);
		if (ExistInAssetDB(asset->_asset_path))
		{
			UnregisterSubAssets(asset->GetGuid());
			if (asset->_p_obj)
			{
				_object_to_asset.erase(asset->_p_obj->ID());
			}
			_asset_looktable.erase(asset->_asset_path);
			_asset_registry.Unregister(asset->GetGuid());
			_global_resources.erase(asset->_asset_path);
			_asset_db.erase(asset->GetGuid());
			RebuildResourceLookups();
		}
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

    Ref<Object> ResourceMgr::FindRuntimeResource(u32 object_id) const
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
                if (_runtime_resource_ids.contains(runtime_id) || _global_resources.contains(runtime_id) || _asset_looktable.contains(runtime_id))
                    return failure("runtime_id_conflict", "identifier is already registered; release it before reopening");
                if (_runtime_resource_objects.contains(obj->ID()) || _lut_global_resources.contains(obj->ID()) ||
                    _object_to_asset.contains(obj->ID()) || _sub_asset_guids.contains(obj.get()))
                    return failure("runtime_object_conflict", "object already has a registered identity");
                if (_asset_db.contains(guid) || _sub_assets.contains(guid) || _sub_asset_locations.contains(guid) || _runtime_resources.contains(guid))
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

	void ResourceMgr::RegisterResource(const String &asset_path, Ref<Object> obj, bool override)
	{
        CheckResourceKey(asset_path);

        {
            std::shared_lock runtime_lock(_runtime_resources_mutex);
            if (_runtime_resource_ids.contains(asset_path))
                throw std::logic_error("RegisterResource: transient ID is owned by RegisterRuntimeResource; release it first: " + asset_path);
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
			LOG_WARNING("RegisterResource: skip register {}", obj->Name());
		}
	}

	void ResourceMgr::UnRegisterResource(const String &asset_path)
	{
        if (asset_path.starts_with("runtime://"))
        {
            Guid runtime_guid;
            {
                std::shared_lock runtime_lock(_runtime_resources_mutex);
                if (auto runtime = _runtime_resource_ids.find(asset_path); runtime != _runtime_resource_ids.end())
                    runtime_guid = runtime->second;
            }
            if (!runtime_guid.IsEmpty())
            {
                ReleaseRuntimeResource(runtime_guid);
                return;
            }
        }
		std::lock_guard<std::mutex> lock(_asset_db_mutex);
		if (_global_resources.contains(asset_path))
		{
			auto &obj = _global_resources[asset_path];
			u32 ref_count = obj.use_count();
			_object_to_asset.erase(obj->ID());
			_global_resources.erase(asset_path);
			RebuildResourceLookups();
			LOG_WARNING("UnRegisterResource: {} ref count is {}", asset_path, ref_count - 1);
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

	void ResourceMgr::FormatLine(const String &line, String &key, String &value)
	{
		std::istringstream iss(line);
		if (std::getline(iss, key, ':') && std::getline(iss, value))
		{
			key.erase(key.begin(), std::find_if(key.begin(), key.end(), [](int ch)
												{ return !std::isspace(ch); }));
			value.erase(value.begin(), std::find_if(value.begin(), value.end(), [](int ch)
													{ return !std::isspace(ch); }));
		}
	}

	void ResourceMgr::ExtractCommonAssetInfo(const String &asset_path, String &name, Guid &guid, const Type *&type)
	{
		auto sys_path = ResourceMgr::GetResSysPath(asset_path);
		AssetDocumentHeader header;
		if (TryLoadAssetDocumentHeader(sys_path, header))
		{
			guid = Guid(header._guid);
			name = header._asset_name;
			type = FindAssetType(header._asset_type);
			return;
		}

		String data;
		if (FileManager::ReadFile(sys_path, data))
		{
			auto c = StringUtils::Split(data, "\n");
			guid = Guid(c[0].substr(c[0].find_first_of(":") + 2));
			name = c[2].substr(c[2].find_first_of(":") + 2);
			type = FindAssetType(c[1].substr(c[1].find_first_of(":") + 2));
		}
	}

	Ref<void> ResourceMgr::ImportResource(const Path &sys_path, const Path &target_dir, const ImportSetting &setting)
	{
		return ImportResourceImpl(sys_path, target_dir, &setting);
	}
        void ResourceMgr::SubmitTaskSync(ResourceTask task)
        {
                if (_is_shutting_down)
                        return;
                _sync_tasks.push([=]()
                                                 { task(); });
        }

        void ResourceMgr::SubmitTaskSync(ResourceTask task, std::function<void(bool)> callback)
        {
                if (_is_shutting_down)
                        return;
                _sync_tasks.push([=]()
                                                 { callback(task()); });
        }

        Ref<void> ResourceMgr::ImportResourceAsync(const Path &sys_path, const Path &target_dir,
                                                   const ImportSetting &setting, OnResourceTaskCompleted callback)
        {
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
            candidate->_external_asset_path = MakeStoredExternalAssetPath(external_asset_path);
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
            OnAssetDataBaseChanged();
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
			auto new_asset = CreateAsset(path, obj);
			if (new_asset == nullptr)
			{
				loaded_objects.pop();
				continue;
			}
            if (!existed) new_outputs.push_back(new_asset);
			if (ret_res == nullptr)
				ret_res = obj;
			new_asset->_external_asset_path = MakeStoredExternalAssetPath(external_asset_path);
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
				SetImportSetting(new_asset->_asset_path, *mesh_import_setting);
			}
			else if (obj->GetType() == Texture2D::StaticType() || obj->GetType() == Texture3D::StaticType())
			{
				auto tex_import_setting = dynamic_cast<const TextureImportSetting *>(resolved_setting);
				tex_import_setting = tex_import_setting ? tex_import_setting : &TextureImportSetting::Default();
				SetImportSetting(new_asset->_asset_path, *tex_import_setting);
			}
			LOG_INFO("Create asset at path {}", path);
			RegisterEmbeddedMaterialSubAssets(new_asset);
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
                const String uri = asset->_asset_path;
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
		OnAssetDataBaseChanged();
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

	void ResourceMgr::OnAssetDataBaseChanged()
	{
		for (auto &f: _asset_changed_callbacks)
		{
			f();
		}
	}

	void ResourceMgr::CaptureCpuAssetPayloadStats(CpuAssetPayloadStats &out_stats)
	{
		out_stats = CpuAssetPayloadStats{};
		out_stats._available = true;
		out_stats._coverage_note = "Known CPU asset containers under ResourceMgr only (Mesh vectors/BVH, Texture pixel staging, RuntimeCookedPayloads); does not cover general C++/STL allocations or force disk reads.";
		Vector<Ref<Object>> snapshot_objects;
		{
			std::lock_guard<std::mutex> lock(_asset_db_mutex);
			out_stats._asset_count = static_cast<u64>(_asset_db.size());
			out_stats._sub_asset_count = static_cast<u64>(_sub_assets.size());
			out_stats._runtime_cooked_payload_count = static_cast<u64>(_runtime_cooked_payloads.size());
			snapshot_objects.reserve(_global_resources.size() + _sub_assets.size());
			for (const auto &[path, obj] : _global_resources)
			{
				if (obj != nullptr)
					snapshot_objects.push_back(obj);
			}
			for (const auto &[guid, obj] : _sub_assets)
			{
				if (obj != nullptr)
					snapshot_objects.push_back(obj);
			}
		}

		// Deduplicate shared Ref<Object> pointers across _global_resources and _sub_assets without keeping locks or holding persistent refs.
		std::sort(snapshot_objects.begin(), snapshot_objects.end(), [](const Ref<Object> &a, const Ref<Object> &b) { return a.get() < b.get(); });
		snapshot_objects.erase(std::unique(snapshot_objects.begin(), snapshot_objects.end(),
										   [](const Ref<Object> &a, const Ref<Object> &b) { return a.get() == b.get(); }),
							   snapshot_objects.end());

		for (const auto &obj : snapshot_objects)
		{
			if (const auto *mesh = dynamic_cast<const Render::Mesh *>(obj.get()))
			{
				++out_stats._mesh_count;
				u64 used_bytes = 0u;
				u64 cap_bytes = 0u;
				auto add_vec = [&](const auto &vec, u64 elem_size)
				{
					used_bytes += static_cast<u64>(vec.size()) * elem_size;
					cap_bytes += static_cast<u64>(vec.capacity()) * elem_size;
				};
				const auto verts = mesh->GetVertices();
				const auto norms = mesh->GetNormals();
				const auto tangs = mesh->GetTangents();
				const auto cols = mesh->GetColors();
				used_bytes += static_cast<u64>(verts.size()) * sizeof(Vector3f);
				cap_bytes += static_cast<u64>(verts.size()) * sizeof(Vector3f);
				used_bytes += static_cast<u64>(norms.size()) * sizeof(Vector3f);
				cap_bytes += static_cast<u64>(norms.size()) * sizeof(Vector3f);
				used_bytes += static_cast<u64>(tangs.size()) * sizeof(Vector4f);
				cap_bytes += static_cast<u64>(tangs.size()) * sizeof(Vector4f);
				used_bytes += static_cast<u64>(cols.size()) * sizeof(Color);
				cap_bytes += static_cast<u64>(cols.size()) * sizeof(Color);
				for (u8 uv_ch = 0u; uv_ch < Render::Mesh::kMaxUVChannels; ++uv_ch)
				{
					const auto uvs = mesh->GetUVs(uv_ch);
					used_bytes += static_cast<u64>(uvs.size()) * sizeof(Vector2f);
					cap_bytes += static_cast<u64>(uvs.size()) * sizeof(Vector2f);
				}
				for (u16 sub = 0u; sub < mesh->SubmeshCount(); ++sub)
				{
					const auto indices = mesh->GetIndices(sub);
					used_bytes += static_cast<u64>(indices.size()) * sizeof(u32);
					cap_bytes += static_cast<u64>(indices.size()) * sizeof(u32);
				}
				const auto bounds = mesh->BoundBox();
				add_vec(bounds, sizeof(AABB));
				const auto tri_bounds = mesh->GetTriangleBounds();
				used_bytes += static_cast<u64>(tri_bounds.size()) * sizeof(AABB);
				cap_bytes += static_cast<u64>(tri_bounds.size()) * sizeof(AABB);
				const auto bvh = mesh->GetBVHNodes();
				used_bytes += static_cast<u64>(bvh.size()) * sizeof(BVHNode);
				cap_bytes += static_cast<u64>(bvh.size()) * sizeof(BVHNode);
				out_stats._mesh_cpu_bytes += used_bytes;
				out_stats._mesh_cpu_capacity_bytes += cap_bytes;
			}
			else if (const auto *tex = dynamic_cast<const Render::Texture *>(obj.get()))
			{
				++out_stats._texture_count;
				const auto phys = tex->GetPhysicalTextureDesc();
				if (phys._extent._width > 0u && phys._extent._height > 0u)
				{
					u64 tex_bytes = 0u;
					for (u16 mip = 0u; mip < tex->MipmapLevel(); ++mip)
					{
						if (!tex->IsValidMipmap(mip))
							continue;
						const u32 mw = std::max<u32>(1u, phys._extent._width >> mip);
						const u32 mh = std::max<u32>(1u, phys._extent._height >> mip);
						const u32 md = phys._dimension == RHI::ETextureDimension::k3D ? std::max<u32>(1u, phys._extent._depth >> mip) : 1u;
						RHI::FormatFootprint fp{};
						if (RHI::CalculateFormatFootprint(phys._format, mw, mh, md, fp) == RHI::EFormatStatus::kSuccess)
							tex_bytes += fp._total_bytes * std::max<u32>(1u, phys._array_layers);
					}
					out_stats._texture_cpu_bytes += tex_bytes;
				}
			}
			else if (dynamic_cast<const Render::Shader *>(obj.get()) != nullptr || dynamic_cast<const Render::ComputeShader *>(obj.get()) != nullptr)
			{
				++out_stats._shader_count;
			}
			else if (dynamic_cast<const Render::Material *>(obj.get()) != nullptr)
			{
				++out_stats._material_count;
			}
		}
		out_stats._total_tracked_cpu_bytes = out_stats._mesh_cpu_bytes + out_stats._texture_cpu_bytes;
		out_stats._total_tracked_cpu_capacity_bytes = out_stats._mesh_cpu_capacity_bytes + out_stats._texture_cpu_bytes;
	}
}// namespace Ailu
