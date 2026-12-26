#include "Framework/Common/StringConversion.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Color.h"
#include "Render/Camera.h"
#include "Render/Material.h"
#include "Render/Texture.h"
#include "Objects/Object.h"
#include "Framework/Interface/ImportSettings.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetRegistry.h"
#include "LiveLinkSession.h"
#include "LiveLinkProtocol.h"
#include "LiveLinkMeshPayload.h"
#include "Assets/AssetEditor.h"
#include <stdexcept>
#include "Framework/Common/Application.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Math/Guid.h"
#include "Render/Mesh.h"
#include "Render/Shader.h"
#include "Render/ShaderNameRegistry.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/EntitySerializer.h"
#include <document.h>
#include <stringbuffer.h>
#include <writer.h>
#include <bit>
#include <array>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <limits>
#include <map>
#include <string_view>

using Ailu::Render::Mesh;

namespace Ailu
{
    namespace
    {
        using Scene = SceneManagement::Scene;
        constexpr std::string_view kLiveLinkRootPrefix = "__BlenderLiveLink_";
        constexpr char kMeshConsumerChannel[] = "BlenderLiveLink.Mesh";
        constexpr char kWorldConsumerChannel[] = "BlenderLiveLink.World";

        Ref<const SceneManagement::ResolvedAssetSet> PrepareConsumerAssets(std::span<const Ref<Object>> objects)
        {
            auto prepared = SceneManagement::CreateResolvedAssetSet();
            prepared->_bindings.reserve(objects.size());
            auto &resources = AssetSystem::Get();
            for (const auto &object : objects)
            {
                if (!object)
                    continue;
                const auto guid = resources.GetAssetGuid(object.get());
                // Unregistered transient geometry and checker fallbacks have no durable owner to demand.
                if (guid.IsEmpty())
                    continue;
                if (std::any_of(prepared->_bindings.begin(), prepared->_bindings.end(),
                                [&guid](const AssetReferenceBinding &binding) { return binding._guid == guid; }))
                    continue;
                auto binding = resources.BindAssetReference(guid);
                if (!binding._pin || binding._handle.ResolveMutableSnapshot() != object)
                    throw std::runtime_error("Live Link consumer asset is no longer current");
                prepared->_bindings.push_back(std::move(binding));
            }
            return prepared;
        }

        bool IsSourceGuid(std::string_view value) noexcept
        {
            if (value.size() != 36u) return false;
            for (size_t index = 0u; index < value.size(); ++index)
            {
                if (index == 8u || index == 13u || index == 18u || index == 23u)
                {
                    if (value[index] != '-') return false;
                }
                else if (!std::isxdigit(static_cast<unsigned char>(value[index]))) return false;
            }
            return true;
        }

        bool TryNativePath(std::string_view utf8_path, Path &out_path)
        {
            return PathUtils::TryPathFromUtf8(StringView(utf8_path.data(), utf8_path.size()), out_path);
        }

        using PendingTextureSave = LiveLinkPendingTexture;

        TextureImportSetting MaterialTextureSettings(const rapidjson::Value &document, Render::ETextureUsage usage)
        {
            TextureImportSetting settings;
            settings._content = usage == Render::ETextureUsage::kNormal ? ETextureContent::kNormal
                : (usage == Render::ETextureUsage::kAlbedo || usage == Render::ETextureUsage::kEmission
                   ? ETextureContent::kColor : ETextureContent::kData);
            settings._is_srgb = settings._content == ETextureContent::kColor;
            const auto mode = document.FindMember("normal_mode");
            if (usage == Render::ETextureUsage::kNormal && mode != document.MemberEnd() && mode->value.IsString()
                && std::string_view(mode->value.GetString(), mode->value.GetStringLength()) == "OBJECT_BOX_HEIGHT")
            {
                const auto srgb = document.FindMember("normal_height_srgb");
                settings._is_srgb = srgb != document.MemberEnd() && srgb->value.IsBool() && srgb->value.GetBool();
                settings._content = settings._is_srgb ? ETextureContent::kColor : ETextureContent::kData;
                settings._sampler_desc._address_u = Render::EWrapMode::kRepeat;
                settings._sampler_desc._address_v = Render::EWrapMode::kRepeat;
                settings._sampler_desc._address_w = Render::EWrapMode::kRepeat;
                settings._sampler_desc._filter = Render::EFilterMode::kAnisotropic;
            }
            settings._compression = ETextureCompression::kNone;
            return settings;
        }

        String TextureReuseKey(const Path &path, const TextureImportSetting &settings, const String &hash, String role = "Texture")
        {
            String extension;
            if (!PathUtils::TryPathToUtf8(path.extension(), extension))
                throw std::runtime_error("Live Link source extension cannot form a UTF-8 decoder identity");
            return LiveLinkReuse::TextureContentKey(std::move(extension), settings, hash, std::move(role));
        }

        bool ResolveOwnedSource(const AssetStorage &storage, const AssetRecord &record, Path &source_path)
        {
            const auto *mount = storage.FindMount(EAssetDomain::kProject);
            if (!mount || record._domain != EAssetDomain::kProject || record._source_reference.empty())
                return false;
            String source = PathUtils::FormatFilePath(record._source_reference);
            if (!PathUtils::IsSystemPath(source))
            {
                // Match the existing handler contract: a bare filename is relative to its document owner, not the process CWD.
                if (source.find('/') == String::npos)
                    source = record._uri.substr(0u, record._uri.find_last_of('/') + 1u) + source;
                String canonical;
                if (!AssetStorage::NormalizeUri(source, canonical, EAssetDomain::kProject)
                    || AssetStorage::GetDomain(canonical) != EAssetDomain::kProject)
                    return false;
                source = std::move(canonical);
            }
            const Path root = std::filesystem::weakly_canonical(mount->_asset_root).lexically_normal();
            const Path resolved = std::filesystem::weakly_canonical(storage.ResolvePath(source)).lexically_normal();
            const Path relative = resolved.lexically_relative(root);
            if (relative.empty() || relative.is_absolute() || *relative.begin() == ".." || relative == ".")
                return false;
            source_path = resolved;
            return true;
        }


        bool IsLiveLinkRoot(const ECS::TagComponent& tag) noexcept
        {
            const std::string_view name(tag._name);
            return !tag._source_scene_guid.empty() && tag._source_object_guid.empty()
                && name.starts_with(kLiveLinkRootPrefix);
        }

        bool ReadString(const rapidjson::Value& object, const char* key, std::string& value)
        {
            const auto iter = object.FindMember(key);
            if (iter == object.MemberEnd() || !iter->value.IsString())
                return false;
            value.assign(iter->value.GetString(), iter->value.GetStringLength());
            return true;
        }

        bool ReadVector3(const rapidjson::Value& object, const char* key, Vector3f& value)
        {
            const auto iter = object.FindMember(key);
            if (iter == object.MemberEnd() || !iter->value.IsArray() || iter->value.Size() != 3u)
                return false;
            for (rapidjson::SizeType index = 0; index < 3u; ++index)
            {
                if (!iter->value[index].IsNumber())
                    return false;
            }
            value = Vector3f(iter->value[0].GetFloat(), iter->value[1].GetFloat(), iter->value[2].GetFloat());
            return true;
        }

        bool ReadQuaternion(const rapidjson::Value& object, Quaternion& value)
        {
            const auto iter = object.FindMember("rotation");
            if (iter == object.MemberEnd() || !iter->value.IsArray() || iter->value.Size() != 4u)
                return false;
            for (rapidjson::SizeType index = 0; index < 4u; ++index)
            {
                if (!iter->value[index].IsNumber())
                    return false;
            }
            const f32 x = iter->value[0].GetFloat();
            const f32 y = iter->value[1].GetFloat();
            const f32 z = iter->value[2].GetFloat();
            const f32 w = iter->value[3].GetFloat();
            const f32 length = std::sqrt(x * x + y * y + z * z + w * w);
            if (!std::isfinite(length) || length < 1.0e-6f)
                return false;
            value = Quaternion(x / length, y / length, z / length, w / length);
            return true;
        }

        Scene* ActiveEditScene() noexcept
        {
            if (Application::Get()._is_playing_mode)
                return nullptr;
            auto& manager = SceneManagement::SceneMgr::Get();
            if (manager.IsTemporaryScene())
                return nullptr;
            return manager.ActiveScene();
        }

        template<typename T>
        bool ReadValue(const std::vector<unsigned char>& payload, size_t& offset, T& value)
        {
            if (offset > payload.size() || sizeof(T) > payload.size() - offset)
                return false;
            if constexpr (sizeof(T) == 4u && std::is_floating_point_v<T>)
            {
                u32 bits = static_cast<u32>(payload[offset])
                    | (static_cast<u32>(payload[offset + 1u]) << 8u)
                    | (static_cast<u32>(payload[offset + 2u]) << 16u)
                    | (static_cast<u32>(payload[offset + 3u]) << 24u);
                value = std::bit_cast<T>(bits);
            }
            else
            {
                using U = std::make_unsigned_t<T>;
                U bits = 0u;
                for (size_t byte = 0u; byte < sizeof(T); ++byte)
                    bits |= static_cast<U>(payload[offset + byte]) << (byte * 8u);
                value = static_cast<T>(bits);
            }
            offset += sizeof(T);
            return true;
        }
    }

    namespace
    {
        bool CurrentMeshMatches(const Render::Mesh &mesh, std::span<const unsigned char> geometry, const std::vector<u32> &material_slots)
        {
            size_t offset = 0u;
            const auto read = [&](auto &value)
            {
                if (sizeof(value) > geometry.size() - offset)
                    return false;
                std::memcpy(&value, geometry.data() + offset, sizeof(value));
                offset += sizeof(value);
                return true;
            };
            u32 vertex_count = 0u, submesh_count = 0u;
            std::array<f32, 6u> bounds{};
            if (!read(vertex_count) || !read(submesh_count) || mesh.SubmeshCount() != submesh_count
                || material_slots.size() != submesh_count || mesh.BoundBox().empty())
                return false;
            for (auto &value : bounds)
            {
                if (!read(value))
                    return false;
            }
            const auto &current_bounds = mesh.GetBoundBox();
            const std::array<f32, 6u> actual{current_bounds._min.x, current_bounds._min.y, current_bounds._min.z,
                                             current_bounds._max.x, current_bounds._max.y, current_bounds._max.z};
            if (std::memcmp(bounds.data(), actual.data(), sizeof(bounds)) != 0)
                return false;
            const auto equal_stream = [&](auto values, size_t expected_count)
            {
                const auto bytes = values.size_bytes();
                if (values.size() != expected_count || bytes > geometry.size() - offset
                    || (bytes != 0u && std::memcmp(values.data(), geometry.data() + offset, bytes) != 0))
                    return false;
                offset += bytes;
                return true;
            };
            if (!equal_stream(mesh.GetVertices(), vertex_count) || !equal_stream(mesh.GetNormals(), vertex_count)
                || !equal_stream(mesh.GetTangents(), vertex_count) || !equal_stream(mesh.GetUVs(), vertex_count))
                return false;
            for (u32 index = 0u; index < submesh_count; ++index)
            {
                u32 slot = 0u, index_count = 0u;
                if (!read(slot) || !read(index_count) || slot != material_slots[index]
                    || !equal_stream(mesh.GetIndices(static_cast<u16>(index)), index_count))
                    return false;
            }
            return offset == geometry.size();
        }
    }

    void LiveLinkSession::Apply(const LiveLinkCommand& command) noexcept
    {
        _last_apply_succeeded = false;
        try
        {
            if (command._type == ELiveLinkCommandType::kClientDisconnected)
            {
                ResetSceneState(_reuse_enabled);
                return;
            }
            if (command._type == ELiveLinkCommandType::kQueueOverflow)
            {
                ResetSceneState(_reuse_enabled);
                return;
            }
            if (command._type != ELiveLinkCommandType::kMessage)
                return;
            const auto type = static_cast<ELiveLinkMessageType>(command._message_type);
            const bool first_full_sync = type == ELiveLinkMessageType::kFullSyncBegin && !_first_full_sync_seen;
            if (type == ELiveLinkMessageType::kFullSyncBegin)
                _first_full_sync_seen = true;
            if (command._message_type == static_cast<unsigned short>(ELiveLinkMessageType::kObjectUpsert))
            {
                _last_object_upsert_succeeded = false;
                _last_object_reparent_succeeded = false;
                _last_object_reparent_diagnostic.clear();
            }

            Scene* active_scene = ActiveEditScene();
            if (active_scene == nullptr)
            {
                ResetSceneState(_reuse_enabled);
                return;
            }
            if (_scene != nullptr && (_staging_scene ? _target_scene != active_scene || active_scene->ID() != _target_scene_id
                                                    : _scene != active_scene))
                ResetSceneState();
            else if (_scene != nullptr && _reuse_enabled && !ReuseScopeMatches(*active_scene))
                ResetSceneState();

            if (type == ELiveLinkMessageType::kFullSyncBegin)
            {
                _prototype_assets.clear();
                rapidjson::Document document;
                document.Parse(reinterpret_cast<const char*>(command._payload.data()), command._payload.size());
                std::string session_guid;
                if (!document.IsObject() || !ReadString(document, "session_guid", session_guid))
                {
                    ResetSceneState(_reuse_enabled);
                    return;
                }
                _last_apply_succeeded = Begin(session_guid);
                if (!_last_apply_succeeded)
                {
                    ResetSceneState(_reuse_enabled);
                    return;
                }
                const auto mode = document.FindMember("sync_mode");
                _preview_mode = mode != document.MemberEnd() && mode->value.IsString() && std::string_view(mode->value.GetString()) == "preview";
                _residency_batch = AssetSystem::Get().BeginResidencyObservationBatch();
                _cold_source_active = first_full_sync && _preview_mode;
                _last_sync_hashless = _cold_source_active;
                if (_cold_source_active)
                {
                    _cold_batch_id = Guid::Generate().ToString();
                }
            }
            else if (_scene == nullptr || _needs_full_resync)
            {
                _prototype_assets.clear();
                return; // Never apply a delta to a different scene or an interrupted baseline.
            }
            else if (type == ELiveLinkMessageType::kObjectUpsert)
            {
                _last_apply_succeeded = _last_object_upsert_succeeded = UpsertObject(std::string(
                    reinterpret_cast<const char*>(command._payload.data()), command._payload.size()));
            }
            else if (type == ELiveLinkMessageType::kObjectDelete)
            {
                rapidjson::Document document;
                document.Parse(reinterpret_cast<const char*>(command._payload.data()), command._payload.size());
                std::string guid;
                if (document.IsObject() && ReadString(document, "guid", guid))
                {
                    _last_apply_succeeded = true;
                    const auto iter = _entities.find(guid);
                    if (iter != _entities.end())
                    {
                        _scene->RemoveObject(iter->second);
                        _meshes.erase(guid);
                        _mesh_cache.Prune();
                        _mesh_revisions.erase(guid);
                        _mesh_material_slots.erase(guid);
                        RemoveObjectMaterialGuids(guid);
                        _object_types.erase(guid);
                        _entities.erase(iter);
                        _parent_guids.erase(guid);
                    }
                }
            }
            else if (type == ELiveLinkMessageType::kMeshUpsert)
                _last_apply_succeeded = UpsertMesh(command._payload);
            else if (type == ELiveLinkMessageType::kMeshPrototypeUpsert)
                _last_apply_succeeded = UpsertMesh(command._payload, true);
            else if (type == ELiveLinkMessageType::kMeshStaticBatchUpsert)
                _last_apply_succeeded = UpsertMesh(command._payload, true, true);
            else if (type == ELiveLinkMessageType::kInstanceBatchUpsert)
                _last_apply_succeeded = UpsertInstanceBatch(std::string(
                    reinterpret_cast<const char*>(command._payload.data()), command._payload.size()));
            else if (type == ELiveLinkMessageType::kMaterialUpsert)
                _last_apply_succeeded = UpsertMaterial(std::string(reinterpret_cast<const char*>(command._payload.data()),
                    command._payload.size()));
            else if (type == ELiveLinkMessageType::kLightUpsert)
                _last_apply_succeeded = UpsertLight(std::string(reinterpret_cast<const char*>(command._payload.data()),
                    command._payload.size()));
            else if (type == ELiveLinkMessageType::kCameraUpsert)
                _last_apply_succeeded = UpsertCamera(std::string(reinterpret_cast<const char*>(command._payload.data()),
                    command._payload.size()));
            else if (type == ELiveLinkMessageType::kSceneSettingsUpsert)
                _last_apply_succeeded = UpsertSceneSettings(std::string(
                    reinterpret_cast<const char*>(command._payload.data()), command._payload.size()));
            else if (type == ELiveLinkMessageType::kWorldUpsert)
                _last_apply_succeeded = UpsertWorld(std::string(
                    reinterpret_cast<const char*>(command._payload.data()), command._payload.size()));
            else if (type == ELiveLinkMessageType::kFullSyncEnd)
            {
                _last_apply_succeeded = _full_sync_active && !_needs_full_resync;
                End();
                _last_apply_succeeded &= !_needs_full_resync;
            }
            else
                _last_apply_succeeded = true;
            if (_full_sync_active && !_last_apply_succeeded) _full_sync_failed = true;
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR("[BlenderLiveLink] Apply exception: type={}, sequence={}: {}", command._message_type,
                command._sequence, exception.what());
            _last_apply_succeeded = false;
            _needs_full_resync = true;
        }
        catch (...)
        {
            LOG_ERROR("[BlenderLiveLink] Apply exception: type={}, sequence={}: unknown exception",
                command._message_type, command._sequence);
            _last_apply_succeeded = false;
            _needs_full_resync = true;
        }
        if (!_last_apply_succeeded || _needs_full_resync)
        {
            _prototype_assets.clear();
            if (_staging_scene)
                ResetSceneState(_reuse_enabled);
            else if (_needs_full_resync || _full_sync_failed)
                FinishColdSourceBatch();
        }
    }

    String LiveLinkSession::AssetPath(const std::string& category, const std::string& guid) const
    {
        return "project://BlenderLiveLink/" + _session_guid + "/" + category + "/" + guid + ".alasset";
    }

    const LiveLinkReuse::SourceLease &LiveLinkSession::ColdSourceLease(const Path &path)
    {
        auto &lease = _cold_source_leases[path];
        if (!lease)
            lease = std::make_unique<LiveLinkReuse::SourceLease>(path, nullptr, false);
        return *lease;
    }

    String LiveLinkSession::SourceTextureKey(const Path &path, const TextureImportSetting &settings, const String &hash, String role) const
    {
        if (!UseColdSources())
            return TextureReuseKey(path, settings, hash, std::move(role));
        String path_text;
        if (!PathUtils::TryPathToUtf8(path, path_text))
            throw std::runtime_error("Live Link texture path cannot form a UTF-8 identity");
        String key = "BlenderColdTexture/1;" + _cold_batch_id;
        LiveLinkReuse::AppendValue(key, role.size());
        key += role;
        LiveLinkReuse::AppendValue(key, path_text.size());
        key += path_text;
        key += LiveLinkReuse::TextureRecipe(settings);
        return key;
    }

    void LiveLinkSession::FinishColdSourceBatch() noexcept
    {
        _cold_source_active = false;
        _cold_source_leases.clear();
        _cold_batch_id.clear();
        if (_residency_batch != 0u)
        {
            const u64 batch = _residency_batch;
            _residency_batch = 0u;
            try
            {
                AssetSystem::Get().EndResidencyObservationBatch(batch);
            }
            catch (...)
            {
                LOG_WARNING("[BlenderLiveLink] Residency observation batch could not be ended");
            }
        }
    }

    String LiveLinkSession::NewTextureVersionPath(const String &cache_key) const
    {
        auto &resources = AssetSystem::Get();
        const String stem = cache_key.starts_with("BlenderColdTexture/1;")
            ? Guid::Generate().ToString() : LiveLinkReuse::TextureVersionName(cache_key);
        for (u32 attempt = 0u; attempt < 32u; ++attempt)
        {
            const String uri = AssetPath("Textures", stem + (attempt == 0u ? String{} : "_" + Guid::Generate().ToString().substr(0u, 8u)));
            std::error_code error;
            const bool exists = std::filesystem::exists(resources.Storage().ResolvePath(uri), error);
            if (error)
                throw std::runtime_error("Live Link texture version destination cannot be inspected");
            if (!exists && !resources.Database().Find(uri))
                return uri;
            // No valid cache fact proved this existing document. Preserve it and all previous consumers, including hash-name collisions.
            CpuDiagnosticCollector::Count("live_link.texture_version_uri_conflicts");
        }
        throw std::runtime_error("Live Link texture version could not find an unused document URI");
    }

    void LiveLinkSession::PrepareReuseScope(Scene &scene, const std::string &source_guid)
    {
        auto &resources = AssetSystem::Get();
        const auto *mount = resources.Storage().FindMount(EAssetDomain::kProject);
        const char *reuse = std::getenv("AILU_BLENDER_RESOURCE_REUSE");
        _reuse_enabled = reuse == nullptr || std::string_view(reuse) != "0";
        String scope = "BlenderResources/1;" + source_guid;
        if (mount)
        {
            String root, database;
            if (!PathUtils::TryPathToUtf8(mount->_asset_root.lexically_normal(), root)
                || !PathUtils::TryPathToUtf8(mount->_database_path.lexically_normal(), database))
                _reuse_enabled = false;
            LiveLinkReuse::AppendValue(scope, root.size());
            scope += root;
            LiveLinkReuse::AppendValue(scope, database.size());
            scope += database;
        }
        else
            _reuse_enabled = false;
        if (!_reuse_enabled || scope != _reuse_scope || !ReuseScopeMatches(scene))
        {
            _reuse_facts.Clear();
            _mesh_cache.Clear();
            CpuDiagnosticCollector::Count("live_link.reuse_scope_clears");
        }
        _reuse_scope = std::move(scope);
        _reuse_mount_epoch = resources.Storage().MountEpoch();
        _reuse_scene_id = scene.ID();
        _reuse_registry = resources.GetAssetRegistry().GetLifetime();
        CpuDiagnosticCollector::Count(_reuse_enabled ? "live_link.resource_reuse_enabled" : "live_link.resource_reuse_disabled");
    }

    bool LiveLinkSession::ReuseScopeMatches(Scene &scene) const
    {
        const auto &resources = AssetSystem::Get();
        return _reuse_scene_id == scene.ID() && _reuse_mount_epoch == resources.Storage().MountEpoch()
            && _reuse_registry.lock() == resources.GetAssetRegistry().GetLifetime();
    }

    String LiveLinkSession::CurrentReuseSemantic(const Ref<Object> &object, String document) const
    {
        if (const auto material = std::dynamic_pointer_cast<Render::Material>(object))
        {
            const auto append_text = [&document](const String &value)
            {
                LiveLinkReuse::AppendValue(document, value.size());
                document += value;
            };
            append_text(material->ShaderGuid().ToString());
            LiveLinkReuse::AppendValue(document, material->GetCullMode());
            LiveLinkReuse::AppendValue(document, material->SurfaceType());
            LiveLinkReuse::AppendValue(document, material->GetShader() ? material->GetShader()->ID() : ObjectId{});
            const auto append_properties = [&append_text, &document](const auto &properties)
            {
                LiveLinkReuse::AppendValue(document, properties.size());
                for (const auto &[name, value] : properties)
                {
                    append_text(name);
                    LiveLinkReuse::AppendValue(document, value);
                }
            };
            if (material->GetShader())
            {
                append_properties(material->GetAllFloatValue());
                append_properties(material->GetAllVectorValue());
                append_properties(material->GetAllIntVectorValue());
                append_properties(material->GetAllUintValue());
            }
            for (const auto &keyword : material->SavedKeyworkds())
                append_text(keyword);
            for (const auto &[name, guid] : material->TextureGuids())
            {
                append_text(name);
                append_text(guid.ToString());
            }
            for (const auto &[property, texture] : material->BoundTextures())
            {
                LiveLinkReuse::AppendValue(document, property);
                LiveLinkReuse::AppendValue(document, texture ? texture->ID() : ObjectId{});
                TextureImportSetting sampling;
                sampling._sampler_desc = material->GetTextureSamplerDesc(property);
                document += LiveLinkReuse::TextureRecipe(sampling);
            }
            for (const auto usage : {Render::ETextureUsage::kAlbedo, Render::ETextureUsage::kNormal, Render::ETextureUsage::kEmission,
                                    Render::ETextureUsage::kRoughness, Render::ETextureUsage::kMetallic, Render::ETextureUsage::kSpecular})
            {
                LiveLinkReuse::AppendValue(document, material->MainTex(usage) ? material->MainTex(usage)->ID() : ObjectId{});
                LiveLinkReuse::AppendValue(document, material->GetTextureUVTransform(usage));
            }
        }
        else if (const auto texture = std::dynamic_pointer_cast<Render::Texture2D>(object))
        {
            CpuDiagnosticScope snapshot_scope("live_link.reuse_texture_snapshot_hash");
            LiveLinkReuse::AppendValue(document, texture->Width());
            LiveLinkReuse::AppendValue(document, texture->Height());
            LiveLinkReuse::AppendValue(document, texture->MipmapLevel());
            LiveLinkReuse::AppendValue(document, texture->PixelFormat());
            LiveLinkReuse::AppendValue(document, texture->Dimension());
            LiveLinkReuse::AppendValue(document, texture->sRGB());
            LiveLinkReuse::AppendValue(document, texture->Readble());
            TextureImportSetting actual_sampling;
            actual_sampling._sampler_desc = texture->GetSamplerDesc();
            document += LiveLinkReuse::TextureRecipe(actual_sampling);
            LiveLinkReuse::DigestBuilder hash;
            u64 total_bytes = 0u;
            for (u16 mip = 0u; mip < texture->MipmapLevel(); ++mip)
            {
                const auto bytes = texture->TryGetCpuMipData(mip);
                if (bytes.empty())
                    throw std::runtime_error("Live Link cannot prove a texture snapshot without its canonical CPU mip bytes");
                const auto size = bytes.size();
                hash.Add(&size, sizeof(size));
                hash.Add(bytes.data(), size);
                total_bytes += size;
            }
            document += hash.Finish();
            CpuDiagnosticCollector::Count("live_link.reuse_texture_snapshot_hash_bytes", total_bytes);
        }
        else if (const auto mesh = std::dynamic_pointer_cast<Render::Mesh>(object))
        {
            CpuDiagnosticScope snapshot_scope("live_link.reuse_mesh_snapshot_hash");
            LiveLinkReuse::DigestBuilder hash;
            const auto submesh_count = mesh->SubmeshCount();
            const auto bounds_count = mesh->BoundBox().size();
            hash.Add(&submesh_count, sizeof(submesh_count));
            hash.Add(&bounds_count, sizeof(bounds_count));
            const auto add_stream = [&](auto values)
            {
                const size_t count = values.size();
                hash.Add(&count, sizeof(count));
                hash.Add(values.data(), values.size_bytes());
            };
            add_stream(mesh->GetVertices());
            add_stream(mesh->GetNormals());
            add_stream(mesh->GetTangents());
            add_stream(mesh->GetColors());
            add_stream(mesh->GetUVs(0u));
            add_stream(mesh->GetUVs(1u));
            for (u16 index = 0u; index < mesh->SubmeshCount(); ++index)
                add_stream(mesh->GetIndices(index));
            for (const auto &bounds : mesh->BoundBox())
            {
                for (u32 index = 0u; index < 3u; ++index)
                {
                    hash.Add(&bounds._min.data[index], sizeof(f32));
                    hash.Add(&bounds._max.data[index], sizeof(f32));
                }
            }
            document += hash.Finish();
        }
        return document;
    }

    Ref<Object> LiveLinkSession::FindReusable(const String &key, const Type *type)
    {
        if (UseColdSources())
            return nullptr;
        if (!_reuse_enabled && type != Render::Mesh::StaticType())
            return nullptr;
        CpuDiagnosticScope lookup_scope("live_link.reuse_lookup");
        const char *failure_stage = "owner";
        try
        {
            const auto *fact = _reuse_facts.Find(key);
            if (!fact)
            {
                CpuDiagnosticCollector::Count("live_link.reuse_fact_misses");
                return nullptr;
            }
            auto object = fact->_object.lock();
            auto &resources = AssetSystem::Get();
            const auto current = resources.GetHandle<Object>(fact->_guid).ResolveMutableSnapshot();
            if (!current)
                CpuDiagnosticCollector::Count("live_link.reuse_fact_not_resident");
            const auto pending = _pending_assets.find(fact->_guid.ToString());
            const bool deferred = resources.Authoring().IsDeferred(fact->_guid);
            const auto record = resources.Database().Find(fact->_guid);
            const bool valid_owner = deferred
                ? pending != _pending_assets.end() && pending->second._revision == fact->_revision
                    && pending->second._edit_revision == resources.Authoring().EditState(fact->_guid)._revision
                    && record && record->_uri == fact->_uri
                : resources.Authoring().CanReuseSavedAsset(fact->_guid, fact->_uri, type, fact->_revision);
            if (fact->_type != type || !object || current != object || !valid_owner
                || resources.GetHandle<Object>(fact->_guid).GetRevision() != fact->_revision)
            {
                CpuDiagnosticCollector::Count("live_link.reuse_fact_invalid_current");
                return nullptr;
            }
            failure_stage = "semantic";
            if (CurrentReuseSemantic(object, {}) != fact->_semantic)
            {
                CpuDiagnosticCollector::Count("live_link.reuse_fact_invalid_semantic");
                return nullptr;
            }
            if (!fact->_source_hash.empty())
            {
                failure_stage = "source_path";
                Path source_path;
                if (deferred)
                    source_path = pending->second._external_source_path;
                else if (!record || !ResolveOwnedSource(resources.Storage(), *record, source_path))
                    return nullptr;
                if (source_path != fact->_source_path)
                {
                    CpuDiagnosticCollector::Count("live_link.reuse_fact_invalid_source_path");
                    return nullptr;
                }
                LiveLinkReuse::SourceLease source(source_path, &failure_stage);
                if (source.Digest() != fact->_source_hash)
                {
                    CpuDiagnosticCollector::Count("live_link.reuse_fact_invalid_source");
                    return nullptr;
                }
            }
            return object;
        }
        catch (...)
        {
            CpuDiagnosticCollector::Count("live_link.reuse_fact_validation_failures");
            if (std::strcmp(failure_stage, "source_open") == 0)
                CpuDiagnosticCollector::Count("live_link.reuse_fact_source_open_failures");
            else if (std::strcmp(failure_stage, "source_hash") == 0)
                CpuDiagnosticCollector::Count("live_link.reuse_fact_source_hash_failures");
            else if (std::strcmp(failure_stage, "source_path") == 0)
                CpuDiagnosticCollector::Count("live_link.reuse_fact_source_path_failures");
            else if (std::strcmp(failure_stage, "semantic") == 0)
                CpuDiagnosticCollector::Count("live_link.reuse_fact_semantic_failures");
            else
                CpuDiagnosticCollector::Count("live_link.reuse_fact_owner_failures");
            return nullptr;
        }
    }

    void LiveLinkSession::RememberReusable(const String &key, const Ref<Object> &object, String input, String source_hash) noexcept
    {
        if (UseColdSources())
            return;
        if (!object || (!_reuse_enabled && object->GetType() != Render::Mesh::StaticType()))
            return;
        try
        {
            auto &resources = AssetSystem::Get();
            LiveLinkReuse::Fact fact;
            fact._guid = resources.GetAssetGuid(object.get());
            const auto record = resources.Database().Find(fact._guid);
            if (!record)
                return;
            fact._uri = record->_uri;
            fact._type = object->GetType();
            fact._revision = resources.GetHandle<Object>(fact._guid).GetRevision();
            const auto pending = _pending_assets.find(fact._guid.ToString());
            const bool deferred = resources.Authoring().IsDeferred(fact._guid);
            if (deferred)
            {
                if (pending == _pending_assets.end() || pending->second._revision != fact._revision
                    || pending->second._object.lock() != object)
                    return;
                pending->second._reuse_key = key;
                pending->second._reuse_input = input;
            }
            else if (!resources.Authoring().CanReuseSavedAsset(fact._guid, fact._uri, fact._type, fact._revision))
            {
                CpuDiagnosticCollector::Count("live_link.reuse_fact_admission_not_durable");
                return;
            }
            fact._object = object;
            fact._semantic = CurrentReuseSemantic(object, {});
            fact._input = std::move(input);
            if (!source_hash.empty())
            {
                if (deferred)
                    fact._source_path = pending->second._external_source_path;
                else if (!ResolveOwnedSource(resources.Storage(), *record, fact._source_path))
                {
                    CpuDiagnosticCollector::Count("live_link.reuse_fact_admission_source_path_failures");
                    return;
                }
                fact._source_hash = std::move(source_hash);
            }
            CpuDiagnosticCollector::Count(_reuse_facts.Store(key, std::move(fact)) ? "live_link.reuse_fact_admissions"
                                                                               : "live_link.reuse_fact_budget_rejections");
        }
        catch (...)
        {
            CpuDiagnosticCollector::Count("live_link.reuse_fact_admission_failures");
        }
    }

    bool LiveLinkSession::AppendMaterialDependencies(String &signature, const Ref<Render::Material> &material) const
    {
        auto &resources = AssetSystem::Get();
        const auto material_guid = resources.GetAssetGuid(material.get());
        if (material_guid.IsEmpty())
            return false;
        const auto shader_guid = resources.GetAssetGuid(material->GetShader());
        const auto shader_handle = resources.GetHandle<Render::Shader>(shader_guid);
        const auto shader_state = shader_handle.ReadState();
        if (shader_guid.IsEmpty() || shader_handle.ResolveMutableSnapshot().get() != material->GetShader()
            || shader_state._state != EAssetLoadState::kReady || shader_state._last_update_failed
            || resources.Authoring().EditState(shader_guid).IsDirty())
            return false;
        signature += "Shader/" + shader_guid.ToString();
        LiveLinkReuse::AppendValue(signature, shader_state._revision);
        LiveLinkReuse::AppendValue(signature, shader_state._slot_generation);
        const auto dependencies = resources.GetAssetRegistry().GetDependencies(resources.GetHandle<Render::Material>(material_guid));
        for (const auto &dependency : dependencies)
        {
            if (dependency._guid.IsEmpty())
                continue;
            const auto handle = resources.GetHandle<Object>(dependency._guid);
            const auto state = handle.ReadState();
            if (!handle.Resolve() || state._state != EAssetLoadState::kReady || state._last_update_failed
                || (resources.Authoring().EditState(dependency._guid).IsDirty() && !resources.Authoring().IsDeferred(dependency._guid)))
                return false;
            const auto guid = dependency._guid.ToString();
            signature.append(guid);
            LiveLinkReuse::AppendValue(signature, state._revision);
            LiveLinkReuse::AppendValue(signature, state._slot_generation);
        }
        return true;
    }

    bool LiveLinkSession::Begin(const std::string& session_guid)
    {
        CpuDiagnosticScope diagnostic_scope("live_link.begin");
        PROFILE_BLOCK_CPU("live_link.begin");
        Scene* active_scene = ActiveEditScene();
        const Guid parsed_guid(session_guid);
        if (!active_scene || !IsSourceGuid(session_guid)) return false;
        // A fresh Begin must not clear resync/failure state while an asset batch still needs recovery.
        String recovery_error;
        if (!AssetSystem::Get().Authoring().RecoverPendingBatch(EAssetDomain::kProject, recovery_error))
        {
            LOG_ERROR("[BlenderLiveLink] Begin rejected: project asset batch recovery failed: {}", recovery_error);
            _needs_full_resync = true;
            _full_sync_failed = true;
            return false;
        }
        // Forget runtime handles without deleting the durable imported scene.
        ResetSceneState(true);
        PrepareReuseScope(*active_scene, parsed_guid.ToString());
        _target_scene = active_scene;
        _target_scene_id = active_scene->ID();
        _staging_scene = MakeRef<Scene>("Blender Live Link staging", false);
        _scene = _staging_scene.get();
        _session_guid = parsed_guid.ToString();
        auto& registry = _scene->GetRegister();
        u32 index = 0u;
        for (const auto& tag : registry.View<ECS::TagComponent>())
        {
            const ECS::Entity entity = registry.GetEntity<ECS::TagComponent>(index++);
            if (tag._source_scene_guid != _session_guid) continue;
            if (IsLiveLinkRoot(tag))
                _root_entity = entity;
            else if (!tag._source_object_guid.empty())
            {
                _entities[tag._source_object_guid] = entity;
                if (registry.GetComponent<ECS::StaticMeshComponent>(entity)) _object_types[tag._source_object_guid] = "MESH";
                else if (registry.GetComponent<ECS::LightComponent>(entity)) _object_types[tag._source_object_guid] = "LIGHT";
                else if (registry.GetComponent<ECS::CCamera>(entity)) _object_types[tag._source_object_guid] = "CAMERA";
                else _object_types[tag._source_object_guid] = "EMPTY";
            }
        }
        if (_root_entity == ECS::kInvalidEntity)
            _root_entity = _scene->AddObject("__BlenderLiveLink_" + _session_guid.substr(0u, 8u), Guid::Generate());
        auto* root_tag = registry.GetComponent<ECS::TagComponent>(_root_entity);
        if (!root_tag) return false;
        if (root_tag->_is_transient || root_tag->_source_scene_guid != _session_guid || !root_tag->_source_object_guid.empty())
            _scene->MarkDocumentEdited();
        root_tag->_is_transient = false;
        root_tag->_source_scene_guid = _session_guid;
        root_tag->_source_object_guid.clear();
        _full_sync_active = true;
        _full_sync_failed = false;
        _needs_full_resync = false;
        return true;
    }

    bool LiveLinkSession::UpsertObject(const std::string& payload)
    {
        Scene* active_scene = ActiveEditScene();
        if (_scene == nullptr || (_staging_scene ? _target_scene != active_scene : _scene != active_scene)
            || (_needs_full_resync && !_full_sync_active))
        {
            _last_object_reparent_diagnostic = std::string("session_scene=")
                + (_scene == nullptr ? "null" : "set")
                + ", active_scene=" + (active_scene == nullptr ? "null" : "set")
                + ", full_sync=" + (_full_sync_active ? "true" : "false")
                + ", needs_resync=" + (_needs_full_resync ? "true" : "false");
            _needs_full_resync = true;
            return false;
        }
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        if (!document.IsObject())
            return false;

        std::string guid_text;
        std::string name;
        std::string parent_guid;
        std::string object_type;
        if (!ReadString(document, "guid", guid_text) || !ReadString(document, "name", name))
            return false;
        ReadString(document, "parent_guid", parent_guid);
        ReadString(document, "object_type", object_type);
        Guid guid(guid_text);
        if (!IsSourceGuid(guid_text))
            return false;

        ECS::Entity entity = ECS::kInvalidEntity;
        const auto mapped = _entities.find(guid_text);
        if (mapped != _entities.end() && _scene->IsValidEntity(mapped->second))
            entity = mapped->second;
        else
        {
            entity = _scene->FindEntity(guid);
            if (entity != ECS::kInvalidEntity)
            {
                const auto* existing_tag = _scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                if (!existing_tag || (!existing_tag->_is_transient
                    && (existing_tag->_source_scene_guid != _session_guid || existing_tag->_source_object_guid != guid_text)))
                    entity = ECS::kInvalidEntity; // Source identity is scoped; do not take ownership of another source.
            }
            if (entity == ECS::kInvalidEntity)
                entity = _scene->AddObject(name, _scene->HasEntityGuid(guid) ? Guid::Generate() : guid, false);
            _entities[guid_text] = entity;
        }
        auto& registry = _scene->GetRegister();
        const auto old_type = _object_types.find(guid_text);
        if (old_type != _object_types.end() && old_type->second != object_type)
        {
            RemoveObjectMaterialGuids(guid_text);
            if (object_type != "MESH" && registry.GetComponent<ECS::StaticMeshComponent>(entity) != nullptr)
            {
                registry.RemoveComponent<ECS::StaticMeshComponent>(entity);
                _scene->RetainAssets({}, std::span<const ECS::Entity>(&entity, 1u), kMeshConsumerChannel);
                _scene->MarkDocumentEdited();
                _scene->InvalidateGeometry();
            }
            if (object_type != "LIGHT" && registry.GetComponent<ECS::LightComponent>(entity) != nullptr)
            {
                registry.RemoveComponent<ECS::LightComponent>(entity);
                _scene->MarkDocumentEdited();
            }
            if (object_type != "CAMERA" && registry.GetComponent<ECS::CCamera>(entity) != nullptr)
            {
                registry.RemoveComponent<ECS::CCamera>(entity);
                _scene->MarkDocumentEdited();
            }
            _meshes.erase(guid_text);
            _mesh_revisions.erase(guid_text);
            _mesh_material_slots.erase(guid_text);
        }
        _object_types[guid_text] = object_type;
        auto* tag = registry.GetComponent<ECS::TagComponent>(entity);
        if (tag == nullptr)
            return false;
        if (tag->_is_transient || tag->_source_scene_guid != _session_guid || tag->_source_object_guid != guid_text || tag->_name != name)
            _scene->MarkDocumentEdited();
        tag->_is_transient = false;
        tag->_source_scene_guid = _session_guid;
        tag->_source_object_guid = guid_text;
        tag->_name = name;
        const auto visible_field = document.FindMember("visible");
        if (visible_field != document.MemberEnd() && visible_field->value.IsBool())
            _scene->SetEntityEnabled(entity, visible_field->value.GetBool());

        Vector3f position;
        Vector3f scale;
        Quaternion rotation;
        auto* transform = registry.GetComponent<ECS::TransformComponent>(entity);
        if (transform != nullptr && ReadVector3(document, "position", position)
            && ReadVector3(document, "scale", scale) && ReadQuaternion(document, rotation))
        {
            bool changed = transform->SetLocalPosition(position);
            changed |= transform->SetLocalRotation(rotation);
            changed |= transform->SetLocalScale(scale);
            if (changed)
                _scene->MarkDocumentEdited();
        }
        if (_full_sync_active)
            _seen.insert(guid_text);
        _parent_guids[guid_text] = parent_guid;
        std::vector<std::string> material_guids;
        const auto material_array = document.FindMember("material_guids");
        if (material_array != document.MemberEnd() && material_array->value.IsArray())
        {
            for (const auto& material : material_array->value.GetArray())
            {
                if (material.IsString())
                    material_guids.emplace_back(material.GetString(), material.GetStringLength());
            }
        }
        UpdateObjectMaterialGuids(guid_text, std::move(material_guids));

        const auto parent_iter = parent_guid.empty() ? _entities.end() : _entities.find(parent_guid);
        const ECS::Entity parent = parent_iter == _entities.end() ? _root_entity : parent_iter->second;
        const auto* child_hierarchy = registry.GetComponent<ECS::CHierarchy>(entity);
        const auto* parent_hierarchy = registry.GetComponent<ECS::CHierarchy>(parent);
        const bool child_valid = _scene->IsValidEntity(entity);
        const bool parent_valid = _scene->IsValidEntity(parent);
        const bool would_cycle = parent_valid && child_valid && _scene->IsDescendantOf(parent, entity);
        _last_object_reparent_diagnostic = "child=" + std::to_string(entity)
            + ", parent=" + std::to_string(parent)
            + ", scene_root=" + std::to_string(_scene->SceneRoot())
            + ", child_valid=" + (child_valid ? "true" : "false")
            + ", parent_valid=" + (parent_valid ? "true" : "false")
            + ", child_hierarchy=" + (child_hierarchy ? "true" : "false")
            + ", parent_hierarchy=" + (parent_hierarchy ? "true" : "false")
            + ", child_is_scene_root=" + (_scene->IsSceneRoot(entity) ? "true" : "false")
            + ", same_entity=" + (entity == parent ? "true" : "false")
            + ", would_cycle=" + (would_cycle ? "true" : "false");
        if (parent != ECS::kInvalidEntity && entity != parent)
        {
            _last_object_reparent_succeeded = _scene->Reparent(entity, parent, false);
        }
        if (!_last_object_reparent_succeeded)
            return false;
        return true;
    }

    void LiveLinkSession::UpdateObjectMaterialGuids(const std::string &object_guid, std::vector<std::string> new_guids)
    {
        LiveLinkMaterialIndex::UpdateObjectMaterialGuids(_entity_material_guids, _material_users, object_guid, std::move(new_guids));
    }

    void LiveLinkSession::RemoveObjectMaterialGuids(const std::string &object_guid) noexcept
    {
        LiveLinkMaterialIndex::RemoveObjectMaterialGuids(_entity_material_guids, _material_users, object_guid);
    }

    void LiveLinkSession::ClearObjectMaterialGuids() noexcept
    {
        LiveLinkMaterialIndex::ClearObjectMaterialGuids(_entity_material_guids, _material_users);
    }

    bool LiveLinkSession::UpsertInstanceBatch(const std::string& payload)
    {
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string prototype_guid;
        if (!document.IsObject() || !ReadString(document, "prototype_guid", prototype_guid)
            || !IsSourceGuid(prototype_guid))
            return false;
        const auto prototype_mesh = _meshes.find(prototype_guid);
        const auto material_slots = _mesh_material_slots.find(prototype_guid);
        if (prototype_mesh == _meshes.end() || material_slots == _mesh_material_slots.end())
            return false;
        const auto instances = document.FindMember("instances");
        if (instances == document.MemberEnd() || !instances->value.IsArray() || instances->value.Empty()
            || instances->value.Size() > 128u)
            return false;

        for (const auto& instance : instances->value.GetArray())
        {
            if (!instance.IsObject())
                return false;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            instance.Accept(writer);
            if (!UpsertObject(std::string(buffer.GetString(), buffer.GetSize())))
                return false;
            std::string guid_text;
            if (!ReadString(instance, "guid", guid_text))
                return false;
            const auto entity = _entities.find(guid_text);
            if (entity == _entities.end() || !_scene->IsValidEntity(entity->second))
                return false;
            const auto revision = _mesh_revisions.find(prototype_guid);
            PublishMesh(guid_text, entity->second, prototype_mesh->second, material_slots->second,
                        revision == _mesh_revisions.end() ? 1u : revision->second, false);
        }
        // The published entities now own the demand; do not retain an extra prototype/session pin.
        _prototype_assets.erase(prototype_guid);
        return true;
    }

    bool LiveLinkSession::UpsertMesh(const std::vector<unsigned char>& payload, bool prototype_only, bool transient)
    {
        CpuDiagnosticScope diagnostic_scope("live_link.mesh_upsert", payload.size());
        PROFILE_BLOCK_CPU("live_link.mesh_upsert");
        constexpr size_t kGuidSize = 36u;
        CpuDiagnosticScope payload_scope("live_link.mesh_payload_view", payload.size());
        LiveLinkMesh::PayloadView decoded;
        if (_scene == nullptr || !LiveLinkMesh::DecodePayload(payload, decoded))
            return false;
        payload_scope.Finish();
        const std::string guid_text(decoded._guid);
        const auto entity_iter = _entities.find(guid_text);
        if (!prototype_only && (entity_iter == _entities.end() || !_scene->IsValidEntity(entity_iter->second)))
            return false;

        const u64 revision = decoded._revision;

        // GUID and revision identify the object update; the remaining validated bytes identify shared geometry.
        const std::span<const unsigned char> geometry(payload.data() + kGuidSize + sizeof(u64),
                                                      payload.size() - kGuidSize - sizeof(u64));
        CpuDiagnosticScope cache_scope("live_link.mesh_cache_lookup", geometry.size());
        auto cached = _mesh_cache.Find(geometry);
        while (cached._mesh)
        {
            const auto asset_guid = AssetSystem::Get().GetAssetGuid(cached._mesh.get());
            // Built meshes reorder triangle indices for BVH. The wire cache remains byte-exact; the admitted actual snapshot proves no later mutation.
            const bool valid_asset = UseColdSources()
                ? (asset_guid.IsEmpty() ? transient : AssetSystem::Get().GetHandle<Render::Mesh>(asset_guid).ResolveMutableSnapshot() == cached._mesh)
                    && CurrentMeshMatches(*cached._mesh, geometry, cached._material_slots)
                : asset_guid.IsEmpty() ? transient && CurrentMeshMatches(*cached._mesh, geometry, cached._material_slots)
                                       : FindReusable("Mesh/" + asset_guid.ToString(), Render::Mesh::StaticType()) == cached._mesh;
            if (valid_asset)
                break;
            CpuDiagnosticCollector::Count("live_link.mesh_reuse_invalid_current");
            _mesh_cache.Invalidate(geometry, cached._mesh.get());
            cached = _mesh_cache.Find(geometry);
        }
        cache_scope.Finish();
        if (cached._mesh)
        {
            CpuDiagnosticCollector::Count("live_link.mesh_cache_hits");
            const auto previous_revision = _mesh_revisions.find(guid_text);
            if (previous_revision == _mesh_revisions.end() || revision > previous_revision->second)
            {
                if (prototype_only)
                {
                    RetainPrototypeMesh(guid_text, cached._mesh, transient);
                    _meshes[guid_text] = cached._mesh;
                    _mesh_material_slots[guid_text] = cached._material_slots;
                    _mesh_revisions[guid_text] = revision;
                    if (transient)
                        _transient_meshes.insert(cached._mesh.get());
                    else
                        _transient_meshes.erase(cached._mesh.get());
                }
                else
                    PublishMesh(guid_text, entity_iter->second, cached._mesh, cached._material_slots, revision, false);
            }
            return true;
        }
        CpuDiagnosticCollector::Count("live_link.mesh_cache_misses");
        CpuDiagnosticScope decode_scope("live_link.decode_mesh", payload.size());

        if (_validate_mesh_data && !LiveLinkMesh::ValidateData(decoded))
            return false;
        std::vector<u32> material_slots;
        std::vector<std::span<const u8>> index_streams;
        material_slots.reserve(decoded._submeshes.size());
        index_streams.reserve(decoded._submeshes.size());
        u64 total_indices = 0u;
        for (const auto &submesh : decoded._submeshes)
        {
            material_slots.push_back(submesh._material_slot);
            index_streams.push_back(submesh._indices);
            total_indices += submesh._indices.size() / sizeof(u32);
        }
        decode_scope.Finish();
        CpuDiagnosticCollector::Count("live_link.mesh_decoded_vertices", decoded._vertex_count);
        CpuDiagnosticCollector::Count("live_link.mesh_decoded_submeshes", decoded._submeshes.size());
        CpuDiagnosticCollector::Count("live_link.mesh_decoded_triangles", total_indices / 3u);

        const auto previous_revision = _mesh_revisions.find(guid_text);
        if (previous_revision != _mesh_revisions.end() && revision <= previous_revision->second)
            return true; // A stale/duplicate mesh is already applied, not an import failure.
        const auto* existing = prototype_only ? nullptr
            : _scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity_iter->second);
        const auto equal_bytes = [](const auto& source, const auto& incoming)
        {
            return source.size_bytes() == incoming.size() && (source.empty()
                || std::memcmp(source.data(), incoming.data(), incoming.size()) == 0);
        };
        if (existing && existing->_p_mesh)
        {
            const auto& previous = existing->_p_mesh;
            const auto asset_guid = AssetSystem::Get().GetAssetGuid(previous.get());
            const auto record = AssetSystem::Get().Database().Find(asset_guid);
            bool identical = record && AssetSystem::Get().GetHandle<Render::Mesh>(asset_guid).ResolveMutableSnapshot() == previous
                && AssetSystem::Get().Authoring().CanReuseSavedAsset(asset_guid, record->_uri, Render::Mesh::StaticType(),
                                                                    AssetSystem::Get().GetHandle<Render::Mesh>(asset_guid).GetRevision())
                && CurrentMeshMatches(*previous, geometry, material_slots)
                && previous->SubmeshCount() == index_streams.size() && equal_bytes(previous->GetVertices(), decoded._positions)
                && equal_bytes(previous->GetNormals(), decoded._normals) && equal_bytes(previous->GetTangents(), decoded._tangents)
                && equal_bytes(previous->GetUVs(), decoded._uvs);
            for (u16 index = 0u; identical && index < previous->SubmeshCount(); ++index)
                identical = equal_bytes(previous->GetIndices(index), index_streams[index]);
            if (identical)
            {
                CpuDiagnosticCollector::Count("live_link.mesh_existing_component_hits");
                PublishMesh(guid_text, entity_iter->second, previous, material_slots, revision, false);
                RememberReusable("Mesh/" + asset_guid.ToString(), previous);
                _mesh_cache.Store(geometry, previous, material_slots);
                return true;
            }
        }
        const auto &bounds_values = decoded._bounds;
        const AABB bounds(Vector3f(bounds_values[0], bounds_values[1], bounds_values[2]),
            Vector3f(bounds_values[3], bounds_values[4], bounds_values[5]));
        // Transport publishes raster-ready geometry; software tracing/debug consumers request derived data when needed.
        auto mesh = Render::Mesh::CreateFromStreams("BlenderLiveLink_" + guid_text, decoded._positions,
            decoded._normals, decoded._tangents, decoded._uvs, index_streams, bounds, false);
        if (!mesh)
            return false;
        if (prototype_only)
        {
            if (transient)
                _transient_meshes.insert(mesh.get());
            if (!RegisterMesh(mesh))
                throw std::runtime_error("Live Link prototype mesh persistence failed");
            RetainPrototypeMesh(guid_text, mesh, transient);
            _meshes[guid_text] = mesh;
            _mesh_material_slots[guid_text] = material_slots;
            _mesh_revisions[guid_text] = revision;
        }
        else
            PublishMesh(guid_text, entity_iter->second, mesh, material_slots, revision);
        _mesh_cache.Store(geometry, mesh, material_slots);
        return true;
    }

    bool LiveLinkSession::RegisterMesh(const Ref<Render::Mesh>& mesh)
    {
        CpuDiagnosticScope registration_scope("live_link.register_mesh");
        auto &resources = AssetSystem::Get();
        const auto guid = resources.GetAssetGuid(mesh.get());
        if (!guid.IsEmpty())
        {
            const auto record = resources.Database().Find(guid);
            return record && resources.GetHandle<Render::Mesh>(guid).ResolveMutableSnapshot() == mesh
                && (resources.Authoring().IsDeferred(guid) || resources.Authoring().CanReuseSavedAsset(
                    guid, record->_uri, Render::Mesh::StaticType(), resources.GetHandle<Render::Mesh>(guid).GetRevision()));
        }
        AssetCreateRequest request;
        request._uri = AssetPath("Meshes", Guid::Generate().ToString());
        request._object = mesh;
        if (!RegisterDeferred(request))
            return false;
        RememberReusable("Mesh/" + resources.GetAssetGuid(mesh.get()).ToString(), mesh);
        return true;
    }

    void LiveLinkSession::RetainPrototypeMesh(const std::string &guid, const Ref<Render::Mesh> &mesh, bool transient)
    {
        if (transient)
        {
            _prototype_assets.erase(guid);
            return;
        }
        auto &resources = AssetSystem::Get();
        auto reference = AssetRef<Render::Mesh>::FromBinding(resources.BindAssetReference(resources.GetAssetGuid(mesh.get())));
        if (reference.Get() != mesh)
            throw std::runtime_error("Live Link pending prototype is no longer current");
        _prototype_assets.insert_or_assign(guid, std::move(reference));
    }

    void LiveLinkSession::RetainMeshConsumerAssets(ECS::Entity entity, const Ref<Render::Mesh> &mesh,
                                                  const Vector<Ref<Render::Material>> &materials)
    {
        Vector<Ref<Object>> objects;
        objects.reserve(1u + materials.size());
        objects.push_back(mesh);
        for (const auto &material : materials)
        {
            objects.push_back(material);
        }
        _scene->RetainAssets(PrepareConsumerAssets(objects), std::span<const ECS::Entity>(&entity, 1u), kMeshConsumerChannel);
    }

    void LiveLinkSession::PublishMesh(const std::string& guid, ECS::Entity entity, const Ref<Render::Mesh>& mesh,
                                     const std::vector<u32>& material_slots, u64 revision, bool geometry_changed)
    {
        CpuDiagnosticScope diagnostic_scope("live_link.publish_mesh");
        PROFILE_BLOCK_CPU("live_link.publish_mesh");
        auto& resources = AssetSystem::Get();
        if (!RegisterMesh(mesh))
            throw std::runtime_error("Live Link mesh persistence failed");
        auto& registry = _scene->GetRegister();
        auto* component = registry.GetComponent<ECS::StaticMeshComponent>(entity);
        const auto previous_revision = _mesh_revisions.find(guid);
        const bool new_revision = previous_revision == _mesh_revisions.end() || previous_revision->second != revision;
        geometry_changed = component == nullptr || component->_p_mesh != mesh || (geometry_changed && new_revision);
        Vector<Ref<Render::Material>> materials;
        Vector<Guid> material_guids;
        const auto object_materials = _entity_material_guids.find(guid);
        if (object_materials != _entity_material_guids.end())
        {
            for (u32 slot : material_slots)
            {
                if (slot < object_materials->second.size())
                {
                    const auto material = _materials.find(object_materials->second[slot]);
                    if (material != _materials.end())
                    {
                        if (auto snapshot = material->second.Get())
                        {
                            materials.push_back(std::move(snapshot));
                            material_guids.push_back(material->second.GetGuid());
                            continue;
                        }
                    }
                }
                materials.push_back(Render::Material::s_checker.lock());
                material_guids.push_back(Guid::EmptyGuid());
            }
        }
        else
        {
            materials.push_back(Render::Material::s_checker.lock());
            material_guids.push_back(Guid::EmptyGuid());
        }
        const Guid mesh_guid = resources.GetAssetGuid(mesh.get());
        const bool bindings_changed = component == nullptr || component->_mesh_guid != mesh_guid
            || component->_material_guids != material_guids || component->_p_mats != materials;
        if (component == nullptr)
            component = &registry.AddComponent<ECS::StaticMeshComponent>(entity);
        // Allocate component storage before handing off demand; subsequent exact bindings move without allocation.
        if (geometry_changed || bindings_changed)
            component->_transformed_aabbs.resize(mesh->BoundBox().size());
        RetainMeshConsumerAssets(entity, mesh, materials);
        if (geometry_changed || bindings_changed)
        {
            _scene->MarkDocumentEdited();
            if (geometry_changed)
                _scene->InvalidateGeometry();
            component->_p_mesh = mesh;
            component->_mesh_guid = mesh_guid;
            component->_material_guids = std::move(material_guids);
            component->_p_mats = std::move(materials);
        }
        _meshes[guid] = mesh;
        _mesh_material_slots[guid] = material_slots;
        _mesh_revisions[guid] = revision;
        _mesh_cache.Prune();
    }

    bool LiveLinkSession::QueuePreviewMaterial(const std::string &payload)
    {
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string material_guid;
        std::array<Vector4f, 5u> transforms;
        std::array<u32, 2u> scalar_channels;
        LiveLinkReuse::PreviewDustRecipe dust_recipe;
        bool multiply_roughness_r = false;
        if (!document.IsObject() || !ReadString(document, "material_guid", material_guid) || !IsSourceGuid(material_guid)
            || !LiveLinkReuse::ReadMaterialUVTransforms(document, transforms) || !LiveLinkReuse::ReadScalarTextureChannels(document, scalar_channels)
            || !LiveLinkReuse::ReadPreviewDustRecipe(document, dust_recipe)
            || !LiveLinkReuse::ReadBaseColorMultiplyRoughnessR(document, multiply_roughness_r))
            return false;
        if (_preview_material_payloads.size() >= 4096u && !_preview_material_payloads.contains(material_guid))
            return false;
        std::vector<String> keys;
        std::map<Path, std::unique_ptr<LiveLinkReuse::SourceLease>> leases;
        for (const auto &[field_name, usage] : std::array<std::pair<const char *, Render::ETextureUsage>, 5u>{{
                 {"base_color_path", Render::ETextureUsage::kAlbedo}, {"normal_path", Render::ETextureUsage::kNormal},
                 {"emission_path", Render::ETextureUsage::kEmission}, {"roughness_path", Render::ETextureUsage::kRoughness},
                 {"metallic_path", Render::ETextureUsage::kMetallic}}})
        {
            const auto field = document.FindMember(field_name);
            if (field == document.MemberEnd() || !field->value.IsString() || field->value.GetStringLength() == 0u)
                continue;
            Path path;
            if (!TryNativePath(std::string_view(field->value.GetString(), field->value.GetStringLength()), path))
                return false;
            path = std::filesystem::absolute(path).lexically_normal();
            auto settings = MaterialTextureSettings(document, usage);
            settings._max_size = ETextureMaxSize::k512x512;
            String hash;
            try
            {
                if (UseColdSources())
                    ColdSourceLease(path);
                else
                {
                    auto &lease = leases[path];
                    if (!lease)
                        lease = std::make_unique<LiveLinkReuse::SourceLease>(path);
                    hash = lease->Digest();
                }
            }
            catch (const std::exception &error)
            {
                LOG_WARNING("[BlenderLiveLink] Preview texture source unavailable: {}", error.what());
                CpuDiagnosticCollector::Count("live_link.texture_source_validation_failures");
                return false;
            }
            const auto key = SourceTextureKey(path, settings, hash);
            if (!_preview_textures.contains(key))
            {
                if (_preview_textures.size() >= 4096u)
                    return false;
                PreviewTexture entry;
                entry._path = path;
                entry._settings = MaterialTextureSettings(document, usage);
                entry._hash = hash;
                entry._read_lease_source = UseColdSources();
                entry._key = key;
                _preview_textures.emplace(key, std::move(entry));
            }
            keys.push_back(key);
        }
        _preview_material_inputs.insert_or_assign(material_guid, std::move(keys));
        _preview_material_cold_sources.insert_or_assign(material_guid, UseColdSources());
        _preview_material_payloads.insert_or_assign(material_guid, payload);
        return true;
    }

    bool LiveLinkSession::UpsertMaterial(const std::string& payload)
    {
        if (_preview_mode && !_resolving_preview_material)
            return QueuePreviewMaterial(payload);
        CpuDiagnosticScope diagnostic_scope("live_link.material_parse_bind");
        PROFILE_BLOCK_CPU("live_link.material_parse_bind");
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string material_guid;
        if (!document.IsObject() || !ReadString(document, "material_guid", material_guid))
            return false;
        if (!IsSourceGuid(material_guid)) return false;
        std::array<Vector4f, 5u> uv_transforms;
        std::array<u32, 2u> scalar_channels;
        LiveLinkReuse::PreviewDustRecipe dust_recipe;
        bool multiply_roughness_r = false;
        if (!LiveLinkReuse::ReadMaterialUVTransforms(document, uv_transforms) || !LiveLinkReuse::ReadScalarTextureChannels(document, scalar_channels)
            || !LiveLinkReuse::ReadPreviewDustRecipe(document, dust_recipe)
            || !LiveLinkReuse::ReadBaseColorMultiplyRoughnessR(document, multiply_roughness_r))
            return false;
        // These are command-local borrows; persistent reuse facts remain weak and bounded.
        _textures.clear();
        struct Input
        {
            Path _path;
            String _hash;
            String _key;
            Ref<Render::Texture2D> _reused;
        };
        std::unordered_map<String, Input> inputs;
        std::map<Path, std::unique_ptr<LiveLinkReuse::SourceLease>> source_leases;
        String material_input = "BlenderMaterial/1;" + LiveLinkReuse::CanonicalJson(document, true);
        bool complete_inputs = true;
        for (const auto &[field_name, usage] : std::array<std::pair<const char *, Render::ETextureUsage>, 5u>{{
                 {"base_color_path", Render::ETextureUsage::kAlbedo}, {"normal_path", Render::ETextureUsage::kNormal},
                 {"emission_path", Render::ETextureUsage::kEmission}, {"roughness_path", Render::ETextureUsage::kRoughness},
                 {"metallic_path", Render::ETextureUsage::kMetallic}}})
        {
            const auto field = document.FindMember(field_name);
            if (field == document.MemberEnd() || !field->value.IsString() || field->value.GetStringLength() == 0u)
                continue;
            Input input;
            try
            {
                if (!TryNativePath(std::string_view(field->value.GetString(), field->value.GetStringLength()), input._path))
                    throw std::runtime_error("Invalid Live Link texture path");
                input._path = std::filesystem::absolute(input._path).lexically_normal();
                if (UseColdSources())
                    ColdSourceLease(input._path);
                else
                {
                    auto &lease = source_leases[input._path];
                    if (!lease)
                        lease = std::make_unique<LiveLinkReuse::SourceLease>(input._path);
                    input._hash = lease->Digest();
                }
                auto settings = MaterialTextureSettings(document, usage);
                if (_preview_mode)
                    settings._max_size = ETextureMaxSize::k512x512;
                input._key = SourceTextureKey(input._path, settings, input._hash);
                if (_preview_mode && _resolving_preview_material && !_preview_textures.contains(input._key))
                    return false; // A changed source/recipe must never fall back to synchronous original-image loading.
                input._reused = PreparedPreviewTexture(input._key);
                if (!input._reused)
                    input._reused = std::dynamic_pointer_cast<Render::Texture2D>(FindReusable(input._key, Render::Texture2D::StaticType()));
                LiveLinkReuse::AppendValue(material_input, input._key.size());
                material_input += input._key;
                if (input._reused)
                {
                    CpuDiagnosticCollector::Count("live_link.texture_reuse_hits");
                    auto &resources = AssetSystem::Get();
                    const auto guid = resources.GetAssetGuid(input._reused.get());
                    material_input += guid.ToString();
                    LiveLinkReuse::AppendValue(material_input, resources.GetHandle<Render::Texture2D>(guid).GetRevision());
                    _textures.insert_or_assign(input._key, input._reused);
                }
                else
                {
                    CpuDiagnosticCollector::Count("live_link.texture_reuse_misses");
                    _textures.erase(input._key);
                }
            }
            catch (...)
            {
                if (_preview_mode && _resolving_preview_material)
                    return false;
                complete_inputs = false;
                CpuDiagnosticCollector::Count("live_link.texture_source_validation_failures");
            }
            inputs.emplace(field_name, std::move(input));
        }
        const String material_key = "Material/" + material_guid;
        if (!UseColdSources() && complete_inputs && std::all_of(inputs.begin(), inputs.end(), [](const auto &entry) { return entry.second._reused != nullptr; }))
        {
            if (const auto reused = std::dynamic_pointer_cast<Render::Material>(FindReusable(material_key, Render::Material::StaticType())))
            {
                String expected_input = material_input;
                const auto *fact = _reuse_facts.Find(material_key);
                if (fact && AppendMaterialDependencies(expected_input, reused) && fact->_input == expected_input)
                {
                    auto &resources = AssetSystem::Get();
                    auto consumer = AssetRef<Render::Material>::FromBinding(resources.BindAssetReference(resources.GetAssetGuid(reused.get())));
                    if (consumer)
                    {
                        _materials.insert_or_assign(material_guid, std::move(consumer));
                        CpuDiagnosticCollector::Count("live_link.material_reuse_hits");
                        return RebindMaterialUsers(material_guid);
                    }
                }
                CpuDiagnosticCollector::Count("live_link.material_reuse_input_misses");
            }
        }
        CpuDiagnosticCollector::Count("live_link.material_reuse_misses");
        const auto iter = _materials.find(material_guid);
        Ref<Render::Material> material;
        if (iter == _materials.end())
        {
            std::string material_name;
            ReadString(document, "name", material_name);
            if (material_name.empty())
                material_name = "BlenderLiveLink_" + material_guid;
            material = Render::Material::CreateStandard(material_name);
            if (!material)
                return false;
        }
        else
        {
            const auto previous = iter->second.Get();
            if (!previous)
                return false;
            material = previous->CreateInstance();
        }
        if (!material)
            return false;
        if (!material->IsStandardLit())
        {
            // A recipe can disappear after an edit. Restore ordinary PBR before applying authoritative material fields.
            const auto standard = AssetSystem::Get().LoadSnapshot<Render::Shader>("engine://Shaders/hlsl/defered_standard_lit.alasset");
            if (!standard)
                return false;
            material->ChangeShader(standard.get());
        }
        const auto read_float = [&document](const char* key, f32& output)
        {
            const auto field = document.FindMember(key);
            if (field != document.MemberEnd() && field->value.IsNumber())
                output = field->value.GetFloat();
        };
        f32 roughness = 0.5f, metallic = 0.f, emission_strength = 0.f, transmission = 0.f, ior = 1.5f;
        read_float("roughness", roughness);
        read_float("metallic", metallic);
        read_float("emission_strength", emission_strength);
        read_float("transmission", transmission);
        read_float("ior", ior);
        const auto alpha_test_field = document.FindMember("alpha_test");
        const bool alpha_test = alpha_test_field != document.MemberEnd() && alpha_test_field->value.IsBool()
            && alpha_test_field->value.GetBool();
        const auto alpha_blend_field = document.FindMember("alpha_blend");
        const bool alpha_blend = alpha_blend_field != document.MemberEnd() && alpha_blend_field->value.IsBool()
            && alpha_blend_field->value.GetBool();
        const auto double_sided_field = document.FindMember("double_sided");
        const bool double_sided = double_sided_field != document.MemberEnd() && double_sided_field->value.IsBool()
            && double_sided_field->value.GetBool();
        f32 alpha_cutoff = 0.5f;
        read_float("alpha_cutoff", alpha_cutoff);
        const bool thin_glass = transmission > 0.f;
        material->SurfaceType((alpha_blend || thin_glass) ? Render::ESurfaceType::kTransparent
            : (alpha_test ? Render::ESurfaceType::kAlphaTest : Render::ESurfaceType::kOpaque));
        if (alpha_blend || thin_glass)
            material->EnableKeyword("LINEAR_ALPHA");
        else
            material->DisableKeyword("LINEAR_ALPHA");
        const auto emission_factor_field = document.FindMember("emission_texture_factor");
        if (emission_factor_field != document.MemberEnd() && emission_factor_field->value.IsBool()
            && emission_factor_field->value.GetBool())
            material->EnableKeyword("EMISSION_TEXTURE_FACTOR");
        else
            material->DisableKeyword("EMISSION_TEXTURE_FACTOR");
        material->SetFloat("_AlphaCulloff", std::clamp(alpha_cutoff, 0.f, 1.f));
        material->SetCullMode(double_sided ? Render::ECullMode::kNone : Render::ECullMode::kBack);
        material->SetFloat("_RoughnessValue", std::clamp(roughness, 0.f, 1.f));
        material->SetFloat("_MetallicValue", std::clamp(metallic, 0.f, 1.f));
        material->SetInt("_RoughnessChannel", static_cast<i32>(scalar_channels[0]));
        material->SetInt("_MetallicChannel", static_cast<i32>(scalar_channels[1]));
        material->SetInt("_AlbedoMultiplyRoughnessR", multiply_roughness_r ? 1 : 0);
        material->SetFloat("_Transmission", std::clamp(transmission, 0.f, 1.f));
        material->SetFloat("_IOR", std::max(ior, 1.f));
        f32 specular_level = 0.5f;
        read_float("specular_ior_level", specular_level);
        const bool has_source_specular = document.HasMember("specular_ior_level");
        const f32 safe_ior = std::max(ior, 1.0f);
        const f32 source_f0 = std::clamp(2.0f * specular_level *
            std::pow((safe_ior - 1.0f) / (safe_ior + 1.0f), 2.0f), 0.0f, 1.0f);
        material->SetInt("_UseSourceDielectric", has_source_specular ? 1 : 0);
        if (has_source_specular)
            material->SetVector("_SpecularValue", Vector4f(source_f0, source_f0, source_f0, 1.0f));
        Vector4f base_color(0.8f, 0.8f, 0.8f, 1.f);
        const auto color = document.FindMember("base_color");
        if (color != document.MemberEnd() && color->value.IsArray() && color->value.Size() == 4u)
        {
            for (rapidjson::SizeType index = 0u; index < 4u; ++index)
            {
                if (!color->value[index].IsNumber())
                    return false;
                base_color.data[index] = color->value[index].GetFloat();
            }
        }
        material->SetVector("_AlbedoValue", base_color);
        constexpr std::array<Render::ETextureUsage, 5u> kUVUsages{Render::ETextureUsage::kAlbedo, Render::ETextureUsage::kNormal,
            Render::ETextureUsage::kRoughness, Render::ETextureUsage::kMetallic, Render::ETextureUsage::kEmission};
        for (size_t slot = 0u; slot < kUVUsages.size(); ++slot)
            material->SetVector(Render::StandardMaterialProperty::GetInfoByUsage(kUVUsages[slot])._uv_name, uv_transforms[slot]);
        material->SetVector(Render::StandardMaterialProperty::kSpecular._uv_name, Vector4f(1.0f, 1.0f, 0.0f, 0.0f));
        Vector4f emission(0.f, 0.f, 0.f, 0.f);
        const auto emission_field = document.FindMember("emission");
        if (emission_field != document.MemberEnd() && emission_field->value.IsArray()
            && emission_field->value.Size() >= 3u)
        {
            for (rapidjson::SizeType index = 0u; index < 3u; ++index)
            {
                if (!emission_field->value[index].IsNumber())
                    return false;
                emission.data[index] = emission_field->value[index].GetFloat() * emission_strength;
            }
            emission.w = 1.f;
        }
        material->SetVector("_EmissionValue", emission);
        std::string normal_mode;
        ReadString(document, "normal_mode", normal_mode);
        const bool object_box_height = normal_mode == "OBJECT_BOX_HEIGHT";
        const auto height_color = document.FindMember("normal_height_provides_color");
        const bool height_provides_color = object_box_height && height_color != document.MemberEnd()
            && height_color->value.IsBool() && height_color->value.GetBool();
        f32 normal_strength = 0.f, normal_distance = 0.f, normal_box_blend = 0.f;
        read_float("normal_strength", normal_strength);
        read_float("normal_distance", normal_distance);
        read_float("normal_box_blend", normal_box_blend);
        if (!std::isfinite(normal_strength) || !std::isfinite(normal_distance) || !std::isfinite(normal_box_blend))
            return false;
        material->SetVector("_NormalHeightParameters", Vector4f(std::clamp(normal_strength, -1.f, 1.f),
            std::max(normal_distance, 0.f), std::clamp(normal_box_blend, 0.f, 1.f),
            object_box_height ? (height_provides_color ? 2.f : 1.f) : 0.f));
        // This group lives only for this command. The material is not published until every requested texture is durable.
        Vector<PendingTextureSave> pending_textures;
        Vector<std::pair<Render::ETextureUsage, size_t>> pending_bindings;
        pending_textures.reserve(5u);
        pending_bindings.reserve(5u);
        auto load_texture = [this, &document, &material, &pending_textures, &pending_bindings, &inputs,
                             object_box_height](const char* field_name, Render::ETextureUsage usage)
        {
            const auto field = document.FindMember(field_name);
            if (field == document.MemberEnd() || !field->value.IsString())
                return;
            const std::string path(field->value.GetString(), field->value.GetStringLength());
            CpuDiagnosticResourceScope texture_resource_scope(path);
            if (path.empty())
            {
                material->SetTexture(usage, nullptr);
                return;
            }
            Path native_path;
            if (!TryNativePath(path, native_path))
            {
                LOG_ERROR("[BlenderLiveLink] Texture path is not valid UTF-8: {}", path);
                material->SetTexture(usage, nullptr);
                return;
            }
            native_path = native_path.lexically_normal();
            auto settings = MaterialTextureSettings(document, usage);
            if (_preview_mode)
                settings._max_size = ETextureMaxSize::k512x512;

            std::string normalized_path;
            if (!PathUtils::TryPathToUtf8(native_path, normalized_path))
            {
                LOG_ERROR("[BlenderLiveLink] Texture path cannot be represented as UTF-8: {}", path);
                material->SetTexture(usage, nullptr);
                return;
            }
            std::error_code file_error;
            const auto file_size = std::filesystem::file_size(native_path, file_error);
            const bool has_file_size = !file_error;
            if (file_error)
                file_error.clear();
            const auto input = inputs.find(field_name);
            const String cache_key = input != inputs.end() && !input->second._key.empty() ? input->second._key
                : "Unvalidated/" + Guid::Generate().ToString();
            if (_preview_mode && PreviewTextureFailed(cache_key))
            {
                material->SetTexture(usage, nullptr);
                return;
            }
            auto texture = _textures.find(cache_key);
            if (texture == _textures.end())
            {
                if (_preview_mode && _resolving_preview_material)
                    throw std::runtime_error("Preview texture was not prepared by the bounded loader");
                // Albedo/emission can share the same source/settings. Preserve the original first-channel asset identity.
                for (size_t index = 0u; index < pending_textures.size(); ++index)
                {
                    if (pending_textures[index]._cache_key == cache_key)
                    {
                        CpuDiagnosticCollector::Count("live_link.texture_cache_hits");
                        CpuDiagnosticCollector::Count("live_link.texture_pending_reuses");
                        pending_bindings.emplace_back(usage, index);
                        return;
                    }
                }
                CpuDiagnosticCollector::Count("live_link.texture_cache_misses");
                const auto load_start = std::chrono::steady_clock::now();
                Ref<Render::Texture2D> loaded;
                try
                {
                    loaded = AssetSystem::Get().LoadExternalTexture(native_path, settings);
                }
                catch (const std::exception& exception)
                {
                    const auto load_us = std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - load_start).count();
                    LOG_ERROR(L"[BlenderLiveLink] Texture import exception: {} ({} bytes, {:.3f} ms): {}",
                        native_path.wstring(), has_file_size ? file_size : 0ull, load_us / 1000.0, ToWChar(exception.what()));
                    material->SetTexture(usage, nullptr);
                    return;
                }
                const auto load_us = std::chrono::duration_cast<std::chrono::microseconds>(
                    std::chrono::steady_clock::now() - load_start).count();
                LOG_INFO(L"[BlenderLiveLink] Texture import: {} ({} bytes, usage={}, cache=miss, result={}, {:.3f} ms)",
                    native_path.wstring(), has_file_size ? file_size : 0ull, static_cast<unsigned int>(usage),
                    loaded ? L"ok" : L"failed", load_us / 1000.0);
                if (!loaded)
                {
                    LOG_WARNING(L"[BlenderLiveLink] Texture unavailable; importing material without it: {}", native_path.wstring());
                    material->SetTexture(usage, nullptr);
                    return;
                }
                if (usage == Render::ETextureUsage::kNormal && object_box_height)
                {
                    loaded->SetSamplerDesc(settings._sampler_desc);
                }
                const auto texture_path = NewTextureVersionPath(cache_key);
                String extension;
                const WString extension_w = native_path.extension().wstring();
                if (!WideToUtf8(WStringView(extension_w.data(), extension_w.size()), extension))
                    throw std::runtime_error("Live Link texture extension is not valid UTF-8");
                PendingTextureSave pending;
                pending._cache_key = cache_key;
                pending._texture = std::move(loaded);
                pending._uri = texture_path;
                pending._source_reference = texture_path + extension;
                pending._settings = settings;
                pending._external_source_path = std::move(native_path);
                if (input != inputs.end())
                    pending._source_hash = input->second._hash;
                pending_bindings.emplace_back(usage, pending_textures.size());
                pending_textures.push_back(std::move(pending));
                return;
            }
            else
            {
                CpuDiagnosticCollector::Count("live_link.texture_cache_hits");
            }
            material->SetTexture(usage, texture->second.get());
        };
        load_texture("base_color_path", Render::ETextureUsage::kAlbedo);
        load_texture("normal_path", Render::ETextureUsage::kNormal);
        load_texture("emission_path", Render::ETextureUsage::kEmission);
        load_texture("roughness_path", Render::ETextureUsage::kRoughness);
        load_texture("metallic_path", Render::ETextureUsage::kMetallic);
        if (multiply_roughness_r)
        {
            const auto prepared = [&material, &pending_bindings](Render::ETextureUsage usage, const char *property)
            {
                const auto found = material->BoundTextures().find(Render::ShaderPropertyRegistry::Get().Intern(property));
                return (found != material->BoundTextures().end() && found->second)
                    || std::any_of(pending_bindings.begin(), pending_bindings.end(), [usage](const auto &binding) { return binding.first == usage; });
            };
            if (!prepared(Render::ETextureUsage::kRoughness, "_RoughnessTex") || !prepared(Render::ETextureUsage::kAlbedo, "_AlbedoTex"))
                return false;
        }
        if (!RegisterTextures(pending_textures))
            return false;
        for (const auto &[usage, index] : pending_bindings)
            material->SetTexture(usage, pending_textures[index]._texture.get());
        auto& resources = AssetSystem::Get();
        if (dust_recipe._enabled)
        {
            const auto dust_shader = resources.LoadSnapshot<Render::Shader>("engine://Shaders/hlsl/blender_dust.alasset");
            if (!dust_shader)
                return false;
            // Classify while Standard, then persist the dedicated shader as an ordinary asset dependency.
            material->SurfaceType(Render::ESurfaceType::kTransparent);
            material->ChangeShader(dust_shader.get());
            material->SetCullMode(double_sided ? Render::ECullMode::kNone : Render::ECullMode::kBack);
            material->SetVector("_DustEmission", dust_recipe._emission);
            material->SetVector("_DustFresnelRamp", dust_recipe._fresnel_ramp);
            material->SetVector("_DustRampSpatial", dust_recipe._ramp_spatial);
            material->SetInt("_DustControlCount", static_cast<i32>(dust_recipe._control_count));
            constexpr std::array<const char *, 6u> kDustRows{"_DustControl0Row0", "_DustControl0Row1", "_DustControl0Row2",
                "_DustControl1Row0", "_DustControl1Row1", "_DustControl1Row2"};
            for (size_t row = 0u; row < kDustRows.size(); ++row)
                material->SetVector(kDustRows[row], dust_recipe._control_rows[row]);
        }
        AssetCreateRequest request;
        request._uri = AssetPath("Materials", material_guid + "_" + Guid::Generate().ToString().substr(0u, 8u));
        request._object = material;
        request._overwrite = false;
        Vector<AssetDependency> dependencies;
        const auto append_dependency = [&resources, &dependencies](Object *object)
        {
            const auto guid = resources.GetAssetGuid(object);
            if (!guid.IsEmpty() && std::none_of(dependencies.begin(), dependencies.end(),
                [&guid](const auto &dependency) { return dependency._guid == guid; }))
                dependencies.emplace_back(guid, EAssetDependencyType::kRuntime);
        };
        append_dependency(material->GetShader());
        for (const auto &[property, texture] : material->BoundTextures())
            append_dependency(texture.get());
        if (!RegisterDeferred(request, dependencies))
            return false;
        _scene->MarkDocumentEdited();
        auto consumer = AssetRef<Render::Material>::FromBinding(resources.BindAssetReference(resources.GetAssetGuid(material.get())));
        if (!consumer)
            return false;
        auto current = consumer.Get();
        _materials.insert_or_assign(material_guid, std::move(consumer));
        if (complete_inputs)
        {
            String input_signature = "BlenderMaterial/1;" + LiveLinkReuse::CanonicalJson(document, true);
            std::vector<std::pair<String, Guid>> texture_inputs;
            bool valid = true;
            for (const auto &[field_name, usage] : std::array<std::pair<const char *, Render::ETextureUsage>, 5u>{{
                     {"base_color_path", Render::ETextureUsage::kAlbedo}, {"normal_path", Render::ETextureUsage::kNormal},
                     {"emission_path", Render::ETextureUsage::kEmission}, {"roughness_path", Render::ETextureUsage::kRoughness},
                     {"metallic_path", Render::ETextureUsage::kMetallic}}})
            {
                const auto input = inputs.find(field_name);
                if (input == inputs.end())
                    continue;
                const auto texture = _textures.find(input->second._key);
                if (texture == _textures.end())
                {
                    valid = false;
                    break;
                }
                LiveLinkReuse::AppendValue(input_signature, input->second._key.size());
                input_signature += input->second._key;
                const auto guid = resources.GetAssetGuid(texture->second.get());
                texture_inputs.emplace_back(input->second._key, guid);
                input_signature += guid.ToString();
                LiveLinkReuse::AppendValue(input_signature, resources.GetHandle<Render::Texture2D>(guid).GetRevision());
            }
            if (valid && AppendMaterialDependencies(input_signature, current))
            {
                auto &pending = _pending_assets.at(resources.GetAssetGuid(current.get()).ToString());
                pending._material_input = material_input;
                pending._material_textures = std::move(texture_inputs);
                RememberReusable(material_key, current, std::move(input_signature));
            }
        }
        return RebindMaterialUsers(material_guid);
    }

    bool LiveLinkSession::RebindMaterialUsers(const std::string &material_guid)
    {
        CpuDiagnosticScope rebind_scope("live_link.material_rebind");
        CpuDiagnosticCollector::Count("live_link.material_user_index_lookups");
        const auto users = _material_users.find(material_guid);
        if (users == _material_users.end())
        {
            CpuDiagnosticCollector::Count("live_link.material_user_index_misses");
            return true;
        }
        for (const auto &object_guid : users->second)
        {
            CpuDiagnosticCollector::Count("live_link.material_user_records_scanned");
            CpuDiagnosticCollector::Count("live_link.material_users_visited");
            const auto object_materials = _entity_material_guids.find(object_guid);
            if (object_materials == _entity_material_guids.end())
                continue;
            const auto &guids = object_materials->second;
            const auto entity = _entities.find(object_guid);
            const auto mesh = _meshes.find(object_guid);
            const auto slots = _mesh_material_slots.find(object_guid);
            if (entity == _entities.end() || mesh == _meshes.end() || slots == _mesh_material_slots.end()
                || !_scene->IsValidEntity(entity->second))
                continue;
            auto* component = _scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity->second);
            if (component == nullptr)
                continue;
            Vector<Ref<Render::Material>> materials;
            Vector<Guid> material_guids;
            for (u32 slot : slots->second)
            {
                const std::string slot_guid = slot < guids.size() ? guids[slot] : std::string{};
                const auto slot_material = _materials.find(slot_guid);
                if (slot_material != _materials.end())
                {
                    if (auto snapshot = slot_material->second.Get())
                    {
                        materials.push_back(std::move(snapshot));
                        material_guids.push_back(slot_material->second.GetGuid());
                        continue;
                    }
                }
                materials.push_back(Render::Material::s_checker.lock());
                material_guids.push_back(Guid::EmptyGuid());
            }
            if (component->_p_mats != materials || component->_material_guids != material_guids)
            {
                RetainMeshConsumerAssets(entity->second, component->_p_mesh, materials);
                CpuDiagnosticCollector::Count("live_link.material_users_rebound");
                _scene->MarkDocumentEdited();
                component->_p_mats = std::move(materials);
                component->_material_guids = std::move(material_guids);
            }
        }
        return true;
    }

    bool LiveLinkSession::UpsertLight(const std::string& payload)
    {
        if (_scene == nullptr)
            return false;
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string guid_text, type;
        if (!document.IsObject() || !ReadString(document, "guid", guid_text) || !ReadString(document, "type", type))
            return false;
        const auto entity = _entities.find(guid_text);
        if (entity == _entities.end() || !_scene->IsValidEntity(entity->second))
            return false;
        auto& registry = _scene->GetRegister();
        auto* light = registry.GetComponent<ECS::LightComponent>(entity->second);
        auto updated = light == nullptr ? ECS::LightComponent{} : *light;
        f32 energy = 1.f, range = 10.f, radius = 0.05f, inner_angle = 30.f, outer_angle = 45.f;
        const auto read_float = [&document](const char* key, f32& value)
        {
            const auto field = document.FindMember(key);
            if (field != document.MemberEnd() && field->value.IsNumber())
                value = field->value.GetFloat();
        };
        read_float("energy", energy);
        read_float("range", range);
        read_float("radius", radius);
        read_float("inner_angle_degrees", inner_angle);
        read_float("outer_angle_degrees", outer_angle);
        bool use_temperature = false;
        const auto temperature_enabled_field = document.FindMember("use_temperature");
        if (temperature_enabled_field != document.MemberEnd() && temperature_enabled_field->value.IsBool())
            use_temperature = temperature_enabled_field->value.GetBool();
        f32 temperature_kelvin = 6500.0f;
        read_float("temperature_kelvin", temperature_kelvin);
        if (!std::isfinite(temperature_kelvin))
            return false;
        Vector4f color(1.f, 1.f, 1.f, 1.f);
        const auto color_field = document.FindMember("color");
        if (color_field != document.MemberEnd() && color_field->value.IsArray() && color_field->value.Size() >= 3u)
        {
            for (rapidjson::SizeType index = 0u; index < 3u; ++index)
            {
                if (!color_field->value[index].IsNumber())
                    return false;
                color.data[index] = color_field->value[index].GetFloat();
            }
        }
        updated._light._light_color = Color(color.x, color.y, color.z, 1.f);
        updated._light._use_color_temperature = use_temperature;
        updated._light._color_temperature_kelvin = std::clamp(temperature_kelvin, 1000.0f, 40000.0f);
        updated._light._intensity = energy;
        if (type == "SUN")
        {
            updated._type = ECS::ELightType::kDirectional;
            updated._light._intensity_unit = ECS::ELightIntensityUnit::kWattPerSquareMeter;
            updated._light._range = 0.f;
            updated._light._angular_radius = radius;
        }
        else if (type == "POINT")
        {
            updated._type = ECS::ELightType::kPoint;
            updated._light._intensity_unit = ECS::ELightIntensityUnit::kWatt;
            updated._light._range = range;
            updated._light._source_radius = radius;
        }
        else if (type == "SPOT")
        {
            updated._type = ECS::ELightType::kSpot;
            updated._light._intensity_unit = ECS::ELightIntensityUnit::kWatt;
            updated._light._range = range;
            updated._light._spot_inner_angle = inner_angle;
            updated._light._spot_outer_angle = outer_angle;
        }
        else if (type == "AREA")
        {
            updated._type = ECS::ELightType::kArea;
            f32 width = 1.f, height = 1.f;
            read_float("width", width);
            read_float("height", height);
            updated._light._intensity_unit = ECS::ELightIntensityUnit::kWatt;
            updated._light._range = range;
            updated._light._area_width = width;
            updated._light._area_height = height;
        }
        else
            return false;
        const auto& value = updated._light;
        const bool changed = light == nullptr || light->_type != updated._type
            || light->_light._light_color != value._light_color || light->_light._use_color_temperature != value._use_color_temperature
            || light->_light._color_temperature_kelvin != value._color_temperature_kelvin || light->_light._intensity != value._intensity
            || light->_light._intensity_unit != value._intensity_unit || light->_light._range != value._range
            || light->_light._source_radius != value._source_radius || light->_light._angular_radius != value._angular_radius
            || light->_light._spot_inner_angle != value._spot_inner_angle || light->_light._spot_outer_angle != value._spot_outer_angle
            || light->_light._area_width != value._area_width || light->_light._area_height != value._area_height;
        if (changed)
        {
            if (light == nullptr)
                light = &registry.AddComponent<ECS::LightComponent>(entity->second);
            _scene->MarkDocumentEdited();
            light->_type = updated._type;
            light->_light = updated._light;
        }
        return true;
    }

    bool LiveLinkSession::UpsertWorld(const std::string& payload)
    {
        if (_scene == nullptr || !_scene->IsValidEntity(_root_entity))
            return false;
        if (_staging_scene)
            _staged_world_received = true;
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        if (!document.IsObject() || !document.HasMember("enabled") || !document["enabled"].IsBool())
            return false;
        _textures.clear();
        auto &registry = _scene->GetRegister();
        auto *environment = registry.GetComponent<ECS::EnvironmentComponent>(_root_entity);
        if (!document["enabled"].GetBool())
        {
            if (environment != nullptr && registry.IsComponentEnabled<ECS::EnvironmentComponent>(_root_entity))
            {
                registry.SetComponentEnabled<ECS::EnvironmentComponent>(_root_entity, false);
                _scene->MarkDocumentEdited();
            }
            _scene->RetainAssets({}, std::span<const ECS::Entity>(&_root_entity, 1u), kWorldConsumerChannel);
            return true;
        }
        std::string lighting_path, background_path, revision;
        if (!ReadString(document, "lighting_path", lighting_path)
            || !ReadString(document, "background_path", background_path)
            || !ReadString(document, "revision", revision) || lighting_path.empty() || background_path.empty())
            return false;
        Vector<PendingTextureSave> pending_textures;
        pending_textures.reserve(2u);
        std::map<String, String> world_keys;
        std::map<Path, std::unique_ptr<LiveLinkReuse::SourceLease>> source_leases;
        const auto prepare_world_texture = [this, &pending_textures, &world_keys, &source_leases](const std::string &path, const std::string &role)
        {
            auto &resources = AssetSystem::Get();
            PendingTextureSave pending;
            pending._settings._content = ETextureContent::kHdr;
            pending._settings._is_srgb = false;
            pending._settings._compression = ETextureCompression::kNone;
            if (!TryNativePath(path, pending._external_source_path))
                throw std::runtime_error("Live Link world texture path is not valid UTF-8");
            pending._external_source_path = std::filesystem::absolute(pending._external_source_path).lexically_normal();
            if (UseColdSources())
                ColdSourceLease(pending._external_source_path);
            else
            {
                auto &lease = source_leases[pending._external_source_path];
                if (!lease)
                    lease = std::make_unique<LiveLinkReuse::SourceLease>(pending._external_source_path);
                pending._source_hash = lease->Digest();
            }
            pending._cache_key = SourceTextureKey(pending._external_source_path, pending._settings, pending._source_hash, "World/" + role);
            world_keys[role] = pending._cache_key;
            if (UseColdSources())
            {
                if (auto existing = PreparedPreviewTexture(pending._cache_key))
                {
                    _textures.insert_or_assign(pending._cache_key, std::move(existing));
                    return;
                }
            }
            if (auto reused = std::dynamic_pointer_cast<Render::Texture2D>(FindReusable(pending._cache_key, Render::Texture2D::StaticType())))
            {
                _textures.insert_or_assign(pending._cache_key, std::move(reused));
                CpuDiagnosticCollector::Count("live_link.texture_reuse_hits");
                CpuDiagnosticCollector::Count("live_link.world_texture_reuse_hits");
                return;
            }
            _textures.erase(pending._cache_key);
            CpuDiagnosticCollector::Count("live_link.texture_reuse_misses");
            pending._uri = NewTextureVersionPath(pending._cache_key);
            String extension;
            if (!PathUtils::TryPathToUtf8(pending._external_source_path.extension(), extension))
                throw std::runtime_error("Live Link World source extension is not valid UTF-8");
            pending._source_reference = pending._uri + extension;
            pending._texture = resources.LoadExternalTexture(pending._external_source_path, pending._settings);
            if (pending._texture == nullptr)
                throw std::runtime_error("Live Link World texture import failed");
            pending_textures.push_back(std::move(pending));
        };
        prepare_world_texture(lighting_path, "Lighting");
        prepare_world_texture(background_path, "Background");
        if (!RegisterTextures(pending_textures))
            return false;
        auto &resources = AssetSystem::Get();
        if (UseColdSources())
        {
            // World maps already have their preview-sized GPU textures. Reuse the normal refinement path to obtain
            // a verified original after preview readiness. Environment consumers retain GUID handles.
            for (const auto &pending : pending_textures)
            {
                const auto guid = resources.GetAssetGuid(pending._texture.get());
                auto &asset = _pending_assets.at(guid.ToString());
                asset._preview_only = true;
                asset._preview_snapshot = pending._texture;
                PreviewTexture entry;
                entry._path = pending._external_source_path;
                entry._settings = pending._settings;
                entry._key = pending._cache_key;
                entry._uri = pending._uri;
                entry._texture = pending._texture;
                entry._revision = resources.GetHandle<Render::Texture2D>(guid).GetRevision();
                entry._preview_done = true;
                entry._read_lease_source = true;
                _preview_textures.emplace(entry._key, std::move(entry));
            }
        }
        const Guid lighting = resources.GetAssetGuid(_textures.at(world_keys.at("Lighting")).get());
        const Guid background = resources.GetAssetGuid(_textures.at(world_keys.at("Background")).get());
        if (lighting.IsEmpty() || background.IsEmpty())
        {
            _needs_full_resync = true;
            return false;
        }
        const bool changed = environment == nullptr
            || environment->_source != ECS::EEnvironmentSource::kTexture || environment->_texture != lighting
            || environment->_background_texture != background || environment->_intensity != 1.0f || environment->_rotation != 0.0f
            || !environment->_render_sky || !environment->_enable_ibl || !registry.IsComponentEnabled<ECS::EnvironmentComponent>(_root_entity);
        const std::array<Ref<Object>, 2u> world_objects = {_textures.at(world_keys.at("Lighting")), _textures.at(world_keys.at("Background"))};
        auto prepared = PrepareConsumerAssets(world_objects);
        if (environment == nullptr)
            environment = &registry.AddComponent<ECS::EnvironmentComponent>(_root_entity);
        _scene->RetainAssets(std::move(prepared), std::span<const ECS::Entity>(&_root_entity, 1u), kWorldConsumerChannel);
        _world_revision = revision;
        if (!changed)
        {
            if (pending_textures.empty())
                CpuDiagnosticCollector::Count("live_link.world_reuse_hits");
            return true;
        }
        _scene->MarkDocumentEdited();
        _world_revision = revision;
        environment->_source = ECS::EEnvironmentSource::kTexture;
        environment->_texture = lighting;
        environment->_background_texture = background;
        environment->_intensity = 1.0f;
        environment->_rotation = 0.0f;
        environment->_render_sky = true;
        environment->_enable_ibl = true;
        registry.SetComponentEnabled<ECS::EnvironmentComponent>(_root_entity, true);
        return true;
    }

    bool LiveLinkSession::UpsertSceneSettings(const std::string& payload)
    {
        if (_scene == nullptr || !_scene->IsValidEntity(_root_entity))
            return false;
        if (_staging_scene)
            _staged_settings_received = true;
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string view_transform, display_device, look;
        if (!document.IsObject() || !ReadString(document, "view_transform", view_transform) ||
            !ReadString(document, "display_device", display_device) || !ReadString(document, "look", look))
            return false;
        const auto exposure = document.FindMember("exposure_ev");
        const auto gamma = document.FindMember("gamma");
        if (exposure == document.MemberEnd() || !exposure->value.IsNumber() ||
            gamma == document.MemberEnd() || !gamma->value.IsNumber())
            return false;
        const f32 exposure_ev = exposure->value.GetFloat(), display_gamma = gamma->value.GetFloat();
        if (!std::isfinite(exposure_ev) || !std::isfinite(display_gamma) || display_gamma <= 0.0f ||
            exposure_ev < -32.0f || exposure_ev > 32.0f)
            return false;
        auto &registry = _scene->GetRegister();
        auto *volume = registry.GetComponent<ECS::PostprocessVolumeComponent>(_root_entity);
        if (display_device != "sRGB" || look != "None" ||
            (view_transform != "Standard" && view_transform != "AgX" && view_transform != "Filmic"))
        {
            if (volume != nullptr && volume->_is_global)
            {
                volume->_is_global = false;
                _scene->MarkDocumentEdited();
            }
            LOG_WARNING("[BlenderLiveLink] Unsupported display settings: view={}, display={}, look={}",
                        view_transform, display_device, look);
            return true;
        }
        constexpr i32 kSourceDisplayPriority = 100;
        const auto mode = view_transform == "Standard" ? Render::EToneMappingMode::kStandard :
            view_transform == "Filmic" ? Render::EToneMappingMode::kFilmic : Render::EToneMappingMode::kAgx;
        const f32 linear_exposure = std::exp2(exposure_ev);
        if (volume != nullptr && volume->_is_global && volume->_priority == kSourceDisplayPriority && !volume->_settings._bloom._enabled
            && volume->_settings._tone_mapping._mode == mode && volume->_settings._tone_mapping._exposure == linear_exposure
            && volume->_settings._tone_mapping._gamma == display_gamma)
            return true;
        if (volume == nullptr)
            volume = &registry.AddComponent<ECS::PostprocessVolumeComponent>(_root_entity);
        _scene->MarkDocumentEdited();
        volume->_is_global = true;
        volume->_priority = kSourceDisplayPriority;
        volume->_settings._bloom._enabled = false;
        volume->_settings._tone_mapping._mode = mode;
        volume->_settings._tone_mapping._exposure = linear_exposure;
        volume->_settings._tone_mapping._gamma = display_gamma;
        return true;
    }

    bool LiveLinkSession::UpsertCamera(const std::string& payload)
    {
        if (_scene == nullptr)
            return false;
        rapidjson::Document document;
        document.Parse(payload.data(), payload.size());
        std::string guid_text, type;
        if (!document.IsObject() || !ReadString(document, "guid", guid_text) || !ReadString(document, "type", type))
            return false;
        const auto entity = _entities.find(guid_text);
        if (entity == _entities.end() || !_scene->IsValidEntity(entity->second))
            return false;
        auto& registry = _scene->GetRegister();
        auto* camera_component = registry.GetComponent<ECS::CCamera>(entity->second);
        f32 fov_degrees = 50.f, aspect = 16.f / 9.f, ortho_size = 10.f, near_clip = 0.1f, far_clip = 1000.f;
        const auto read_float = [&document](const char* key, f32& value)
        {
            const auto field = document.FindMember(key);
            if (field != document.MemberEnd() && field->value.IsNumber())
                value = field->value.GetFloat();
        };
        read_float("fov_degrees", fov_degrees);
        read_float("aspect", aspect);
        read_float("ortho_size", ortho_size);
        read_float("near_clip", near_clip);
        read_float("far_clip", far_clip);
        const auto vertical_fov = document.FindMember("fov_y_degrees");
        if (vertical_fov != document.MemberEnd() && vertical_fov->value.IsNumber())
            fov_degrees = vertical_fov->value.GetFloat();
        else
            fov_degrees = 2.0f * std::atan(std::tan(fov_degrees * Math::k2Radius * 0.5f) / std::max(aspect, 0.001f)) / Math::k2Radius;
        Vector2f projection_offset = Vector2f::kZero;
        const auto offset = document.FindMember("projection_offset");
        if (offset != document.MemberEnd())
        {
            if (!offset->value.IsArray() || offset->value.Size() != 2u
                || !offset->value[0].IsNumber() || !offset->value[1].IsNumber()) return false;
            projection_offset = Vector2f(offset->value[0].GetFloat(), offset->value[1].GetFloat());
        }
        if (!std::isfinite(fov_degrees) || !std::isfinite(aspect) || !std::isfinite(ortho_size)
            || !std::isfinite(near_clip) || !std::isfinite(far_clip)
            || !std::isfinite(projection_offset.x) || !std::isfinite(projection_offset.y)) return false;
        if (type != "PERSP" && type != "ORTHO")
            return false;
        const auto camera_type = type == "ORTHO" ? Render::ECameraType::kOrthographic : Render::ECameraType::kPerspective;
        const f32 safe_fov = std::clamp(fov_degrees, 1.f, 179.f), safe_aspect = std::max(aspect, 0.001f);
        const f32 safe_size = std::max(ortho_size, 0.001f), safe_near = std::max(near_clip, 0.001f);
        const f32 safe_far = std::max(far_clip, safe_near + 0.01f);
        const Vector3f local_forward(0.f, -1.f, 0.f), local_up(0.f, 0.f, -1.f);
        if (camera_component != nullptr)
        {
            const auto& previous = camera_component->_camera;
            if (previous.LocalForward() == local_forward && previous.LocalUp() == local_up && previous.ReverseProjectionX()
                && previous.ProjectionOffset() == projection_offset && previous.LockAspect() && previous.Type() == camera_type
                && previous.VerticalFov() == safe_fov && previous.Aspect() == safe_aspect && previous.Size() == safe_size
                && previous.Near() == safe_near && previous.Far() == safe_far)
                return true;
        }
        if (camera_component == nullptr)
            camera_component = &registry.AddComponent<ECS::CCamera>(entity->second);
        _scene->MarkDocumentEdited();
        auto& camera = camera_component->_camera;
        // The entity remains in the ordinary converted object basis; only the camera interprets its local view axes.
        camera.SetLocalViewAxes(local_forward, local_up);
        camera.ReverseProjectionX(true);
        camera.ProjectionOffset(projection_offset);
        camera.LockAspect(true);
        camera.Type(camera_type);
        camera.VerticalFov(safe_fov);
        camera.Aspect(safe_aspect);
        camera.Size(safe_size);
        camera.Near(safe_near);
        camera.Far(safe_far);
        return true;
    }

    void LiveLinkSession::End() noexcept
    {
        CpuDiagnosticScope diagnostic_scope("live_link.end_prune");
        _prototype_assets.clear();
        if (!_full_sync_active || _full_sync_failed || !_staging_scene || _scene != _staging_scene.get()
            || _target_scene == nullptr || _target_scene != ActiveEditScene() || _target_scene->ID() != _target_scene_id)
        {
            ResetSceneState(_reuse_enabled);
            return;
        }
        try
        {
            for (const auto &[guid, parent_guid] : _parent_guids)
            {
                const auto child = _entities.find(guid);
                const auto parent = _entities.find(parent_guid);
                const ECS::Entity parent_entity = parent == _entities.end() || !_seen.contains(parent_guid) ? _root_entity : parent->second;
                if (child != _entities.end() && child->second != parent_entity && !_scene->Reparent(child->second, parent_entity, false))
                    throw std::runtime_error("Live Link staged hierarchy is invalid");
            }
            if (!CommitStagedScene())
                throw std::runtime_error("Live Link staged scene could not be committed");
            MarkAssetsCommitted();
            _scene = _target_scene;
            _staging_scene.reset();
            _target_scene = nullptr;
            _target_scene_id = 0u;
            _full_sync_active = false;
            _preview_committed = _preview_mode;
            if (!_preview_mode)
                FinishColdSourceBatch();
            DiscardUncommittedAssets();
            _mesh_cache.Prune();
            CpuDiagnosticCollector::Count("live_link.reuse_fact_entries", _reuse_facts.Size());
            CpuDiagnosticCollector::Count("live_link.reuse_fact_bytes", _reuse_facts.Bytes());
            CpuDiagnosticCollector::Count("live_link.reuse_mesh_cache_payload_bytes", _mesh_cache.PayloadBytes());
        }
        catch (const std::exception &exception)
        {
            LOG_ERROR("[BlenderLiveLink] Scene commit failed: {}", exception.what());
            ResetSceneState(_reuse_enabled);
            _last_apply_succeeded = false;
        }
        catch (...)
        {
            LOG_ERROR("[BlenderLiveLink] Scene commit failed: unknown exception");
            ResetSceneState(_reuse_enabled);
            _last_apply_succeeded = false;
        }
    }

    void LiveLinkSession::Clear() noexcept
    {
        ResetSceneState();
        _saving_assets = false;
        _save_keys.clear();
        _save_cursor = _save_total = 0u;
        _pending_assets.clear();
        _save_error.clear();
        _needs_full_resync = true;
        _meshes.clear();
        _transient_meshes.clear();
        _mesh_cache.Clear();
        _materials.clear();
        _textures.clear();
        _world_revision.clear();
        _mesh_revisions.clear();
    }

    void LiveLinkSession::ResetSceneState(bool keep_resource_facts) noexcept
    {
        FinishColdSourceBatch();
        _last_sync_hashless = false;
        ResetPreviewTextures();
        _scene = nullptr;
        _staging_scene.reset();
        _target_scene = nullptr;
        _target_scene_id = 0u;
        _root_entity = ECS::kInvalidEntity;
        _session_guid.clear();
        _entities.clear();
        _seen.clear();
        _parent_guids.clear();
        _object_types.clear();
        ClearObjectMaterialGuids();
        _mesh_material_slots.clear();
        _meshes.clear();
        _prototype_assets.clear();
        _transient_meshes.clear();
        if (!keep_resource_facts)
        {
            _mesh_cache.Clear();
            _reuse_facts.Clear();
            _reuse_scope.clear();
            _reuse_registry.reset();
            _reuse_mount_epoch = 0u;
            _reuse_scene_id = 0u;
        }
        _materials.clear();
        _textures.clear();
        DiscardUncommittedAssets();
        _world_revision.clear();
        _mesh_revisions.clear();
        _full_sync_active = false;
        _full_sync_failed = false;
        _staged_world_received = false;
        _staged_settings_received = false;
        _needs_full_resync = true;
    }
}
