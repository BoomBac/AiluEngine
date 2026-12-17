#include "LiveLinkSession.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Scene/Scene.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <stdexcept>
#include <stringbuffer.h>
#include <writer.h>

namespace Ailu
{
    bool LiveLinkSession::RegisterDeferred(const AssetCreateRequest &request, std::span<const AssetDependency> dependencies, String source_hash)
    {
        CpuDiagnosticScope registration_scope("live_link.register_deferred");
        auto &resources = AssetSystem::Get();
        const auto result = resources.Authoring().CreateDeferred(request, dependencies);
        if (!result)
        {
            LOG_ERROR("[BlenderLiveLink] Deferred registration failed: {}: {}", result._code, result._message);
            return false;
        }
        PendingAsset pending;
        pending._guid = result._guid;
        pending._uri = request._uri;
        pending._object = request._object;
        pending._revision = resources.GetHandle<Object>(result._guid).GetRevision();
        pending._edit_revision = resources.Authoring().EditState(result._guid)._revision;
        pending._scene_id = _reuse_scene_id;
        pending._mount_epoch = _reuse_mount_epoch;
        pending._source_reference = request._source_reference;
        pending._external_source_path = request._external_source_path;
        pending._source_hash = std::move(source_hash);
        if (const auto *settings = dynamic_cast<const TextureImportSetting *>(request._import_setting))
            pending._texture_settings = *settings;
        pending._committed = !_full_sync_active;
        _pending_assets.insert_or_assign(result._guid.ToString(), std::move(pending));
        CpuDiagnosticCollector::Count("live_link.assets_registered_deferred");
        return true;
    }

    bool LiveLinkSession::RegisterTextures(std::span<const LiveLinkPendingTexture> textures)
    {
        for (const auto &texture : textures)
        {
            AssetCreateRequest request;
            request._uri = texture._uri;
            request._object = texture._texture;
            request._source_reference = texture._source_reference;
            request._external_source_path = texture._external_source_path;
            request._expected_source_hash = texture._source_hash;
            request._allow_unverified_external_source = UseColdSources() && texture._source_hash.empty() && !texture._external_source_path.empty();
            request._import_setting = &texture._settings;
            if (!RegisterDeferred(request, {}, texture._source_hash))
                return false;
            _textures.insert_or_assign(texture._cache_key, texture._texture);
            RememberReusable(texture._cache_key, texture._texture, {}, texture._source_hash);
        }
        return true;
    }

    void LiveLinkSession::MarkAssetsCommitted()
    {
        const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (!scene)
            return;
        auto &resources = AssetSystem::Get();
        std::unordered_map<Object *, PendingAsset *> preview_owners;
        for (auto &[key, pending] : _pending_assets)
        {
            if (pending._scene_id == scene->ID() && pending._mount_epoch == resources.Storage().MountEpoch())
            {
                pending._committed = false;
                if (pending._preview_only)
                    if (const auto snapshot = pending._preview_snapshot.lock())
                        preview_owners.emplace(snapshot.get(), &pending);
            }
        }
        const auto mark = [this, &resources, &preview_owners, scene](const Ref<Object> &object)
        {
            if (!object)
                return;
            if (const auto preview = preview_owners.find(object.get()); preview != preview_owners.end())
                preview->second->_committed = true;
            const auto found = _pending_assets.find(resources.GetAssetGuid(object.get()).ToString());
            if (found != _pending_assets.end() && found->second._scene_id == scene->ID()
                && found->second._mount_epoch == resources.Storage().MountEpoch() && found->second._object.lock() == object)
                found->second._committed = true;
        };
        auto &registry = scene->GetRegister();
        u32 index = 0u;
        for (const auto &mesh : registry.View<ECS::StaticMeshComponent>())
        {
            const auto entity = registry.GetEntity<ECS::StaticMeshComponent>(index++);
            if (scene->IsEntityPendingDelete(entity))
                continue;
            mark(mesh._p_mesh);
            for (const auto &material : mesh._p_mats)
            {
                mark(material);
                if (material)
                    for (const auto &[property, texture] : material->BoundTextures())
                        mark(texture);
            }
        }
        for (const auto &world : registry.View<ECS::EnvironmentComponent>())
        {
            for (const auto &guid : {world._texture, world._background_texture})
                if (!guid.IsEmpty())
                    mark(resources.GetHandle<Render::Texture2D>(guid).ResolveMutableSnapshot());
        }
    }

    void LiveLinkSession::DiscardUncommittedAssets() noexcept
    {
        try
        {
            auto &resources = AssetSystem::Get();
            std::vector<String> keys;
            for (const auto &[key, pending] : _pending_assets)
                if (!pending._committed)
                    keys.push_back(key);
            const auto rank = [this](const String &key)
            {
                const auto object = _pending_assets.at(key)._object.lock();
                return std::dynamic_pointer_cast<Render::Texture2D>(object) ? 2 : 0;
            };
            std::sort(keys.begin(), keys.end(), [&rank](const auto &first, const auto &second) { return rank(first) < rank(second); });
            for (const auto &key : keys)
            {
                const auto &pending = _pending_assets.at(key);
                if (!resources.Database().Find(pending._guid) || resources.Authoring().DiscardDeferred(pending._guid, pending._revision))
                    _pending_assets.erase(key);
            }
        }
        catch (...)
        {
            // Never unregister a version that may already have acquired a real scene consumer during a failed final commit.
        }
    }

    std::string LiveLinkSession::PersistenceStatusJson() const
    {
        const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
        const auto scene_id = scene ? scene->ID() : ObjectId{};
        const auto mount_epoch = AssetSystem::Get().Storage().MountEpoch();
        size_t count = 0u;
        for (const auto &[guid, pending] : _pending_assets)
        {
            if (pending._committed && pending._scene_id == scene_id && pending._mount_epoch == mount_epoch
                && AssetSystem::Get().Authoring().IsDeferred(pending._guid))
                ++count;
        }
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("pending_assets"); writer.Uint64(count);
        writer.Key("mesh_data_validation"); writer.Bool(_validate_mesh_data);
        writer.Key("first_sync_hashless"); writer.Bool(_last_sync_hashless);
        writer.Key("hashless_sources_active"); writer.Bool(_cold_source_active);
        writer.Key("residency_batch_active"); writer.Bool(_residency_batch != 0u);
        writer.Key("saving"); writer.Bool(_saving_assets);
        writer.Key("can_save_assets"); writer.Bool(count != 0u && !_full_sync_active && !_saving_assets
            && !HasUnfinishedRefinement()
            && !Application::Get()._is_playing_mode && !SceneManagement::SceneMgr::Get().IsTemporaryScene());
        size_t refinement_pending = 0u, refinement_failed = 0u, preview_failed = 0u;
        for (const auto &[key, entry] : _preview_textures)
        {
            preview_failed += entry._preview_failed ? 1u : 0u;
            refinement_failed += entry._full_failed ? 1u : 0u;
            refinement_pending += !entry._texture.expired() && !entry._full_done && !entry._full_failed ? 1u : 0u;
        }
        writer.Key("preview_ready"); writer.Bool(_preview_frame_ready && _preview_material_payloads.empty());
        writer.Key("preview_pending_materials"); writer.Uint64(_preview_material_payloads.size());
        writer.Key("preview_texture_failures"); writer.Uint64(preview_failed);
        writer.Key("refinement_pending"); writer.Uint64(refinement_pending);
        writer.Key("refinement_failed"); writer.Uint64(refinement_failed);
        writer.Key("full_resolution_ready"); writer.Bool(_preview_frame_ready && _preview_material_payloads.empty()
            && preview_failed == 0u && refinement_failed == 0u && refinement_pending == 0u && !HasUnfinishedRefinement());
        const auto preparation = AssetSystem::Get().ExternalTexturePreparationDiagnostics();
        writer.Key("texture_prepare_running"); writer.Uint(preparation._running);
        writer.Key("texture_prepare_reserved_bytes"); writer.Uint64(preparation._reserved_bytes);
        writer.Key("texture_prepare_peak_running"); writer.Uint(preparation._peak_running);
        writer.Key("texture_prepare_peak_reserved_bytes"); writer.Uint64(preparation._peak_reserved_bytes);
        writer.Key("texture_prepare_completed_workers"); writer.Uint64(preparation._completed_workers);
        // Cumulative worker/queue wall sums overlap; these are not an additive preview-ready partition.
        writer.Key("texture_prepare_timings_us"); writer.StartObject();
        const auto &timings = preparation._timings;
        writer.Key("request_setup"); writer.Uint64(timings._request_setup_us);
        writer.Key("admission_wait"); writer.Uint64(timings._admission_wait_us);
        writer.Key("pool_wait"); writer.Uint64(timings._pool_wait_us);
        writer.Key("worker"); writer.Uint64(timings._worker_us);
        writer.Key("hash_before"); writer.Uint64(timings._hash_before_us);
        writer.Key("hash_after"); writer.Uint64(timings._hash_after_us);
        writer.Key("header_estimate"); writer.Uint64(timings._header_estimate_us);
        writer.Key("source_decode"); writer.Uint64(timings._source_decode_us);
        writer.Key("decompress"); writer.Uint64(timings._decompress_us);
        writer.Key("resize"); writer.Uint64(timings._resize_us);
        writer.Key("mips"); writer.Uint64(timings._mips_us);
        writer.Key("pack"); writer.Uint64(timings._pack_us);
        writer.Key("completion_wait"); writer.Uint64(timings._completion_wait_us);
        writer.Key("total"); writer.Uint64(timings._total_us);
        writer.EndObject();
        writer.Key("save_completed_assets"); writer.Uint64(_save_cursor);
        writer.Key("save_total_assets"); writer.Uint64(_save_total);
        writer.Key("save_error"); writer.String(_save_error.data(), static_cast<rapidjson::SizeType>(_save_error.size()));
        writer.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }

    bool LiveLinkSession::SaveAssets(std::string &response, std::string &error)
    {
        response.clear();
        error.clear();
        const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (!scene || Application::Get()._is_playing_mode || SceneManagement::SceneMgr::Get().IsTemporaryScene()
            || _full_sync_active || _saving_assets)
        {
            error = "Finish synchronization in an editing scene before saving assets";
            return false;
        }
        const auto mount_epoch = AssetSystem::Get().Storage().MountEpoch();
        MarkAssetsCommitted();
        if (HasUnfinishedRefinement())
        {
            error = "Original texture refinement is pending or failed; preview textures cannot be saved as full-resolution assets";
            return false;
        }
        DiscardUncommittedAssets();
        std::erase_if(_pending_assets, [](const auto &entry) { return !AssetSystem::Get().Authoring().IsDeferred(entry.second._guid); });
        _save_keys.clear();
        for (const auto &[key, pending] : _pending_assets)
        {
            if (pending._committed && pending._scene_id == scene->ID() && pending._mount_epoch == mount_epoch)
                _save_keys.push_back(key);
        }
        const auto rank = [this](const String &key)
        {
            const auto object = _pending_assets.at(key)._object.lock();
            return std::dynamic_pointer_cast<Render::Texture2D>(object) ? 0 : std::dynamic_pointer_cast<Render::Material>(object) ? 1 : 2;
        };
        std::sort(_save_keys.begin(), _save_keys.end(), [&rank](const String &first, const String &second)
        {
            const auto first_rank = rank(first), second_rank = rank(second);
            return first_rank == second_rank ? first < second : first_rank < second_rank;
        });
        _save_cursor = 0u;
        _save_total = _save_keys.size();
        _save_scene_id = scene->ID();
        _save_mount_epoch = mount_epoch;
        _save_error.clear();
        _saving_assets = !_save_keys.empty();
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("success"); writer.Bool(true);
        writer.Key("accepted"); writer.Bool(true);
        writer.Key("saved_assets"); writer.Uint64(0u);
        writer.Key("pending_assets"); writer.Uint64(_save_total);
        writer.EndObject();
        response.assign(buffer.GetString(), buffer.GetSize());
        return true;
    }

    void LiveLinkSession::SavePendingAsset(const String &key)
    {
        auto &resources = AssetSystem::Get();
        const auto pending = _pending_assets.at(key);
        const auto object = pending._object.lock();
        const auto record = resources.Database().Find(pending._guid);
        const auto handle = resources.GetHandle<Object>(pending._guid);
        if (object && record && record->_uri == pending._uri && handle.ResolveMutableSnapshot() == object
            && !resources.Authoring().IsDeferred(pending._guid)
            && resources.Authoring().CanReuseSavedAsset(pending._guid, pending._uri, object->GetType(), handle.GetRevision()))
        {
            _pending_assets.erase(key);
            return; // An explicit global save may have completed this item between persistence ticks.
        }
        if (!object || !record || record->_uri != pending._uri || handle.ResolveMutableSnapshot() != object
            || handle.GetRevision() != pending._revision || resources.Authoring().EditState(pending._guid)._revision != pending._edit_revision)
            throw std::runtime_error("A pending asset changed after synchronization; sync again before saving");
        std::unique_ptr<LiveLinkReuse::SourceLease> source;
        if (!pending._external_source_path.empty())
        {
            source = std::make_unique<LiveLinkReuse::SourceLease>(pending._external_source_path);
            if (pending._source_hash.empty() || source->Digest() != pending._source_hash)
                throw std::runtime_error("A pending texture source changed or disappeared; sync again before saving");
        }
        AssetCreateRequest request;
        request._uri = pending._uri;
        request._object = object;
        request._overwrite = true;
        request._source_reference = pending._source_reference;
        request._external_source_path = pending._external_source_path;
        request._expected_source_hash = pending._source_hash;
        request._import_setting = pending._texture_settings ? &*pending._texture_settings : nullptr;
        request._expected_snapshot_revision = pending._revision;
        const auto saved = resources.Authoring().CreateAndSave(request);
        if (!saved || saved._guid != pending._guid)
            throw std::runtime_error(saved._message.empty() ? "Asset serialization failed" : saved._message);
        _pending_assets.erase(key);
        if (!pending._reuse_key.empty())
        {
            String input = pending._reuse_input;
            if (const auto material = std::dynamic_pointer_cast<Render::Material>(object); material && !pending._material_input.empty())
            {
                input = pending._material_input;
                for (const auto &[texture_key, guid] : pending._material_textures)
                {
                    LiveLinkReuse::AppendValue(input, texture_key.size());
                    input += texture_key;
                    input += guid.ToString();
                    LiveLinkReuse::AppendValue(input, resources.GetHandle<Render::Texture2D>(guid).GetRevision());
                }
                if (!AppendMaterialDependencies(input, material))
                    input.clear();
            }
            if (!std::dynamic_pointer_cast<Render::Material>(object) || !input.empty())
                RememberReusable(pending._reuse_key, object, std::move(input), pending._source_hash);
        }
        CpuDiagnosticCollector::Count("live_link.assets_explicitly_saved");
    }

    void LiveLinkSession::TickPersistence() noexcept
    {
        if (!_saving_assets)
            return;
        try
        {
            const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (!scene || scene->ID() != _save_scene_id || AssetSystem::Get().Storage().MountEpoch() != _save_mount_epoch
                || Application::Get()._is_playing_mode || SceneManagement::SceneMgr::Get().IsTemporaryScene() || _full_sync_active)
                throw std::runtime_error("Scene or synchronization changed; the saved prefix is retained, save again in the original scene");
            CpuDiagnosticScope save_scope("live_link.explicit_save_assets");
            const auto started = std::chrono::steady_clock::now();
            do
            {
                SavePendingAsset(_save_keys.at(_save_cursor));
                ++_save_cursor;
            } while (_save_cursor < _save_keys.size()
                && std::chrono::steady_clock::now() - started < std::chrono::milliseconds(16));
            if (_save_cursor == _save_keys.size())
            {
                _saving_assets = false;
                _save_keys.clear();
            }
        }
        catch (const std::exception &exception)
        {
            _save_error = exception.what();
            _saving_assets = false;
            _save_keys.clear();
        }
        catch (...)
        {
            _save_error = "Unexpected asset serialization failure; the saved prefix is retained";
            _saving_assets = false;
            _save_keys.clear();
        }
    }
}
