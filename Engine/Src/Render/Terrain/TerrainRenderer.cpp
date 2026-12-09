#include "Render/Terrain/TerrainRenderer.h"
#include "Render/Renderer.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/FrameResource.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ShadowSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainLod.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kGeometryStage = 0u;
        constexpr u32 kShadowStage = 1u;
        constexpr u32 kMotionStage = 2u;
        constexpr u32 kWireframeStage = 3u;
        constexpr u32 kPatchVertexCount = kTerrainPatchCells * kTerrainPatchCells * 6u;
        constexpr u32 kMaxViewPatches = 262144u;
        using InstanceKey = std::pair<ObjectId, u64>;

        struct TerrainGpuPatch
        {
            u32 _cell_x = 0u, _cell_z = 0u, _lod = 0u, _edge_mask = 0u;
        };
        static_assert(sizeof(TerrainGpuPatch) == 16u);

        TerrainLodView LodView(const Camera &camera, const TerrainRenderInstance &instance, u32 height)
        {
            TerrainLodView view;
            view._camera_position = camera.Position();
            view._translation = instance._translation;
            const auto &projection = camera.GetProj();
            view._perspective = std::abs(projection[3][3]) < 0.5f;
            const f32 projection_scale = std::max(std::abs(projection[1][1]), 1e-6f);
            view._fov_y_radians = 2.0f * std::atan(1.0f / projection_scale);
            view._orthographic_height = 2.0f / projection_scale;
            view._viewport_height = static_cast<f32>(height);
            view._near_distance = std::max(camera.Near(), 0.001f);
            view._lod_error = instance._lod_error;
            view._cull = true;
            view._frustum = camera.GetViewFrustum();
            view._capacity = kMaxViewPatches;
            return view;
        }

        Ref<Texture2D> UploadTexture(const TerrainData &data, bool height)
        {
            const auto resolution = height ? data._height_resolution : data._weight_resolution;
            TextureDesc desc;
            desc._width = static_cast<u16>(resolution.x);
            desc._height = static_cast<u16>(resolution.y);
            desc._format = height ? EALGFormat::kALGFormatR32_FLOAT : EALGFormat::kALGFormatR8G8B8A8_UNORM;
            desc._mip_num = 1u;
            auto texture = Texture2D::Create(desc);
            texture->Name(height ? "Terrain/CanonicalHeightR32" : "Terrain/CanonicalWeightsRGBA8");
            Vector<u8> bytes;
            if (height)
            {
                bytes.resize(data._heights.size() * sizeof(f32));
                std::memcpy(bytes.data(), data._heights.data(), bytes.size());
            }
            else
            {
                bytes.assign(data._weights.begin(), data._weights.end());
            }
            texture->SetPixelData(bytes.data(), 0u);
            texture->Apply();
            return texture;
        }

        bool TextureReady(Texture *texture)
        {
            return texture && texture->UploadRevision() != 0u && texture->IsReady() && texture->NativeResource()._res != nullptr;
        }
    }

    class TerrainStagePass final : public RenderPass
    {
    public:
        TerrainStagePass(TerrainRenderer &owner, u32 stage, const char *name, u16 event) : RenderPass(name), _owner(owner), _stage(stage)
        {
            _event = static_cast<ERenderPassEvent>(event);
        }
        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override { _owner.RecordStage(_stage, graph, data); }
    private:
        TerrainRenderer &_owner;
        u32 _stage;
    };

    struct TerrainRenderer::Impl
    {
        struct AssetState
        {
            Ref<const TerrainAsset> _asset;
            Guid _guid;
            u64 _revision = 0u;
            u64 _cpu_hash = 0u;
            u64 _last_used_frame = 0u;
            Ref<Texture2D> _height;
            Ref<Texture2D> _weights;
            TerrainLodData _lod;
            std::array<AssetRef<Texture2D>, 12> _layer_textures;
            String _error;
            bool Ready() const
            {
                if (!_error.empty() || !TextureReady(_height.get()) || !TextureReady(_weights.get()))
                    return false;
                for (const auto &reference : _layer_textures)
                {
                    if (reference.IsAssigned() && !TextureReady(reference.ResolveMutableSnapshot().get()))
                        return false;
                }
                return true;
            }
        };
        struct DrawBatch
        {
            Ref<AssetState> _asset;
            Ref<GPUBuffer> _patches;
            Ref<Material> _material;
            TerrainRenderInstance _instance;
            u32 _patch_count = 0u;
            u64 _signature = 0u;
        };
        struct ShadowPacket
        {
            EShadowViewType _type;
            u16 _target_slice = 0u;
            u16 _shadow_map_index = 0u;
            Vector<DrawBatch> _batches;
        };
        struct ViewPacket
        {
            u64 _frame = 0u;
            ObjectId _scene = kInvalidObjectId;
            Vector<DrawBatch> _batches;
            Vector<ShadowPacket> _shadows;
        };

        AssetRef<Shader> _shader;
        std::array<Scope<TerrainStagePass>, 4> _passes;
        std::map<ObjectId, Ref<AssetState>> _assets;
        std::map<Guid, Ref<AssetState>> _completed;
        std::map<u64, Ref<ViewPacket>> _views;
        struct ViewHistory
        {
            u64 _signature = 0u;
            u64 _frame = 0u;
        };
        std::map<std::pair<u64, InstanceKey>, ViewHistory> _history;
        mutable std::mutex _status_mutex;
        std::map<InstanceKey, TerrainRenderStatus> _statuses;
        u64 _current_frame = 0u;
        i32 _fixed_lod = -1;

        void UpdateStatus(const TerrainRenderInstance &instance, u64 frame, ETerrainDerivedState state, const String &error)
        {
            std::lock_guard lock(_status_mutex);
            auto &status = _statuses[{instance._scene_identity, instance._entity_identity}];
            status._scene_identity = instance._scene_identity;
            status._entity_identity = instance._entity_identity;
            status._asset_guid = instance._asset_guid;
            status._asset_revision = instance._asset_revision;
            status._instance_epoch = instance._instance_epoch;
            status._translation = instance._translation;
            status._lod_error = instance._lod_error;
            status._layer_mask = instance._layer_mask;
            status._cast_shadow = instance._cast_shadow;
            status._frame_index = frame;
            status._state = state;
            status._error = error;
            status._visible_patches = status._triangles = status._shadow_patches = 0u;
        }

        void Prepare(const TerrainRenderInstance &instance, u64 frame)
        {
            UpdateStatus(instance, frame, instance._state, instance._error);
            if (!instance._asset || instance._state == ETerrainDerivedState::kFailed || instance._state == ETerrainDerivedState::kNotRequired)
                return;
            if (!_shader.IsAssigned())
            {
                _shader = AssetSystem::Get().Load<Shader>(kTerrainShaderUri);
                if (!_shader.IsAssigned())
                {
                    UpdateStatus(instance, frame, ETerrainDerivedState::kFailed, "Terrain native Shader could not be loaded");
                    return;
                }
            }
            auto &entry = _assets[instance._asset->ID()];
            if (!entry)
            {
                entry = MakeRef<AssetState>();
                entry->_asset = instance._asset;
                entry->_guid = instance._asset_guid;
                entry->_revision = instance._asset_revision;
                try
                {
                    u64 resident_bytes = 0u;
                    for (const auto &[id, cached] : _assets)
                        resident_bytes += cached->_asset->GetData()._heights.size() * sizeof(f32) + cached->_asset->GetData()._weights.size();
                    if (resident_bytes > 512ull * 1024ull * 1024ull)
                        throw std::runtime_error("Terrain renderer exceeds explicit 512 MiB authoritative upload budget");
                    if (!BuildTerrainLod(entry->_asset->GetData(), entry->_lod, &entry->_error))
                        throw std::runtime_error(entry->_error);
                    Vector<u8> encoded;
                    if (!SerializeTerrainPayload(entry->_asset->GetData(), encoded, &entry->_error))
                        throw std::runtime_error(entry->_error);
                    entry->_cpu_hash = TerrainPayloadHash(encoded);
                    entry->_height = UploadTexture(entry->_asset->GetData(), true);
                    entry->_weights = UploadTexture(entry->_asset->GetData(), false);
                    const auto &layers = entry->_asset->GetData()._layers;
                    for (size_t index = 0u; index < layers.size(); ++index)
                    {
                        const auto &layer = layers[index];
                        const std::array<Guid, 3> identities{layer._albedo, layer._normal, layer._mask};
                        for (size_t channel = 0u; channel < identities.size(); ++channel)
                        {
                            if (!identities[channel].IsEmpty())
                            {
                                entry->_layer_textures[index * 3u + channel] = AssetSystem::Get().Load<Texture2D>(identities[channel]);
                                if (!entry->_layer_textures[index * 3u + channel].IsAssigned())
                                    throw std::runtime_error("Terrain layer Texture2D could not be loaded");
                                const auto texture = entry->_layer_textures[index * 3u + channel].Resolve();
                                if (texture && channel != 0u && texture->sRGB())
                                    throw std::runtime_error("Terrain normal and mask textures must use linear data sampling");
                            }
                        }
                    }
                }
                catch (const std::exception &error)
                {
                    entry->_error = error.what();
                }
            }
            entry->_last_used_frame = frame;
            if (entry->Ready())
                _completed[entry->_guid] = entry;
            std::lock_guard lock(_status_mutex);
            auto &status = _statuses[{instance._scene_identity, instance._entity_identity}];
            status._cpu_hash = entry->_cpu_hash;
            status._uploaded_revision = entry->_height && entry->_height->UploadRevision() ? entry->_revision : 0u;
            status._ready_revision = entry->Ready() ? entry->_revision : 0u;
            if (entry->Ready())
                status._state = ETerrainDerivedState::kReady;
            if (!entry->_error.empty())
            {
                status._state = ETerrainDerivedState::kFailed;
                status._error = entry->_error;
            }
        }

        Ref<AssetState> ReadyAsset(const TerrainRenderInstance &instance)
        {
            const auto found = instance._asset ? _assets.find(instance._asset->ID()) : _assets.end();
            if (found == _assets.end())
                return nullptr;
            if (found->second->Ready())
            {
                _completed[instance._asset_guid] = found->second;
                return found->second;
            }
            const auto previous = _completed.find(instance._asset_guid);
            return previous != _completed.end() && previous->second->Ready() ? previous->second : nullptr;
        }

        bool BuildBatch(const TerrainRenderInstance &instance, const Camera &camera, u32 height, const Matrix4x4f &matrix,
                        bool point_shadow, DrawBatch &out, String &error, bool directional_shadow = false) try
        {
            if (instance._state == ETerrainDerivedState::kFailed || instance._state == ETerrainDerivedState::kNotRequired || !instance._asset)
                return true;
            if ((instance._layer_mask & camera._layer_mask) == 0u)
                return true;
            auto asset = ReadyAsset(instance);
            if (!asset)
                return true;
            asset->_last_used_frame = _current_frame;
            const auto shader = _shader.ResolveMutableSnapshot();
            if (!shader)
            {
                error = "Terrain native Shader is unavailable";
                return false;
            }
            TerrainPatchSelection selection;
            auto view = LodView(camera, instance, height);
            if (directional_shadow)
            {
                // Camera stores near/far at 0/1. Directional VS pancaking retains casters before near, so CPU selection must do the same.
                // Duplicate the valid far plane rather than inserting a degenerate plane: XY and far clipping remain unchanged.
                view._frustum._planes[0] = view._frustum._planes[1];
            }
            view._fixed_lod = _fixed_lod;
            if (!SelectTerrainPatches(asset->_lod, view, selection, &error))
                return false;
            if (selection._patches.empty())
                return true;
            Vector<TerrainGpuPatch> patches;
            patches.reserve(selection._patches.size());
            u64 signature = 14695981039346656037ull;
            for (const auto &patch : selection._patches)
            {
                patches.push_back({patch._cell_origin.x, patch._cell_origin.y, patch._lod, patch._edge_mask});
                for (const u32 value : {patch._cell_origin.x, patch._cell_origin.y, patch._lod, patch._edge_mask})
                    signature = (signature ^ value) * 1099511628211ull;
            }
            signature = (signature ^ asset->_revision) * 1099511628211ull;
            signature = (signature ^ asset->_asset->ID()) * 1099511628211ull;
            out._signature = signature;
            out._asset = asset;
            out._instance = instance;
            out._patch_count = static_cast<u32>(patches.size());
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(TerrainGpuPatch);
            desc._element_num = out._patch_count;
            desc._size = static_cast<u64>(desc._element_size) * desc._element_num;
            desc._is_random_write = false;
            desc._is_create_uav = false;
            desc._is_create_srv = true;
            out._patches = GPUBuffer::CreateSync(desc, "Terrain/PerViewPatchList");
            out._patches->SetData(patches);
            out._material = MakeRef<Material>(shader.get(), "Terrain/PerViewInstance");
            if (auto *frame_resource = FrameResource::Active())
            {
                frame_resource->RetainAssetSnapshot(out._material);
                frame_resource->RetainAssetSnapshot(out._patches);
                frame_resource->RetainAssetSnapshot(asset->_height);
                frame_resource->RetainAssetSnapshot(asset->_weights);
            }
            auto &material = *out._material;
            const auto &data = asset->_asset->GetData();
            material.SetBuffer("_TerrainPatches", out._patches.get());
            material.SetTexture("_TerrainHeight", asset->_height.get());
            material.SetTexture("_TerrainWeights", asset->_weights.get());
            material.SetVector("_TerrainTranslation", Vector4f(instance._translation, 0.0f));
            material.SetVector("_TerrainPreviousTranslation", Vector4f(instance._previous_translation, 0.0f));
            material.SetVector("_TerrainSize", Vector4f(data._size.x, data._size.y,
                data._size.x / (data._height_resolution.x - 1u), data._size.y / (data._height_resolution.y - 1u)));
            material.SetVector("_TerrainResolution", Vector4f(static_cast<f32>(data._height_resolution.x), static_cast<f32>(data._height_resolution.y), 0, 0));
            material.SetInt("_TerrainEntity", static_cast<i32>(instance._entity_identity & 0xffffffu));
            material.SetInt("_TerrainLayerCount", static_cast<i32>(data._layers.size()));
            material.SetInt("_TerrainPointShadow", point_shadow ? 1 : 0);
            material.SetInt("_TerrainShadowPancake", directional_shadow ? 1 : 0);
            material.SetMatrix("_TerrainViewProjection", matrix);
            material.SetMatrix("_TerrainNoJitterVP", camera.GetViewProjNoJitter());
            material.SetMatrix("_TerrainPreviousVP", camera.GetPrevViewProj());
            material.SetVector("_TerrainShadowCamera", Vector4f(camera.Position(), camera.Far()));
            material.SetFloat("_TerrainShadowNear", camera.Near());
            for (u32 index = 0u; index < 4u; ++index)
            {
                Vector4f parameters(4.0f, 0.8f, 1.0f, 0.0f);
                if (index < data._layers.size())
                {
                    const auto &layer = data._layers[index];
                    parameters = Vector4f(layer._tile_size, layer._roughness, layer._normal_strength, 0.0f);
                }
                material.SetVector("_TerrainLayer" + std::to_string(index), parameters);
                for (u32 channel = 0u; channel < 3u; ++channel)
                {
                    auto texture = asset->_layer_textures[index * 3u + channel].ResolveMutableSnapshot();
                    const bool active = texture && TextureReady(texture.get());
                    if (texture && channel != 0u && texture->sRGB())
                    {
                        error = "Terrain normal and mask textures must use linear data sampling";
                        return false;
                    }
                    Texture *bound = active ? texture.get() : Texture::s_p_default_white;
                    material.SetTexture("_Terrain" + String(channel == 0u ? "Albedo" : channel == 1u ? "Normal" : "Mask") + std::to_string(index), bound);
                    const String flag = channel == 0u ? "HasAlbedo" : channel == 1u ? "HasNormal" : "HasMask";
                    material.SetInt("_Terrain" + flag + std::to_string(index), active ? 1 : 0);
                }
            }
            return true;
        }
        catch (const std::exception &failure)
        {
            error = failure.what();
            out = {};
            return false;
        }

        static void ReadBatch(RDG::RenderGraphBuilder &builder, const DrawBatch &batch, bool material_inputs)
        {
            builder.Read(builder.Import(batch._asset->_height.get()));
            builder.Read(builder.Import(batch._patches.get()));
            if (material_inputs)
            {
                builder.Read(builder.Import(batch._asset->_weights.get()));
                for (const auto &[id, texture] : batch._material->BoundTextures())
                {
                    if (texture)
                        builder.Read(builder.Import(texture.get()));
                }
            }
        }

        static void Draw(CommandBuffer *cmd, const Vector<DrawBatch> &batches, u16 pass)
        {
            for (const auto &batch : batches)
                cmd->DrawProcedural(batch._material.get(), pass, kPatchVertexCount, batch._patch_count);
        }
    };

    TerrainRenderer::TerrainRenderer() : RenderFeature("Terrain"), _impl(MakeScope<Impl>())
    {
        _impl->_passes[kGeometryStage] = MakeScope<TerrainStagePass>(*this, kGeometryStage, "TerrainGeometry", 180u);
        _impl->_passes[kShadowStage] = MakeScope<TerrainStagePass>(*this, kShadowStage, "TerrainShadows", 80u);
        _impl->_passes[kMotionStage] = MakeScope<TerrainStagePass>(*this, kMotionStage, "TerrainMotion", 451u);
        _impl->_passes[kWireframeStage] = MakeScope<TerrainStagePass>(*this, kWireframeStage, "TerrainWireframe", 601u);
    }

    TerrainRenderer::~TerrainRenderer() = default;

    bool TerrainRenderer::SupportsView(const ResolvedRenderViewConfig &config) const
    {
        return config._path == ERenderPath::kDeferred && config._is_lit && !config._is_debug_voxel;
    }

    void TerrainRenderer::PrepareResources(const SceneRenderData &scene, u64 frame)
    {
        _impl->_current_frame = frame;
        if (scene._terrains)
        {
            for (const auto &instance : *scene._terrains)
                _impl->Prepare(instance, frame);
        }
        for (auto it = _impl->_assets.begin(); it != _impl->_assets.end();)
        {
            if (frame > it->second->_last_used_frame + 3u)
                it = _impl->_assets.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_completed.begin(); it != _impl->_completed.end();)
        {
            if (frame > it->second->_last_used_frame + 3u)
                it = _impl->_completed.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_views.begin(); it != _impl->_views.end();)
        {
            if (frame > it->second->_frame + 3u)
            {
                const auto view_id = it->first;
                for (auto history = _impl->_history.begin(); history != _impl->_history.end();)
                {
                    if (history->first.first == view_id)
                        history = _impl->_history.erase(history);
                    else
                        ++history;
                }
                it = _impl->_views.erase(it);
            }
            else
                ++it;
        }
        std::lock_guard lock(_impl->_status_mutex);
        for (auto it = _impl->_statuses.begin(); it != _impl->_statuses.end();)
        {
            if (frame > it->second._frame_index + 3u)
                it = _impl->_statuses.erase(it);
            else
                ++it;
        }
    }

    void TerrainRenderer::PrepareView(RenderPassContext &data)
    {
        data._view._terrain_renderer = this;
        auto packet = MakeRef<Impl::ViewPacket>();
        packet->_frame = data._frame._frame_index;
        packet->_scene = data._view._scene_identity;
        _impl->_views[data._view._view_id] = packet;
        if (!data._scene_data._terrains || !data._view._camera)
            return;
        const bool enabled = IsActive();
        const bool supported = enabled && SupportsView(data._view._config);
        u32 total = 0u;
        for (const auto &instance : *data._scene_data._terrains)
        {
            if (instance._state == ETerrainDerivedState::kNotRequired || instance._state == ETerrainDerivedState::kFailed)
                continue;
            if (!supported)
            {
                _impl->UpdateStatus(instance, packet->_frame, enabled ? ETerrainDerivedState::kUnsupported : ETerrainDerivedState::kNotRequired,
                    enabled ? "Terrain supports deferred raster camera/probe views; path tracing, voxel debug and pure wireframe are unsupported" :
                    "Terrain rendering is disabled");
                continue;
            }
            Impl::DrawBatch batch;
            String error;
            if (!_impl->BuildBatch(instance, *data._view._camera, data._view._height,
                    data._view._camera->GetViewProjJittered(), false, batch, error))
            {
                _impl->UpdateStatus(instance, packet->_frame, ETerrainDerivedState::kFailed, error);
                continue;
            }
            if (!batch._patch_count)
                continue;
            total += batch._patch_count;
            if (total > kMaxViewPatches)
            {
                packet->_batches.clear();
                for (const auto &affected : *data._scene_data._terrains)
                {
                    if (affected._state != ETerrainDerivedState::kNotRequired && affected._state != ETerrainDerivedState::kFailed)
                        _impl->UpdateStatus(affected, packet->_frame, ETerrainDerivedState::kFailed, "Terrain view exceeds explicit total patch budget");
                }
                break;
            }
            const auto key = std::pair{data._view._view_id, InstanceKey{instance._scene_identity, instance._entity_identity}};
            const auto previous = _impl->_history.find(key);
            const bool history_valid = previous != _impl->_history.end() && previous->second._signature == batch._signature &&
                                       previous->second._frame + 1u == packet->_frame;
            if (!history_valid && data._view._request._purpose == ERenderPurpose::kCamera)
                const_cast<Camera *>(data._view._camera)->MarkTemporalHistoryReset();
            _impl->_history[key] = {batch._signature, packet->_frame};
            batch._material->SetInt("_TerrainMotionValid", history_valid ? 1 : 0);
            {
                std::lock_guard lock(_impl->_status_mutex);
                auto &status = _impl->_statuses[{instance._scene_identity, instance._entity_identity}];
                status._state = batch._asset->_revision == instance._asset_revision ? ETerrainDerivedState::kReady : ETerrainDerivedState::kStale;
                status._ready_revision = batch._asset->_revision;
                status._visible_patches = batch._patch_count;
                status._triangles = batch._patch_count * kTerrainPatchCells * kTerrainPatchCells * 2u;
                if (status._state == ETerrainDerivedState::kStale)
                {
                    const auto requested = _impl->_assets.find(instance._asset->ID());
                    const auto failure = requested != _impl->_assets.end() ? requested->second->_error : String{};
                    status._error = failure.empty() ? "Using the previous complete revision while upload is pending" :
                        "New render data failed; retaining the previous complete revision: " + failure;
                }
                else
                    status._error.clear();
            }
            packet->_batches.push_back(std::move(batch));
        }
        if (!supported || !data._view._render_shadow_maps || !data._view._shadow_set)
            return;
        for (const auto &view : data._view._shadow_set->_views)
        {
            Impl::ShadowPacket shadow{view._type, view._target_slice, view._shadow_map_index, {}};
            u32 shadow_total = 0u;
            for (const auto &instance : *data._scene_data._terrains)
            {
                if (!instance._cast_shadow)
                    continue;
                Impl::DrawBatch batch;
                String error;
                const u32 resolution = view._type == EShadowViewType::kDirectional
                    ? (data._view._shadow_set->_directional._mode == EDirectionalShadowMode::kSingleOrthographic
                        ? QuailtySetting::s_probe_directional_shadow_map_resolution : QuailtySetting::s_cascade_shaodw_map_resolution)
                    : QuailtySetting::s_cascade_shaodw_map_resolution / 2u;
                if (!_impl->BuildBatch(instance, view._camera, resolution, view._shadow_matrix,
                        view._type == EShadowViewType::kPoint, batch, error, view._type == EShadowViewType::kDirectional))
                {
                    _impl->UpdateStatus(instance, packet->_frame, ETerrainDerivedState::kFailed, "Terrain shadow selection failed: " + error);
                    continue;
                }
                if (!batch._patch_count)
                    continue;
                shadow_total += batch._patch_count;
                if (shadow_total > kMaxViewPatches)
                {
                    shadow._batches.clear();
                    for (const auto &affected : *data._scene_data._terrains)
                    {
                        if (affected._cast_shadow && affected._state != ETerrainDerivedState::kNotRequired)
                            _impl->UpdateStatus(affected, packet->_frame, ETerrainDerivedState::kFailed,
                                "Terrain shadow view exceeds explicit total patch budget");
                    }
                    break;
                }
                batch._material->SetVector("_TerrainShadowCamera", Vector4f(view._light_world_position, view._camera_far));
                batch._material->SetFloat("_TerrainShadowNear", view._camera_near);
                batch._material->SetInt("_TerrainShadowPancake", view._type == EShadowViewType::kDirectional ? 1 : 0);
                {
                    std::lock_guard lock(_impl->_status_mutex);
                    _impl->_statuses[{instance._scene_identity, instance._entity_identity}]._shadow_patches += batch._patch_count;
                }
                shadow._batches.push_back(std::move(batch));
            }
            packet->_shadows.push_back(std::move(shadow));
        }
    }

    void TerrainRenderer::AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &config)
    {
        renderer.EnqueuePass(_impl->_passes[kShadowStage].get());
        renderer.EnqueuePass(_impl->_passes[kGeometryStage].get());
        if (config._purpose == ERenderPurpose::kCamera)
            renderer.EnqueuePass(_impl->_passes[kMotionStage].get());
        if (config._is_wireframe)
            renderer.EnqueuePass(_impl->_passes[kWireframeStage].get());
    }

    void TerrainRenderer::SetFixedLodDebug(i32 lod)
    {
        _impl->_fixed_lod = std::max(lod, -1);
    }

    Vector<TerrainRenderStatus> TerrainRenderer::Statuses() const
    {
        std::lock_guard lock(_impl->_status_mutex);
        Vector<TerrainRenderStatus> result;
        for (const auto &[key, status] : _impl->_statuses)
            result.push_back(status);
        return result;
    }

    void TerrainRenderer::RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end())
            return;
        const auto packet = found->second;
        if (stage == kShadowStage)
        {
            for (const auto &shadow : packet->_shadows)
            {
                if (shadow._batches.empty())
                    continue;
                const auto original = shadow._type == EShadowViewType::kDirectional ? data._rg_handles._main_light_shadow_map :
                    shadow._type == EShadowViewType::kPoint ? data._rg_handles._point_light_shadow_maps : data._rg_handles._addi_shadow_maps;
                auto target = std::make_shared<RDG::RGHandle>(original);
                graph.AddPass("TerrainShadow", {}, [shadow, target](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(*target, EResourceUsage::kDSV);
                    *target = builder.Write(*target, EResourceUsage::kDSV);
                    for (const auto &batch : shadow._batches)
                        Impl::ReadBatch(builder, batch, false);
                }, [shadow, target](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
                {
                    auto *texture = graph.Resolve<RenderTexture>(*target);
                    const u16 slice = shadow._type == EShadowViewType::kPoint
                        ? texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, static_cast<ECubemapFace>(shadow._target_slice + 1u),
                            0u, shadow._shadow_map_index)
                        : texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, shadow._target_slice);
                    cmd->SetRenderTargetLoadAction(texture, ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(nullptr, texture, 0u, slice);
                    Impl::Draw(cmd, shadow._batches, 1u);
                });
                if (shadow._type == EShadowViewType::kDirectional)
                    data._rg_handles._main_light_shadow_map = *target;
                else if (shadow._type == EShadowViewType::kPoint)
                    data._rg_handles._point_light_shadow_maps = *target;
                else
                    data._rg_handles._addi_shadow_maps = *target;
            }
            return;
        }
        if (packet->_batches.empty())
            return;
        if (stage == kGeometryStage)
        {
            graph.AddPass("TerrainGBuffer", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                for (auto &target : data._rg_handles._gbuffers)
                {
                    builder.Read(target, EResourceUsage::kWriteRTV);
                    target = builder.Write(target);
                }
                builder.Read(data._rg_handles._surface_primitive, EResourceUsage::kWriteRTV);
                data._rg_handles._surface_primitive = builder.Write(data._rg_handles._surface_primitive);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                data._rg_handles._depth_target = builder.Write(data._rg_handles._depth_target, EResourceUsage::kDSV);
                builder.Read(data._rg_handles._environment_sh);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, true);
            }, [this, packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                auto targets = data._rg_handles._gbuffers;
                targets.push_back(data._rg_handles._surface_primitive);
                for (const auto target : targets)
                    cmd->SetRenderTargetLoadAction(target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargets(targets, data._rg_handles._depth_target);
                Impl::Draw(cmd, packet->_batches, 0u);
                std::lock_guard lock(_impl->_status_mutex);
                for (const auto &batch : packet->_batches)
                {
                    auto &status = _impl->_statuses[{batch._instance._scene_identity, batch._instance._entity_identity}];
                    status._recorded_revision = batch._asset->_revision;
                    status._recorded_view_id = data._view._view_id;
                }
            });
        }
        else if (stage == kMotionStage)
        {
            graph.AddPass("TerrainMotion", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data._rg_handles._motion_vector_tex, EResourceUsage::kWriteRTV);
                data._rg_handles._motion_vector_tex = builder.Write(data._rg_handles._motion_vector_tex);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, false);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                cmd->SetRenderTargetLoadAction(data._rg_handles._motion_vector_tex, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data._rg_handles._motion_vector_tex, data._rg_handles._depth_target);
                Impl::Draw(cmd, packet->_batches, 2u);
            });
        }
        else if (stage == kWireframeStage)
        {
            graph.AddPass("TerrainWireframe", {}, [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                data.FinalColorHandle() = builder.Write(data.FinalColorHandle());
                builder.Read(data.FinalDepthHandle(), EResourceUsage::kDSV);
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatch(builder, batch, false);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                cmd->SetRenderTargetLoadAction(data.FinalColorHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data.FinalColorHandle(), data.FinalDepthHandle());
                Impl::Draw(cmd, packet->_batches, 6u);
            });
        }
    }

    void TerrainRenderer::RecordPicking(RDG::RenderGraph &graph, RenderPassContext &data, RenderTexture *color, RenderTexture *depth)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end() || found->second->_batches.empty() || !color || !depth)
            return;
        const auto packet = found->second;
        auto color_handle = std::make_shared<RDG::RGHandle>(graph.Import(color));
        auto depth_handle = std::make_shared<RDG::RGHandle>(graph.Import(depth));
        graph.AddPass("TerrainPickBuffer", {}, [packet, color_handle, depth_handle](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(*color_handle, EResourceUsage::kWriteRTV);
            builder.Read(*depth_handle, EResourceUsage::kDSV);
            *color_handle = builder.Write(*color_handle);
            *depth_handle = builder.Write(*depth_handle, EResourceUsage::kDSV);
            for (const auto &batch : packet->_batches)
                Impl::ReadBatch(builder, batch, false);
        }, [packet, color_handle, depth_handle](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTargetLoadAction(*color_handle, ELoadStoreAction::kLoad);
            cmd->SetRenderTargetLoadAction(*depth_handle, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(*color_handle, *depth_handle);
            Impl::Draw(cmd, packet->_batches, 3u);
        });
    }

    void TerrainRenderer::RecordSelection(RDG::RenderGraph &graph, RenderPassContext &data, RDG::RGHandle &color, RDG::RGHandle depth,
                                          std::span<const u64> selected_entities)
    {
        const auto found = _impl->_views.find(data._view._view_id);
        if (found == _impl->_views.end() || !color.IsValid() || !depth.IsValid())
            return;
        Vector<Impl::DrawBatch> selected;
        for (const auto &batch : found->second->_batches)
        {
            if (std::find(selected_entities.begin(), selected_entities.end(), batch._instance._entity_identity) != selected_entities.end())
                selected.push_back(batch);
        }
        if (selected.empty())
            return;
        auto output = std::make_shared<RDG::RGHandle>(color);
        graph.AddPass("TerrainSelectBuffer", {}, [selected, output, depth](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(*output, EResourceUsage::kWriteRTV);
            *output = builder.Write(*output);
            builder.Read(depth, EResourceUsage::kDSV);
            for (const auto &batch : selected)
                Impl::ReadBatch(builder, batch, false);
        }, [selected, output, depth](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->SetRenderTargetLoadAction(*output, ELoadStoreAction::kLoad);
            cmd->SetRenderTargetLoadAction(depth, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(*output, depth);
            Impl::Draw(cmd, selected, 4u);
            Impl::Draw(cmd, selected, 5u);
        });
        color = *output;
    }
}
