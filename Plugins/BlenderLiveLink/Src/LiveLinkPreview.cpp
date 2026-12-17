#include "LiveLinkSession.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetStorage.h"
#include "Assets/TextureArtifact.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/Path.h"
#include "Render/GraphicsContext.h"
#include "Render/Buffer.h"
#include "Render/Shader.h"
#include "Scene/Scene.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>

namespace Ailu
{
    LiveLinkSession::~LiveLinkSession()
    {
        ResetPreviewTextures();
    }

    void LiveLinkSession::ResetPreviewTextures() noexcept
    {
        FinishColdSourceBatch();
        try
        {
            if (!_preview_textures.empty())
            {
                auto &resources = AssetSystem::Get();
                for (auto &[key, entry] : _preview_textures)
                {
                    if (entry._ticket)
                    {
                        resources.CancelExternalTexturePrepare(entry._ticket);
                        resources.ReleaseExternalTexturePrepare(entry._ticket);
                    }
                }
            }
        }
        catch (...)
        {
            LOG_WARNING("[BlenderLiveLink] Preview preparation cancellation failed during reset");
        }
        _preview_material_payloads.clear();
        _preview_material_inputs.clear();
        _preview_material_cold_sources.clear();
        _preview_textures.clear();
        _preview_mode = _resolving_preview_material = _preview_committed = false;
        _resolving_cold_material = false;
        _preview_frame_ready = false;
        _preview_gpu_ready_present_count = ~u64{0u};
    }

    Ref<Render::Texture2D> LiveLinkSession::PreparedPreviewTexture(const String &key) const
    {
        const auto found = _preview_textures.find(key);
        return found != _preview_textures.end() ? found->second._texture.lock() : nullptr;
    }

    bool LiveLinkSession::PreviewTextureFailed(const String &key) const
    {
        const auto found = _preview_textures.find(key);
        return found != _preview_textures.end() && found->second._preview_failed;
    }

    bool LiveLinkSession::HasUnfinishedRefinement() const noexcept
    {
        const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
        const ObjectId scene_id = scene ? scene->ID() : ObjectId{};
        if (!scene)
            return false;
        const auto mount_epoch = AssetSystem::Get().Storage().MountEpoch();
        std::unordered_set<Object *> previews;
        for (const auto &[key, pending] : _pending_assets)
        {
            if (pending._scene_id == scene_id && pending._mount_epoch == mount_epoch && pending._preview_only)
                if (const auto preview = pending._preview_snapshot.lock())
                    previews.insert(preview.get());
        }
        if (previews.empty())
            return false;
        // Published texture identity alone cannot find an old snapshot after partial material replacement.
        // Only actual scene consumers should block saving; superseded uncommitted records may remain pinned.
        for (const auto &mesh : scene->GetRegister().View<ECS::StaticMeshComponent>())
            for (const auto &material : mesh._p_mats)
                if (material)
                    for (const auto &[property, texture] : material->BoundTextures())
                        if (previews.contains(texture.get()))
                            return true;
        for (const auto &world : scene->GetRegister().View<ECS::EnvironmentComponent>())
            for (const auto &guid : {world._texture, world._background_texture})
                if (!guid.IsEmpty() && previews.contains(AssetSystem::Get().GetHandle<Render::Texture2D>(guid).ResolveMutableSnapshot().get()))
                    return true;
        return false;
    }

    void LiveLinkSession::RebindRefinedTexture(const Guid &texture_guid, const Ref<Render::Texture2D> &previous_texture,
                                               const Ref<Render::Texture2D> &texture)
    {
        auto &resources = AssetSystem::Get();
        for (auto &[source_guid, binding] : _materials)
        {
            const auto current = binding.Get();
            if (!current)
                continue;
            Ref<Render::Material> candidate;
            for (const auto &[property, previous] : current->BoundTextures())
            {
                if (previous && (previous == previous_texture || resources.GetAssetGuid(previous.get()) == texture_guid) && previous != texture)
                {
                    if (!candidate)
                        candidate = current->CreateInstance();
                    candidate->SetTexture(property, texture.get());
                }
            }
            if (!candidate)
                continue;
            const auto guid = resources.GetAssetGuid(current.get());
            const auto pending = _pending_assets.find(guid.ToString());
            if (pending == _pending_assets.end())
                throw std::runtime_error("Refined material has no deferred owner");
            const auto saved_metadata = pending->second;
            AssetCreateRequest request;
            request._uri = saved_metadata._uri;
            request._object = candidate;
            request._overwrite = true;
            request._expected_snapshot_revision = resources.GetHandle<Render::Material>(guid).GetRevision();
            Vector<AssetDependency> dependencies;
            const auto append = [&resources, &dependencies](Object *object)
            {
                const auto dependency = resources.GetAssetGuid(object);
                if (!dependency.IsEmpty() && std::none_of(dependencies.begin(), dependencies.end(),
                    [&dependency](const auto &item) { return item._guid == dependency; }))
                    dependencies.emplace_back(dependency, EAssetDependencyType::kRuntime);
            };
            append(candidate->GetShader());
            for (const auto &[property, bound] : candidate->BoundTextures())
                append(bound.get());
            if (!RegisterDeferred(request, dependencies))
                throw std::runtime_error("Refined material publication failed");
            auto &metadata = _pending_assets.at(guid.ToString());
            metadata._material_input = saved_metadata._material_input;
            metadata._material_textures = saved_metadata._material_textures;
            metadata._reuse_key = saved_metadata._reuse_key;
            metadata._reuse_input = saved_metadata._reuse_input;
            if (!RebindMaterialUsers(source_guid))
                throw std::runtime_error("Refined material consumers could not be rebound");
            CpuDiagnosticCollector::Count("live_link.refined_material_published");
        }
    }

    void LiveLinkSession::TickPreviewTextures() noexcept
    try
    {
        if (!_preview_mode || (_preview_textures.empty() && !_preview_committed))
            return;
        auto &resources = AssetSystem::Get();
        const auto scene = SceneManagement::SceneMgr::Get().ActiveScene();
        if (!scene || scene->ID() != _reuse_scene_id || resources.Storage().MountEpoch() != _reuse_mount_epoch)
        {
            ResetPreviewTextures();
            _needs_full_resync = true;
            _full_sync_failed = _full_sync_active;
            return;
        }
        CpuDiagnosticScope scope("live_link.preview_texture_tick");
        if (_preview_committed && !_preview_frame_ready)
        {
            const bool geometry_ready = std::all_of(_meshes.begin(), _meshes.end(), [](const auto &item)
            {
                const auto &mesh = item.second;
                if (mesh && mesh->GetVertexCount() == 0u)
                    return true;
                if (!mesh || !mesh->GetVertexBuffer() || !mesh->GetVertexBuffer()->IsReady())
                    return false;
                for (u16 submesh = 0u; submesh < mesh->SubmeshCount(); ++submesh)
                {
                    if (mesh->GetIndices(submesh).empty())
                        continue;
                    if (!mesh->GetIndexBuffer(submesh) || !mesh->GetIndexBuffer(submesh)->IsReady())
                        return false;
                }
                return true;
            });
            if (geometry_ready)
            {
                const auto present_count = Render::GraphicsContext::Get().GetPresentCount();
                if (_preview_gpu_ready_present_count == ~u64{0u})
                    _preview_gpu_ready_present_count = present_count;
                else if (present_count > _preview_gpu_ready_present_count)
                    _preview_frame_ready = true;
            }
        }
        u32 integrated = 0u;
        bool submitted = false;
        const auto tick_start = std::chrono::steady_clock::now();
        for (auto &[key, entry] : _preview_textures)
        {
            if (!entry._ticket)
                continue;
            const auto fail = [this, &resources, &entry](String error)
            {
                resources.ReleaseExternalTexturePrepare(entry._ticket);
                entry._ticket = {};
                entry._uploading.reset();
                entry._error = std::move(error);
                if (entry._upload_is_full)
                {
                    entry._full_failed = true;
                    if (const auto texture = entry._texture.lock())
                    {
                        const auto guid = resources.GetAssetGuid(texture.get());
                        const auto pending = _pending_assets.find(guid.ToString());
                        if (pending != _pending_assets.end())
                            pending->second._preview_only = true;
                    }
                }
                else
                {
                    entry._preview_done = entry._preview_failed = true;
                    LOG_WARNING(L"[BlenderLiveLink] Texture unavailable; importing material without it: {}", entry._path.wstring());
                }
                LOG_WARNING("[BlenderLiveLink] Texture preparation failed: {}", entry._error);
            };
            try
            {
                if (entry._uploading)
                {
                    if (!entry._uploading->IsReady())
                        continue;
                    AssetCreateRequest request;
                    Ref<Render::Texture2D> previous;
                    auto settings = entry._settings;
                    if (!entry._upload_is_full)
                        settings._max_size = ETextureMaxSize::k512x512;
                    else
                        // DecodeExternal preserves source size; durable reimport must preserve the same contract.
                        settings._max_size = ETextureMaxSize::k16384x16384;
                    if (entry._upload_is_full)
                    {
                        previous = entry._texture.lock();
                        const auto guid = resources.GetAssetGuid(previous.get());
                        if (guid.IsEmpty() || resources.GetHandle<Render::Texture2D>(guid).GetRevision() != entry._revision
                            || resources.GetHandle<Render::Texture2D>(guid).ResolveMutableSnapshot() != previous)
                            throw std::runtime_error("Preview texture changed before refinement publication");
                        request._expected_snapshot_revision = entry._revision;
                        request._overwrite = true;
                    }
                    else
                        entry._uri = NewTextureVersionPath(entry._key);
                    request._uri = entry._uri;
                    request._object = entry._uploading;
                    request._source_reference = entry._uri + PathUtils::ToUtf8(entry._path.extension());
                    request._external_source_path = entry._path;
                    request._expected_source_hash = entry._hash;
                    request._allow_unverified_external_source = entry._read_lease_source && !entry._upload_is_full && entry._hash.empty();
                    request._import_setting = &settings;
                    if (!RegisterDeferred(request, {}, entry._hash))
                        throw std::runtime_error("Prepared texture deferred publication failed");
                    const auto texture = std::move(entry._uploading);
                    entry._texture = texture;
                    const auto guid = resources.GetAssetGuid(texture.get());
                    entry._revision = resources.GetHandle<Render::Texture2D>(guid).GetRevision();
                    _pending_assets.at(guid.ToString())._preview_only = !entry._upload_is_full;
                    _pending_assets.at(guid.ToString())._preview_snapshot = entry._upload_is_full ? previous : texture;
                    if (!entry._read_lease_source)
                        RememberReusable(entry._key, texture, {}, entry._hash);
                    resources.ReleaseExternalTexturePrepare(entry._ticket);
                    entry._ticket = {};
                    if (entry._upload_is_full)
                    {
                        RebindRefinedTexture(guid, previous, texture);
                        _pending_assets.at(guid.ToString())._preview_snapshot.reset();
                        entry._full_done = true;
                        CpuDiagnosticCollector::Count("live_link.full_texture_published");
                    }
                    else
                    {
                        entry._preview_done = true;
                        CpuDiagnosticCollector::Count("live_link.preview_texture_published");
                    }
                    ++integrated;
                }
                else
                {
                    const auto status = resources.QueryExternalTexturePrepare(entry._ticket);
                    if (status._state == EAssetRequestState::kFailed || status._state == EAssetRequestState::kCancelled)
                        fail(status._error);
                    else if (status._state == EAssetRequestState::kReady)
                    {
                        const bool unverified_preview = entry._read_lease_source && !entry._upload_is_full;
                        const bool computed_original = entry._read_lease_source && entry._upload_is_full && entry._hash.empty();
                        if (!status._artifact || (unverified_preview ? status._source_hash_verified || !status._source_hash.empty()
                            : !status._source_hash_verified || status._source_hash.empty() || (!computed_original && status._source_hash != entry._hash)))
                            throw std::runtime_error("Prepared texture lacks its source proof");
                        if (computed_original)
                            entry._hash = status._source_hash;
                        entry._uploading = CreateTextureFromArtifact(*status._artifact);
                        if (!entry._uploading)
                            throw std::runtime_error("Prepared texture GPU creation failed");
                        entry._uploading->SetSamplerDesc(entry._settings._sampler_desc);
                        entry._uploading->Apply();
                        submitted = true;
                        ++integrated;
                    }
                }
            }
            catch (const std::exception &error)
            {
                fail(error.what());
            }
            if (integrated >= 2u || std::chrono::steady_clock::now() - tick_start >= std::chrono::milliseconds(2))
                break;
        }
        if (submitted)
            Render::GraphicsContext::Get().FlushPendingCommands();

        for (auto it = _preview_material_payloads.begin(); it != _preview_material_payloads.end();)
        {
            const auto &keys = _preview_material_inputs.at(it->first);
            const bool ready = std::all_of(keys.begin(), keys.end(), [this](const auto &key) { return _preview_textures.at(key)._preview_done; });
            if (!ready)
            {
                ++it;
                continue;
            }
            _resolving_preview_material = true;
            _resolving_cold_material = _preview_material_cold_sources.at(it->first);
            const bool applied = UpsertMaterial(it->second);
            _resolving_preview_material = false;
            _resolving_cold_material = false;
            if (!applied)
            {
                _full_sync_failed = true;
                _needs_full_resync = true;
                LOG_ERROR("[BlenderLiveLink] Prepared preview material publication failed");
            }
            _preview_material_inputs.erase(it->first);
            _preview_material_cold_sources.erase(it->first);
            it = _preview_material_payloads.erase(it);
            if (std::chrono::steady_clock::now() - tick_start >= std::chrono::milliseconds(4))
                break;
        }

        if (_needs_full_resync || _full_sync_failed)
        {
            FinishColdSourceBatch();
            return;
        }

        if (!_full_sync_active && _preview_frame_ready && _preview_material_payloads.empty())
        {
            FinishColdSourceBatch();
        }

        size_t active = std::count_if(_preview_textures.begin(), _preview_textures.end(), [](const auto &item)
        {
            return static_cast<bool>(item.second._ticket);
        });
        for (auto &[key, entry] : _preview_textures)
        {
            if (active >= 16u)
                break;
            if (entry._ticket || entry._preview_failed || entry._full_done || entry._full_failed)
                continue;
            const bool full = entry._preview_done;
            if (full && (!_preview_frame_ready || _full_sync_active || !_preview_material_payloads.empty()))
            {
                continue;
            }
            if (full)
            {
                const auto texture = entry._texture.lock();
                const auto guid = resources.GetAssetGuid(texture.get());
                const auto pending = _pending_assets.find(guid.ToString());
                if (pending == _pending_assets.end() || !pending->second._committed)
                {
                    entry._full_done = true; // No current scene consumer needs this superseded preview.
                    continue;
                }
            }
            entry._upload_is_full = full;
            const auto validation = entry._read_lease_source && entry._hash.empty()
                ? (full ? EExternalTextureSourceValidation::kComputeSha256 : EExternalTextureSourceValidation::kReadLease)
                : EExternalTextureSourceValidation::kSha256;
            entry._ticket = resources.RequestExternalTexturePrepare(entry._path, entry._settings, entry._hash, full ? 0u : 512u, validation);
            if (!entry._ticket)
                throw std::runtime_error("External texture preparation ticket was rejected");
            ++active;
        }
    }
    catch (const std::exception &error)
    {
        FinishColdSourceBatch();
        _resolving_preview_material = false;
        _resolving_cold_material = false;
        _full_sync_failed = _full_sync_active;
        _needs_full_resync = true;
        _preview_material_payloads.clear();
        _preview_material_inputs.clear();
        _preview_material_cold_sources.clear();
        LOG_ERROR("[BlenderLiveLink] Preview texture update failed: {}", error.what());
    }
}
