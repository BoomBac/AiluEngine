#include "Render/Vfx/VfxRenderPass.h"

#include "Framework/Common/ResourceMgr.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Features/RenderFeature.h"
#include "Render/Material.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Texture.h"
#include "Scene/Scene.h"
#include "Vfx/VfxSystem.h"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <unordered_set>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMaxViewParticles = 1'000'000u;
        constexpr StringView kAlphaPass = "vfx_alpha";
        constexpr StringView kAdditivePass = "vfx_additive";
        constexpr StringView kPremultipliedPass = "vfx_premul";
        constexpr StringView kInstanceResource = "g_vfx_instances";
        constexpr StringView kColorTexture = "_MainTex";
        constexpr StringView kDepthTexture = "_VfxSceneDepth";
        constexpr StringView kBaseInstance = "_VfxBaseInstance";
        constexpr StringView kRendererType = "_VfxRendererType";
        constexpr StringView kColumns = "_VfxColumns";
        constexpr StringView kRows = "_VfxRows";
        constexpr StringView kSoftDistance = "_VfxSoftDistance";
        constexpr StringView kBlendMode = "_VfxBlendMode";

        struct VfxDrawBatch
        {
            Ref<Material> _material;
            Material::AssetSnapshot _material_assets;
            Ref<const Texture> _texture;
            u32 _base_instance = 0u;
            u32 _instance_count = 0u;
            u16 _pass_index = 0u;
            u32 _renderer_type = 0u;
            u32 _columns = 1u;
            u32 _rows = 1u;
            u32 _blend_mode = 0u;
            f32 _soft_distance = 0.0f;
        };

        bool IsFinite(const Vector3f &value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }

        bool IsTextureReady(const Texture *texture)
        {
            // The legacy query refreshes backend fence readiness without changing immutable texture content.
            return texture != nullptr && const_cast<Texture *>(texture)->IsReady();
        }

        bool ContainsResource(const ShaderReflectionResourceMap &resources, StringView name, EBindResDescType type)
        {
            const auto found = resources.find(String(name));
            return found != resources.end() && (found->second._res_type & type) != 0;
        }

        bool HasVfxMaterialContract(const Material &material, u16 pass_index, EVfxBlendMode blend_mode)
        {
            Shader *shader = material.GetActiveShader();
            if (shader == nullptr || pass_index >= static_cast<u16>(std::max<i16>(shader->PassCount(), 0))) return false;
            const DepthStencilState &depth_state = shader->PipelineDepthStencilState(pass_index);
            const RasterizerState &raster_state = shader->PipelineRasterizerState(pass_index);
            const BlendState &blend_state = shader->PipelineBlendState(pass_index);
            if (depth_state._b_depth_write || depth_state._depth_test_func == ECompareFunc::kAlways || depth_state._depth_test_func == ECompareFunc::kNever ||
                raster_state._cull_mode != ECullMode::kNone || !blend_state._b_enable || blend_state._color_mask != EColorMask::k_RGBA ||
                blend_state._color_op != EBlendOp::kAdd || blend_state._alpha_op != EBlendOp::kAdd)
                return false;
            const EBlendFactor expected_src_color = blend_mode == EVfxBlendMode::kPremultiplied ? EBlendFactor::kOne : EBlendFactor::kSrcAlpha;
            const EBlendFactor expected_dst_color = blend_mode == EVfxBlendMode::kAdditive ? EBlendFactor::kOne : EBlendFactor::kOneMinusSrcAlpha;
            const EBlendFactor expected_dst_alpha = blend_mode == EVfxBlendMode::kAdditive ? EBlendFactor::kOne : EBlendFactor::kOneMinusSrcAlpha;
            if (blend_state._src_color != expected_src_color || blend_state._dst_color != expected_dst_color || blend_state._src_alpha != EBlendFactor::kOne ||
                blend_state._dst_alpha != expected_dst_alpha)
                return false;
            const ShaderVariantHash variant_hash = material.ActiveVariantHash(pass_index);
            const auto &resources = shader->GetBindResInfo(pass_index, variant_hash);
            if (!ContainsResource(resources, kInstanceResource, kBuffer) || !ContainsResource(resources, kColorTexture, kTexture2D) ||
                !ContainsResource(resources, kDepthTexture, kTexture2D))
                return false;
            const StringView uint_fields[] = {kBaseInstance, kRendererType, kColumns, kRows, kBlendMode};
            for (const StringView field: uint_fields)
                if (!ContainsResource(resources, field, kCBufferUInt)) return false;
            return ContainsResource(resources, kSoftDistance, kCBufferFloat);
        }

        i16 FindVfxPass(const Shader &shader, EVfxBlendMode blend_mode)
        {
            StringView required_name = kAlphaPass;
            switch (blend_mode)
            {
                case EVfxBlendMode::kAlpha:
                    required_name = kAlphaPass;
                    break;
                case EVfxBlendMode::kAdditive:
                    required_name = kAdditivePass;
                    break;
                case EVfxBlendMode::kPremultiplied:
                    required_name = kPremultipliedPass;
                    break;
                default:
                    return -1;
            }
            for (i16 pass_index = 0; pass_index < shader.PassCount(); ++pass_index)
                if (shader.GetPassInfo(static_cast<u16>(pass_index))._name == required_name) return pass_index;
            return -1;
        }

        Ref<const Texture> DefaultWhiteSnapshot()
        {
            Texture *texture = Texture::s_p_default_white;
            if (texture == nullptr) return nullptr;
            return std::dynamic_pointer_cast<const Texture>(texture->SharedFromThis());
        }

        f32 ViewDepth(const Camera &camera, const Vector3f &position) { return Math::TransformCoord(camera.GetView(), position).z; }


        AABB ConservativeBounds(const VfxCpuEmitterPacket &emitter)
        {
            AABB bounds = emitter._bounds;
            if (bounds._min.x > bounds._max.x || bounds._min.y > bounds._max.y || bounds._min.z > bounds._max.z || !IsFinite(bounds._min) ||
                !IsFinite(bounds._max))
            {
                bool has_point = false;
                for (const VfxRenderParticle &particle: emitter._particles)
                {
                    if (!IsFinite(particle._position)) continue;
                    if (!has_point)
                    {
                        bounds = AABB(particle._position, particle._position);
                        has_point = true;
                    }
                    else { AABB::Encapsulate(bounds, particle._position); }
                }
                if (!has_point) return AABB::Infinity();
            }
            f32 padding = 0.0f;
            for (const VfxRenderParticle &particle: emitter._particles)
            {
                if (!std::isfinite(particle._size.x) || !std::isfinite(particle._size.y)) continue;
                const f32 half_diagonal = 0.5f * std::hypot(particle._size.x, particle._size.y);
                padding = std::max(padding, half_diagonal);
            }
            if (std::any_of(emitter._renderers.begin(), emitter._renderers.end(),
                            [](const VfxRendererDesc &renderer) { return renderer._type == EVfxRendererType::kStretchedBillboard; }))
                padding += kVfxMaxStretchExtension;
            bounds._min -= Vector3f(padding);
            bounds._max += Vector3f(padding);
            return bounds;
        }

        Vector<VfxGpuInstance> BuildInstanceData(const VfxCpuEmitterPacket &emitter, const VfxRendererDesc &renderer, const Camera &camera,
                                                 VfxRenderDiagnostics &diagnostics)
        {
            Vector<const VfxRenderParticle *> particles;
            particles.reserve(emitter._particles.size());
            for (const VfxRenderParticle &particle: emitter._particles)
            {
                if (!IsFinite(particle._position) || !IsFinite(particle._velocity) || !std::isfinite(particle._rotation) ||
                    !std::isfinite(particle._normalized_age) || !std::isfinite(particle._size.x) || !std::isfinite(particle._size.y) ||
                    !std::isfinite(particle._color.x) || !std::isfinite(particle._color.y) || !std::isfinite(particle._color.z) ||
                    !std::isfinite(particle._color.w))
                {
                    ++diagnostics._invalid_particles;
                    continue;
                }
                particles.push_back(&particle);
            }

            if (renderer._sort != EVfxSortMode::kNone)
            {
                const bool back_to_front = renderer._sort == EVfxSortMode::kBackToFront;
                std::stable_sort(particles.begin(), particles.end(),
                                 [&](const VfxRenderParticle *lhs, const VfxRenderParticle *rhs)
                                 {
                                     const f32 lhs_depth = ViewDepth(camera, lhs->_position);
                                     const f32 rhs_depth = ViewDepth(camera, rhs->_position);
                                     if (lhs_depth != rhs_depth) return back_to_front ? lhs_depth > rhs_depth : lhs_depth < rhs_depth;
                                     return lhs->_stable_id < rhs->_stable_id;
                                 });
            }

            Vector<VfxGpuInstance> instances;
            instances.reserve(particles.size());
            for (const VfxRenderParticle *particle: particles)
            {
                VfxGpuInstance instance;
                instance._position_rotation = Vector4f(particle->_position, particle->_rotation);
                instance._velocity_age = Vector4f(particle->_velocity, particle->_normalized_age);
                instance._size_stretch = Vector4f(particle->_size.x, particle->_size.y, kVfxStretchSeconds, kVfxMaxStretchExtension);
                instance._color = particle->_color;
                instances.emplace_back(instance);
            }
            return instances;
        }
    }// namespace

    VfxRenderPass::VfxRenderPass() : RenderPass("VfxRenderPass")
    {
        _event = static_cast<ERenderPassEvent>(kVfxPassOrder);
        AssetRef<Shader> shader_ref = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/vfx_particle.alasset");
        _default_shader = shader_ref.Get();
        if (_default_shader != nullptr && _default_shader->Compile())
        {
            _default_material = MakeRef<Material>(_default_shader.get(), "VfxDefaultMaterial");
            _default_material->SetTexture(String(kColorTexture), Texture::s_p_default_white);
        }
    }

    void VfxRenderPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data)
    {
        Ref<const ECS::VfxRenderSnapshotList> snapshots;
        if (data._scene_data._scene != nullptr)
            for (const auto &system: data._scene_data._scene->GetRegister().SystemView())
                if (system != nullptr && system->GetSystemTypeId() == ECS::VfxSystem::StaticSystemTypeId())
                {
                    snapshots = static_cast<const ECS::VfxSystem *>(system.get())->RenderSnapshots();
                    break;
                }
        Record(graph, data, snapshots != nullptr ? *snapshots : Vector<Ref<const VfxCpuRenderSnapshot>>{});
    }

    void VfxRenderPass::Record(RDG::RenderGraph &graph, RenderPassContext &data, const Vector<Ref<const VfxCpuRenderSnapshot>> &snapshots)
    {
        VfxRenderDiagnostics diagnostics;
        diagnostics._view_id = data._view._view_id;
        const Camera *camera = data._view._camera;
        if (camera == nullptr || snapshots.empty() || !data._rg_handles._color_target.IsValid() || !data._rg_handles._depth_target.IsValid())
        {
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }

        Ref<Material> default_material;
        {
            std::lock_guard lock(_resource_mutex);
            if (_default_shader != nullptr && _default_material == nullptr && _default_shader->Compile())
            {
                _default_material = MakeRef<Material>(_default_shader.get(), "VfxDefaultMaterial");
                _default_material->SetTexture(String(kColorTexture), Texture::s_p_default_white);
            }
            default_material = _default_material;
        }
        if (default_material == nullptr)
        {
            ++diagnostics._pending_materials;
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }
        const Ref<const Texture> white_snapshot = DefaultWhiteSnapshot();
        if (white_snapshot == nullptr)
        {
            ++diagnostics._missing_resources;
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }

        Vector<const VfxCpuEmitterPacket *> visible_emitters;
        for (const Ref<const VfxCpuRenderSnapshot> &snapshot: snapshots)
        {
            if (snapshot == nullptr)
            {
                ++diagnostics._missing_resources;
                continue;
            }
            diagnostics._invalid_particles += snapshot->_invalid_particles;
            for (const VfxCpuEmitterPacket &emitter: snapshot->_emitters)
            {
                if (emitter._particles.empty() || emitter._renderers.empty()) continue;
                if (!camera->IsInFrustum(ConservativeBounds(emitter)))
                {
                    ++diagnostics._culled_emitters;
                    continue;
                }
                visible_emitters.push_back(&emitter);
            }
        }
        if (visible_emitters.empty())
        {
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }
        struct EmitterDepth
        {
            const VfxCpuEmitterPacket *_emitter = nullptr;
            f32 _depth = 0.0f;
        };
        Vector<EmitterDepth> ordered_emitters;
        ordered_emitters.reserve(visible_emitters.size());
        for (const VfxCpuEmitterPacket *emitter: visible_emitters)
            ordered_emitters.emplace_back(EmitterDepth{emitter, ViewDepth(*camera, ConservativeBounds(*emitter).Center())});
        std::stable_sort(ordered_emitters.begin(), ordered_emitters.end(),
                         [](const EmitterDepth &lhs, const EmitterDepth &rhs)
                         {
                             if (lhs._depth != rhs._depth) return lhs._depth > rhs._depth;
                             if (lhs._emitter->_entity_identity != rhs._emitter->_entity_identity)
                                 return lhs._emitter->_entity_identity < rhs._emitter->_entity_identity;
                             return lhs._emitter->_emitter_id < rhs._emitter->_emitter_id;
                         });

        Vector<VfxGpuInstance> gpu_instances;
        Vector<VfxDrawBatch> batches;
        gpu_instances.reserve(4096u);
        batches.reserve(visible_emitters.size());
        for (const EmitterDepth &ordered: ordered_emitters)
        {
            const VfxCpuEmitterPacket *emitter = ordered._emitter;
            diagnostics._particles += emitter->_particles.size();
            for (size_t renderer_index = 0u; renderer_index < emitter->_renderers.size(); ++renderer_index)
            {
                const VfxRendererDesc &renderer = emitter->_renderers[renderer_index];
                if (renderer._type > EVfxRendererType::kFlipbook || renderer._blend > EVfxBlendMode::kPremultiplied ||
                    renderer._sort > EVfxSortMode::kFrontToBack)
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                Ref<const Material> source_material;
                if (renderer._material_guid.IsEmpty()) source_material = default_material;
                else if (renderer_index < emitter->_material_snapshots.size())
                    source_material = emitter->_material_snapshots[renderer_index];
                if (source_material == nullptr)
                {
                    ++diagnostics._missing_resources;
                    continue;
                }

                Shader *shader = source_material->GetActiveShader();
                if (shader == nullptr)
                {
                    ++diagnostics._pending_materials;
                    continue;
                }
                const i16 pass_index = FindVfxPass(*shader, renderer._blend);
                if (pass_index < 0)
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                Ref<Material> material = std::const_pointer_cast<Material>(source_material)->CreateInstance();
                shader = material->GetActiveShader();
                if (shader == nullptr || !material->IsReadyForDraw(static_cast<u16>(pass_index)))
                {
                    ++diagnostics._pending_materials;
                    continue;
                }
                if (!HasVfxMaterialContract(*material, static_cast<u16>(pass_index), renderer._blend))
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                const ShaderPropertyId instance_property = Shader::PropertyID(String(kInstanceResource));
                if (std::any_of(material->BoundBuffers().begin(), material->BoundBuffers().end(),
                                [instance_property](const auto &binding) { return binding.first != instance_property; }))
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                const ShaderPropertyId color_property = Shader::PropertyID(String(kColorTexture));
                const ShaderPropertyId depth_property = Shader::PropertyID(String(kDepthTexture));
                const Material::AssetSnapshot initial_assets = material->CaptureAssetSnapshots();
                bool has_unretained_texture = false;
                for (const auto &[property_id, texture]: material->BoundTextures())
                {
                    (void) texture;
                    if (property_id != color_property && property_id != depth_property && !initial_assets._textures.contains(property_id))
                    {
                        has_unretained_texture = true;
                        break;
                    }
                }
                if (has_unretained_texture)
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }

                Ref<const Texture> texture_snapshot = white_snapshot;
                if (!renderer._texture_guid.IsEmpty())
                {
                    if (renderer_index < emitter->_texture_snapshots.size()) texture_snapshot = emitter->_texture_snapshots[renderer_index];
                    else
                        texture_snapshot.reset();
                    if (texture_snapshot == nullptr)
                    {
                        ++diagnostics._missing_resources;
                        continue;
                    }
                    material->SetTexture(String(kColorTexture), const_cast<Texture *>(texture_snapshot.get()));
                }
                else
                {
                    const auto authored_texture = material->TextureGuids().find(String(kColorTexture));
                    if (authored_texture == material->TextureGuids().end() || authored_texture->second.IsEmpty())
                    {
                        const auto existing_texture = material->BoundTextures().find(color_property);
                        if (existing_texture != material->BoundTextures().end() && existing_texture->second != nullptr)
                        {
                            texture_snapshot = std::dynamic_pointer_cast<const Texture>(existing_texture->second->SharedFromThis());
                            if (texture_snapshot == nullptr)
                            {
                                ++diagnostics._missing_resources;
                                continue;
                            }
                        }
                        else { material->SetTexture(String(kColorTexture), Texture::s_p_default_white); }
                    }
                    else
                    {
                        const Material::AssetSnapshot authored_assets = material->CaptureAssetSnapshots();
                        const auto authored_snapshot = authored_assets._textures.find(color_property);
                        if (authored_snapshot == authored_assets._textures.end())
                        {
                            ++diagnostics._missing_resources;
                            continue;
                        }
                        texture_snapshot = authored_snapshot->second;
                    }
                }
                const Material::AssetSnapshot ready_assets = material->CaptureAssetSnapshots();
                if (!IsTextureReady(texture_snapshot.get()) || std::any_of(ready_assets._textures.begin(), ready_assets._textures.end(),
                                                                           [](const auto &binding) { return !IsTextureReady(binding.second.get()); }))
                {
                    ++diagnostics._pending_materials;
                    continue;
                }
                const Vector<VfxGpuInstance> batch_instances = BuildInstanceData(*emitter, renderer, *camera, diagnostics);
                if (batch_instances.empty()) continue;
                if (gpu_instances.size() + batch_instances.size() > kMaxViewParticles)
                {
                    diagnostics._budget_dropped_particles += batch_instances.size();
                    continue;
                }
                VfxDrawBatch batch;
                batch._material = std::move(material);
                batch._material_assets = batch._material->CaptureAssetSnapshots();
                batch._texture = std::move(texture_snapshot);
                batch._base_instance = static_cast<u32>(gpu_instances.size());
                batch._instance_count = static_cast<u32>(batch_instances.size());
                batch._pass_index = static_cast<u16>(pass_index);
                batch._renderer_type = static_cast<u32>(renderer._type);
                batch._columns = renderer._flipbook_columns;
                batch._rows = renderer._flipbook_rows;
                batch._blend_mode = static_cast<u32>(renderer._blend);
                batch._soft_distance = renderer._soft_particle_distance;
                gpu_instances.insert(gpu_instances.end(), batch_instances.begin(), batch_instances.end());
                diagnostics._draws++;
                batches.emplace_back(std::move(batch));
            }
        }
        if (gpu_instances.empty() || batches.empty())
        {
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }

        BufferDesc buffer_desc;
        buffer_desc._element_num = static_cast<u32>(gpu_instances.size());
        buffer_desc._element_size = sizeof(VfxGpuInstance);
        const u64 buffer_bytes = static_cast<u64>(buffer_desc._element_num) * buffer_desc._element_size;
        if (buffer_bytes > UINT32_MAX)
        {
            ++diagnostics._invalid_materials;
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }
        buffer_desc._size = static_cast<u32>(buffer_bytes);
        buffer_desc._target = kStructured;
        buffer_desc._is_readable = false;
        buffer_desc._is_random_write = false;
        buffer_desc._is_create_srv = true;
        buffer_desc._is_create_uav = false;
        Ref<GPUBuffer> instance_buffer;
        try
        {
            instance_buffer = GPUBuffer::CreateSync(buffer_desc, "VfxViewInstanceBuffer");
            if (instance_buffer == nullptr || !instance_buffer->IsReady())
            {
                ++diagnostics._pending_materials;
                std::lock_guard lock(_diagnostics_mutex);
                _diagnostics = diagnostics;
                return;
            }
            instance_buffer->SetData(gpu_instances);
        }
        catch (const std::exception &)
        {
            ++diagnostics._missing_resources;
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }

        RDG::RGHandle color_input = data._rg_handles._color_target;
        const RDG::RGHandle depth_handle = data._rg_handles._depth_target;
        const RDG::RGHandle soft_depth_handle = data._rg_handles._depth_tex;
        const bool has_soft_depth = soft_depth_handle.IsValid();
        const bool uses_soft_depth = std::any_of(batches.begin(), batches.end(), [](const VfxDrawBatch &batch) { return batch._soft_distance > 1.0e-5f; });
        diagnostics._soft_depth_unavailable = uses_soft_depth && !has_soft_depth ? 1u : 0u;
        diagnostics._upload_bytes = buffer_bytes;
        const RDG::RGHandle instance_handle = graph.Import(instance_buffer.get());
        const Ref<GPUBuffer> retained_instance_buffer = instance_buffer;
        const Ref<Texture> retained_white = std::const_pointer_cast<Texture>(white_snapshot);
        Vector<Ref<const Texture>> retained_textures;
        std::unordered_set<const Texture *> seen_textures;
        const auto retain_texture = [&](const Ref<const Texture> &texture)
        {
            if (texture != nullptr && seen_textures.insert(texture.get()).second) retained_textures.push_back(texture);
        };
        retain_texture(white_snapshot);// The disabled soft-depth binding also uses this SRV.
        for (const VfxDrawBatch &batch: batches)
        {
            retain_texture(batch._texture);
            for (const auto &[property_id, texture]: batch._material_assets._textures)
            {
                (void) property_id;
                retain_texture(texture);
            }
        }
        const RDG::RGHandle pre_exposure_handle = data._rg_handles._pre_exposure_ev;
        const Ref<RDG::RGHandle> output_color = MakeRef<RDG::RGHandle>();
        graph.AddPass(
                "VfxRenderPass", RDG::PassDesc(),
                [&data, color_input, instance_handle, depth_handle, soft_depth_handle, has_soft_depth, uses_soft_depth, pre_exposure_handle, retained_textures,
                 output_color](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(color_input, EResourceUsage::kWriteRTV);
                    builder.Read(depth_handle, EResourceUsage::kDSV);
                    (void) builder.Read(instance_handle);
                    for (const Ref<const Texture> &texture: retained_textures) (void) builder.Read(builder.Import(const_cast<Texture *>(texture.get())));
                    if (uses_soft_depth && has_soft_depth) builder.Read(soft_depth_handle);
                    if (pre_exposure_handle.IsValid()) builder.Read(pre_exposure_handle);
                    *output_color = builder.Write(color_input);
                    data._rg_handles._color_target = *output_color;
                },
                [batches = std::move(batches), retained_instance_buffer, retained_white, depth_handle, has_soft_depth, soft_depth_handle, uses_soft_depth,
                 output_color](RDG::RenderGraph &render_graph, CommandBuffer *command_buffer, const RenderPassContext &context)
                {
                    RenderTexture *color_target = render_graph.Resolve<RenderTexture>(*output_color);
                    RenderTexture *depth_target = render_graph.Resolve<RenderTexture>(depth_handle);
                    if (color_target == nullptr || depth_target == nullptr) return;
                    Texture *scene_depth = uses_soft_depth && has_soft_depth ? render_graph.Resolve<Texture>(soft_depth_handle) : nullptr;
                    const bool bind_soft_depth = scene_depth != nullptr;
                    if (scene_depth == nullptr) scene_depth = retained_white.get();
                    command_buffer->SetRenderTargetLoadAction(color_target, ELoadStoreAction::kLoad);
                    command_buffer->SetRenderTargetLoadAction(depth_target, ELoadStoreAction::kLoad);
                    command_buffer->SetRenderTarget(color_target, depth_target);
                    if (context._view._p_per_camera_cbuf != nullptr)
                        command_buffer->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, context._view._p_per_camera_cbuf);
                    if (context._view._p_per_scene_cbuf != nullptr)
                        command_buffer->SetGlobalBuffer(RenderConstants::kCBufNamePerScene, context._view._p_per_scene_cbuf);
                    for (const VfxDrawBatch &batch: batches)
                    {
                        batch._material->SetBuffer(String(kInstanceResource), retained_instance_buffer.get());
                        batch._material->SetInt(String(kBaseInstance), static_cast<i32>(batch._base_instance));
                        batch._material->SetInt(String(kRendererType), static_cast<i32>(batch._renderer_type));
                        batch._material->SetInt(String(kColumns), static_cast<i32>(batch._columns));
                        batch._material->SetInt(String(kRows), static_cast<i32>(batch._rows));
                        batch._material->SetFloat(String(kSoftDistance), bind_soft_depth ? batch._soft_distance : 0.0f);
                        batch._material->SetInt(String(kBlendMode), static_cast<i32>(batch._blend_mode));
                        batch._material->SetTexture(String(kDepthTexture), scene_depth);
                        command_buffer->DrawProcedural(batch._material.get(), batch._pass_index, 6u, batch._instance_count);
                    }
                });
        std::lock_guard lock(_diagnostics_mutex);
        _diagnostics = diagnostics;
    }
}// namespace Ailu::Render
