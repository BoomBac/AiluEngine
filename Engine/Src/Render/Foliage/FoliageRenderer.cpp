#include "pch.h"
#include "Render/Foliage/FoliageRenderer.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/Geometry.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/ShaderInterop.h"
#include "Render/ShadowSystem.h"
#include "Render/Texture.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <unordered_set>

namespace Ailu::Render
{
    namespace
    {
        enum EFoliageStage : u32
        {
            kShadowStage = 0u,
            kGeometryStage = 1u,
            kMotionStage = 2u,
            kWireframeStage = 3u
        };

        f32 DistanceSqPointToAABB(const Vector3f &p, const AABB &box)
        {
            const f32 dx = p.x < box._min.x ? box._min.x - p.x : (p.x > box._max.x ? p.x - box._max.x : 0.0f);
            const f32 dy = p.y < box._min.y ? box._min.y - p.y : (p.y > box._max.y ? p.y - box._max.y : 0.0f);
            const f32 dz = p.z < box._min.z ? box._min.z - p.z : (p.z > box._max.z ? p.z - box._max.z : 0.0f);
            return dx * dx + dy * dy + dz * dz;
        }

        Vector4f MakeFoliageWindOverride(const FoliageRenderInstance &instance)
        {
            // Global wind supplies direction, speed, gust and phase; the component only scales local bend response.
            return Vector4f(instance._wind_strength, 0.0f, 0.0f, 1.0f);
        }
    }

    class FoliageStagePass final : public RenderPass
    {
    public:
        FoliageStagePass(FoliageRenderer &owner, u32 stage, const char *name, u16 event)
            : RenderPass(name), _owner(owner), _stage(stage)
        {
            _event = static_cast<ERenderPassEvent>(event);
        }

        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
        {
            _owner.RecordStage(_stage, graph, data);
        }

    private:
        FoliageRenderer &_owner;
        u32 _stage;
    };

    struct FoliageRenderer::Impl
    {
        struct InstanceKey
        {
            ObjectId _scene_id = kInvalidObjectId;
            u64 _entity_id = 0u;
            bool operator==(const InstanceKey &) const = default;
        };

        struct InstanceKeyHasher
        {
            size_t operator()(const InstanceKey &key) const noexcept
            {
                return std::hash<u64>{}(static_cast<u64>(key._scene_id)) ^ (std::hash<u64>{}(key._entity_id) << 1u);
            }
        };

        struct MaterialKey
        {
            ObjectId _material_id = kInvalidObjectId;
            bool _point_shadow = false;
            bool operator==(const MaterialKey &) const = default;
        };

        struct MaterialKeyHasher
        {
            size_t operator()(const MaterialKey &key) const noexcept
            {
                return std::hash<u64>{}(static_cast<u64>(key._material_id)) ^ (key._point_shadow ? 0x9e3779b97f4a7c15ull : 0ull);
            }
        };

        struct BufferCacheEntry
        {
            u64 _revision = 0u;
            u64 _last_used_frame = 0u;
            u32 _capacity_elements = 0u;
            Ref<GPUBuffer> _instance_buffer;
        };

        struct MaterialCacheEntry
        {
            u32 _source_draw_version = 0u;
            const Shader *_source_shader = nullptr;
            u64 _last_used_frame = 0u;
            Ref<Material> _derived;
        };

        struct DrawBatch
        {
            Ref<Mesh> _mesh;
            Ref<Material> _material;
            Ref<GPUBuffer> _instance_buffer;
            u16 _submesh_index = 0u;
            u32 _instance_count = 0u;
            CBufferPerObjectData _per_obj_data{};
        };

        struct ShadowPacket
        {
            EShadowViewType _type = EShadowViewType::kDirectional;
            u16 _target_slice = 0u;
            u16 _shadow_map_index = 0u;
            Matrix4x4f _shadow_matrix{};
            Vector3f _light_world_position = Vector3f::kZero;
            f32 _camera_near = 0.01f;
            f32 _camera_far = 1.0f;
            Vector<DrawBatch> _batches;
        };

        struct ViewPacket
        {
            u64 _frame = 0u;
            FoliageViewStats _stats{};
            Vector<DrawBatch> _batches;
            Vector<ShadowPacket> _shadows;
        };

        std::array<Scope<FoliageStagePass>, 4> _passes;
        HashMap<InstanceKey, BufferCacheEntry, InstanceKeyHasher> _buffers;
        HashMap<MaterialKey, MaterialCacheEntry, MaterialKeyHasher> _materials;
        HashMap<u64, Ref<ViewPacket>> _views;
        u64 _current_frame = 0u;

        Ref<GPUBuffer> EnsureInstanceBuffer(const FoliageRenderInstance &instance, u64 frame)
        {
            if (!instance._payload || instance._payload->_instances.empty())
                return nullptr;
            const InstanceKey key{instance._scene_identity, instance._entity_identity};
            auto &entry = _buffers[key];
            entry._last_used_frame = frame;
            if (entry._instance_buffer && entry._revision == instance._payload->_revision)
                return entry._instance_buffer;

            const u32 element_count = static_cast<u32>(instance._payload->_instances.size());
            const u32 upload_bytes = element_count * static_cast<u32>(sizeof(FoliageInstanceData));
            // Reuse the existing GPU buffer when the new revision still fits its capacity. Only grow with a
            // 1.5x headroom factor so interactive brush edits do not recreate D3D12 resources every frame.
            if (entry._instance_buffer && element_count <= entry._capacity_elements)
            {
                entry._instance_buffer->SetData(reinterpret_cast<const u8 *>(instance._payload->_instances.data()), upload_bytes);
                entry._revision = instance._payload->_revision;
                return entry._instance_buffer;
            }
            const u32 grown_capacity = std::max(element_count, static_cast<u32>(std::ceil(static_cast<f32>(entry._capacity_elements) * 1.5f)));
            const u32 capacity = std::max(grown_capacity, 64u);
            BufferDesc desc{};
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = sizeof(FoliageInstanceData);
            desc._element_num = capacity;
            desc._size = capacity * static_cast<u32>(sizeof(FoliageInstanceData));
            desc._is_readable = false;
            desc._is_random_write = false;
            desc._is_create_srv = true;
            desc._is_create_uav = false;
            auto buffer = GPUBuffer::CreateSync(desc, "Foliage/Instances");
            if (!buffer)
                return nullptr;
            buffer->SetData(reinterpret_cast<const u8 *>(instance._payload->_instances.data()), upload_bytes);
            entry._instance_buffer = buffer;
            entry._capacity_elements = capacity;
            entry._revision = instance._payload->_revision;
            return buffer;
        }

        Ref<Material> GetOrCreateFoliageMaterial(Material *source, bool point_shadow, u64 frame)
        {
            if (source == nullptr || source->GetActiveShader() == nullptr)
                return nullptr;
            const MaterialKey key{source->ID(), point_shadow};
            auto &entry = _materials[key];
            entry._last_used_frame = frame;
            const u32 source_ver = source->DrawStateVersion();
            const Shader *source_shader = source->GetActiveShader();
            if (!entry._derived || entry._source_draw_version != source_ver || entry._source_shader != source_shader)
            {
                auto derived = source->CreateInstance();
                if (!derived)
                    return nullptr;
                derived->EnableKeyword("FOLIAGE_INSTANCED");
                if (point_shadow)
                    derived->EnableKeyword("CAST_POINT_SHADOW");
                entry._derived = std::move(derived);
                entry._source_draw_version = source_ver;
                entry._source_shader = source_shader;
            }
            return entry._derived;
        }

        static void ReadBatchResources(RDG::RenderGraphBuilder &builder, const DrawBatch &batch, bool read_material_textures,
                                       std::unordered_set<const GpuResource *> &seen)
        {
            if (batch._instance_buffer && seen.insert(batch._instance_buffer.get()).second)
                builder.Read(builder.Import(batch._instance_buffer.get()));
            if (read_material_textures && batch._material)
            {
                for (const auto &[id, texture] : batch._material->BoundTextures())
                {
                    if (texture && seen.insert(texture.get()).second)
                        builder.Read(builder.Import(texture.get()));
                }
            }
        }

        static void DrawBatches(CommandBuffer *cmd, const Vector<DrawBatch> &batches, i32 pass_kind)
        {
            for (const auto &batch : batches)
            {
                if (!batch._mesh || !batch._material || !batch._instance_buffer || batch._instance_count == 0u)
                    continue;
                Shader *shader = batch._material->GetActiveShader();
                if (shader == nullptr)
                    continue;
                i16 pass_index = -1;
                if (pass_kind == 0)
                    pass_index = 0;
                else if (pass_kind == 1)
                    pass_index = shader->ShadowCasterPassIndex();
                else if (pass_kind == 2)
                    pass_index = shader->MotionVectorPassIndex();
                else if (pass_kind == 3)
                    pass_index = shader->FindPass("FoliageWireframe");
                if (pass_index < 0 || static_cast<u16>(pass_index) >= shader->PassCount())
                    continue;
                cmd->SetGlobalBuffer("_FoliageInstances", batch._instance_buffer.get());
                cmd->DrawMesh(batch._mesh.get(), batch._material.get(), batch._per_obj_data,
                              batch._submesh_index, static_cast<u16>(pass_index), batch._instance_count);
            }
        }
    };

    FoliageRenderer::FoliageRenderer() : RenderFeature("Foliage"), _impl(MakeScope<Impl>())
    {
        _impl->_passes[kShadowStage] = MakeScope<FoliageStagePass>(*this, kShadowStage, "FoliageShadows", 82u);
        _impl->_passes[kGeometryStage] = MakeScope<FoliageStagePass>(*this, kGeometryStage, "FoliageGBuffer", 182u);
        _impl->_passes[kMotionStage] = MakeScope<FoliageStagePass>(*this, kMotionStage, "FoliageMotion", 452u);
        _impl->_passes[kWireframeStage] = MakeScope<FoliageStagePass>(*this, kWireframeStage, "FoliageWireframe", 602u);
    }

    FoliageRenderer::~FoliageRenderer() = default;

    bool FoliageRenderer::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._is_lit && !view_config._is_debug_voxel && view_config._path != ERenderPath::kPathTracing;
    }

    void FoliageRenderer::PrepareResources(const SceneRenderData &scene, u64 frame_index)
    {
        _impl->_current_frame = frame_index;
        if (scene._foliages != nullptr)
        {
            for (const auto &instance : *scene._foliages)
            {
                _impl->EnsureInstanceBuffer(instance, frame_index);
                for (const auto &layer : instance._layers)
                {
                    if (layer._material)
                        _impl->GetOrCreateFoliageMaterial(layer._material.get(), false, frame_index);
                }
            }
        }
        for (auto it = _impl->_buffers.begin(); it != _impl->_buffers.end();)
        {
            if (frame_index > it->second._last_used_frame + 120u)
                it = _impl->_buffers.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_materials.begin(); it != _impl->_materials.end();)
        {
            if (frame_index > it->second._last_used_frame + 120u)
                it = _impl->_materials.erase(it);
            else
                ++it;
        }
        for (auto it = _impl->_views.begin(); it != _impl->_views.end();)
        {
            if (frame_index > it->second->_frame + 3u)
                it = _impl->_views.erase(it);
            else
                ++it;
        }
    }

    void FoliageRenderer::PrepareView(RenderPassContext &data)
    {
        data._view._foliage_renderer = this;
        auto packet = MakeRef<Impl::ViewPacket>();
        packet->_frame = data._frame._frame_index;
        _impl->_views[data._view._view_id] = packet;

        if (!data._scene_data._foliages || !data._view._camera || !IsActive() || !SupportsView(data._view._config))
            return;

        const Camera *camera = data._view._camera;
        const Vector3f cam_pos = camera->Position();
        const ViewFrustum &cam_frustum = camera->GetViewFrustum();
        const u32 cam_layer_mask = camera->_layer_mask;
        const bool skip_frustum = camera->IsCustomVP();
        const u32 shadow_layer_mask = g_engine_config.ShadowCaster;

        for (const auto &instance : *data._scene_data._foliages)
        {
            if (!instance._visible || !instance._payload || (instance._layer_mask & cam_layer_mask) == 0u)
                continue;
            const auto buf_it = _impl->_buffers.find({instance._scene_identity, instance._entity_identity});
            if (buf_it == _impl->_buffers.end() || !buf_it->second._instance_buffer)
                continue;
            const Ref<GPUBuffer> &inst_buf = buf_it->second._instance_buffer;
            const Vector4f wind_override = MakeFoliageWindOverride(instance);
            const auto &chunks = instance._payload->_chunks;
            packet->_stats._total_chunks += static_cast<u32>(chunks.size());

            for (const auto &chunk : chunks)
            {
                if (chunk._layer_index >= instance._layers.size() || chunk._instance_count == 0u)
                    continue;
                const auto &layer = instance._layers[chunk._layer_index];
                if (!layer._mesh || !layer._material || layer._submesh_index >= layer._mesh->SubmeshCount())
                    continue;
                const u32 effective_count = std::clamp(
                    static_cast<u32>(std::round(static_cast<f32>(chunk._instance_count) * instance._density_scale)),
                    0u, chunk._instance_count);
                if (effective_count == 0u)
                    continue;

                const AABB world_bounds = chunk._local_bounds * instance._world_matrix;
                if (layer._cull_distance > 0.0f &&
                    DistanceSqPointToAABB(cam_pos, world_bounds) > layer._cull_distance * layer._cull_distance)
                    continue;
                if (!skip_frustum && !ViewFrustum::Conatin(cam_frustum, world_bounds))
                    continue;

                auto derived_mat = _impl->GetOrCreateFoliageMaterial(layer._material.get(), false, packet->_frame);
                if (!derived_mat)
                    continue;

                Impl::DrawBatch batch{};
                batch._mesh = layer._mesh;
                batch._material = std::move(derived_mat);
                batch._instance_buffer = inst_buf;
                batch._submesh_index = layer._submesh_index;
                batch._instance_count = effective_count;
                batch._per_obj_data._MatrixWorld = instance._world_matrix;
                batch._per_obj_data._MatrixInvWorld = MatrixInverse(instance._world_matrix);
                batch._per_obj_data._MatrixWorld_Pre = instance._prev_world_matrix;
                batch._per_obj_data._ObjectID = chunk._instance_offset;
                batch._per_obj_data._SubmeshID = layer._submesh_index;
                batch._per_obj_data._FoliageWindOverride = wind_override;
                batch._per_obj_data._MotionVectorParam = Vector4f(
                    0.0f, 0.0f, layer._cull_distance, layer._fade_range);
                packet->_batches.push_back(std::move(batch));
                ++packet->_stats._visible_chunks;
                packet->_stats._visible_instances += effective_count;
            }
        }

        if (!data._view._render_shadow_maps || !data._view._shadow_set)
            return;

        for (const auto &shadow_view : data._view._shadow_set->_views)
        {
            Impl::ShadowPacket shadow_packet{};
            shadow_packet._type = shadow_view._type;
            shadow_packet._target_slice = shadow_view._target_slice;
            shadow_packet._shadow_map_index = shadow_view._shadow_map_index;
            shadow_packet._shadow_matrix = shadow_view._shadow_matrix;
            shadow_packet._light_world_position = shadow_view._light_world_position;
            shadow_packet._camera_near = shadow_view._camera_near;
            shadow_packet._camera_far = shadow_view._camera_far;

            const ViewFrustum &shadow_frustum = shadow_view._camera.GetViewFrustum();
            const bool is_point = shadow_view._type == EShadowViewType::kPoint;

            for (const auto &instance : *data._scene_data._foliages)
            {
                if (!instance._visible || !instance._cast_shadow || !instance._payload ||
                    (instance._layer_mask & shadow_layer_mask) == 0u)
                    continue;
                const auto buf_it = _impl->_buffers.find({instance._scene_identity, instance._entity_identity});
                if (buf_it == _impl->_buffers.end() || !buf_it->second._instance_buffer)
                    continue;
                const Ref<GPUBuffer> &inst_buf = buf_it->second._instance_buffer;
                const Vector4f wind_override = MakeFoliageWindOverride(instance);

                for (const auto &chunk : instance._payload->_chunks)
                {
                    if (chunk._layer_index >= instance._layers.size() || chunk._instance_count == 0u)
                        continue;
                    const auto &layer = instance._layers[chunk._layer_index];
                    if (!layer._cast_shadow || !layer._mesh || !layer._material ||
                        layer._submesh_index >= layer._mesh->SubmeshCount())
                        continue;
                    const u32 effective_count = std::clamp(
                        static_cast<u32>(std::round(static_cast<f32>(chunk._instance_count) * instance._density_scale)),
                        0u, chunk._instance_count);
                    if (effective_count == 0u)
                        continue;

                    const AABB world_bounds = chunk._local_bounds * instance._world_matrix;
                    if (layer._shadow_cull_distance > 0.0f &&
                        DistanceSqPointToAABB(cam_pos, world_bounds) > layer._shadow_cull_distance * layer._shadow_cull_distance)
                        continue;
                    if (!ViewFrustum::Conatin(shadow_frustum, world_bounds))
                        continue;

                    auto derived_mat = _impl->GetOrCreateFoliageMaterial(layer._material.get(), is_point, packet->_frame);
                    if (!derived_mat)
                        continue;

                    Impl::DrawBatch batch{};
                    batch._mesh = layer._mesh;
                    batch._material = std::move(derived_mat);
                    batch._instance_buffer = inst_buf;
                    batch._submesh_index = layer._submesh_index;
                    batch._instance_count = effective_count;
                    batch._per_obj_data._MatrixWorld = instance._world_matrix;
                    batch._per_obj_data._MatrixInvWorld = MatrixInverse(instance._world_matrix);
                    batch._per_obj_data._MatrixWorld_Pre = instance._prev_world_matrix;
                    batch._per_obj_data._ObjectID = chunk._instance_offset;
                    batch._per_obj_data._SubmeshID = layer._submesh_index;
                    batch._per_obj_data._FoliageWindOverride = wind_override;
                    // Shadow pass disables camera-based distance fade (already chunk-culled by shadow_cull_distance).
                    batch._per_obj_data._MotionVectorParam = Vector4f(0.0f, 0.0f, 0.0f, 0.0f);
                    shadow_packet._batches.push_back(std::move(batch));
                    ++packet->_stats._shadow_chunks;
                    packet->_stats._shadow_instances += effective_count;
                }
            }
            if (!shadow_packet._batches.empty())
                packet->_shadows.push_back(std::move(shadow_packet));
        }
    }

    void FoliageRenderer::AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &config)
    {
        renderer.EnqueuePass(_impl->_passes[kShadowStage].get());
        renderer.EnqueuePass(_impl->_passes[kGeometryStage].get());
        if (config._purpose == ERenderPurpose::kCamera)
            renderer.EnqueuePass(_impl->_passes[kMotionStage].get());
        if (config._is_wireframe)
            renderer.EnqueuePass(_impl->_passes[kWireframeStage].get());
    }

    FoliageViewStats FoliageRenderer::GetViewStats(u64 view_id) const
    {
        const auto found = _impl->_views.find(view_id);
        return found != _impl->_views.end() ? found->second->_stats : FoliageViewStats{};
    }

    void FoliageRenderer::RecordStage(u32 stage, RDG::RenderGraph &graph, RenderPassContext &data)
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
                const auto original = shadow._type == EShadowViewType::kDirectional
                    ? data._rg_handles._main_light_shadow_map
                    : (shadow._type == EShadowViewType::kPoint ? data._rg_handles._point_light_shadow_maps
                                                               : data._rg_handles._addi_shadow_maps);
                auto target = std::make_shared<RDG::RGHandle>(original);
                graph.AddPass("FoliageShadows", {}, [shadow, target](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(*target, EResourceUsage::kDSV);
                    *target = builder.Write(*target, EResourceUsage::kDSV);
                    std::unordered_set<const GpuResource *> seen;
                    for (const auto &batch : shadow._batches)
                        Impl::ReadBatchResources(builder, batch, true, seen);
                }, [shadow, target](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &ctx)
                {
                    auto *texture = pass_graph.Resolve<RenderTexture>(*target);
                    if (texture == nullptr)
                        return;
                    const bool is_point = shadow._type == EShadowViewType::kPoint;
                    const u16 slice = is_point
                        ? texture->CalculateViewIndex(Texture::ETextureViewType::kDSV,
                                                      static_cast<ECubemapFace>(shadow._target_slice + 1u),
                                                      0u, shadow._shadow_map_index)
                        : texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, shadow._target_slice);
                    cmd->SetRenderTargetLoadAction(texture, ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(nullptr, texture, 0u, slice);

                    CBufferPerCameraData camera_data{};
                    camera_data._MatrixVP = shadow._shadow_matrix;
                    camera_data._CameraPos = Vector4f(shadow._light_world_position, 0.0f);
                    camera_data._ZBufferParams.z = shadow._type == EShadowViewType::kDirectional ? 1.0f : 0.0f;
                    if (is_point)
                        camera_data._ZBufferParams = Vector4f(shadow._camera_near, shadow._camera_far, 0.0f, 0.0f);
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(CBufferPerCameraData));

                    Impl::DrawBatches(cmd, shadow._batches, 1);

                    if (ctx._view._p_per_camera_cbuf != nullptr)
                        cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, ctx._view._p_per_camera_cbuf);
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
            graph.AddPass("FoliageGBuffer", {}, [packet, &data](RDG::RenderGraphBuilder &builder)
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
                if (data._rg_handles._environment_sh.IsValid())
                    builder.Read(data._rg_handles._environment_sh);
                std::unordered_set<const GpuResource *> seen;
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatchResources(builder, batch, true, seen);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                auto targets = ctx._rg_handles._gbuffers;
                targets.push_back(ctx._rg_handles._surface_primitive);
                for (const auto target : targets)
                    cmd->SetRenderTargetLoadAction(target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargets(targets, ctx._rg_handles._depth_target);
                Impl::DrawBatches(cmd, packet->_batches, 0);
            });
        }
        else if (stage == kMotionStage)
        {
            graph.AddPass("FoliageMotion", {}, [packet, &data](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data._rg_handles._motion_vector_tex, EResourceUsage::kWriteRTV);
                data._rg_handles._motion_vector_tex = builder.Write(data._rg_handles._motion_vector_tex);
                builder.Read(data._rg_handles._depth_target, EResourceUsage::kDSV);
                std::unordered_set<const GpuResource *> seen;
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatchResources(builder, batch, true, seen);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._motion_vector_tex, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(ctx._rg_handles._motion_vector_tex, ctx._rg_handles._depth_target);
                Impl::DrawBatches(cmd, packet->_batches, 2);
            });
        }
        else if (stage == kWireframeStage)
        {
            graph.AddPass("FoliageWireframe", {}, [packet, &data](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                data.FinalColorHandle() = builder.Write(data.FinalColorHandle());
                builder.Read(data.FinalDepthHandle(), EResourceUsage::kDSV);
                std::unordered_set<const GpuResource *> seen;
                for (const auto &batch : packet->_batches)
                    Impl::ReadBatchResources(builder, batch, false, seen);
            }, [packet](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &ctx)
            {
                cmd->SetRenderTargetLoadAction(ctx.FinalColorHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(ctx.FinalDepthHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(ctx.FinalColorHandle(), ctx.FinalDepthHandle());
                Impl::DrawBatches(cmd, packet->_batches, 3);
            });
        }
    }
}
