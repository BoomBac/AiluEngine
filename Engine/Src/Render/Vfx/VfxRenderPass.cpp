#include "Render/Shader.h"
#include "Render/ShaderBindingLayout.h"
#include "Render/Vfx/VfxRenderPass.h"
#include "Render/Vfx/VfxGpuRuntime.h"
#include "Render/RenderPipeline.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/TransformMath.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Features/RenderFeature.h"
#include "Render/FrameAllocator.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderConstants.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Texture.h"
#include <mutex>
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
        constexpr u32 kMaxViewTrailPoints = 65536u;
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
            Ref<const Mesh> _mesh;
            Ref<VertexBuffer> _trail_vertices;
            Ref<IndexBuffer> _trail_indices;
            u32 _trail_index_count = 0u;
            u16 _submesh = 0u;
            Vector4f _mesh_scale;
            Vector4f _mesh_rotation;
            u32 _mesh_alignment = 0u;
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

        bool HasMeshConstantContract(const Material &material, u16 required_pass)
        {
            const Shader *shader = material.GetActiveShader();
            const ShaderPropertyId fields[] = {Shader::PropertyID("_VfxMeshScale"), Shader::PropertyID("_VfxMeshRotation"),
                                                Shader::PropertyID("_VfxMeshAlignment")};
            // SetVector/SetInt update every material pass, so same-name constants must be safe in all active variants.
            for (u16 pass_index = 0u; pass_index < static_cast<u16>(shader->PassCount()); ++pass_index)
            {
                const auto *layout = shader->GetBindingLayout(pass_index, material.ActiveVariantHash(pass_index));
                for (u32 field_index = 0u; field_index < 3u; ++field_index)
                {
                    const auto *binding = layout == nullptr ? nullptr : layout->Find(fields[field_index]);
                    if (binding == nullptr)
                    {
                        if (pass_index == required_pass)
                            return false;
                        continue;
                    }
                    const auto expected_type = field_index < 2u ? kCBufferFloats : kCBufferUInt;
                    const u32 expected_size = field_index < 2u ? sizeof(Vector4f) : sizeof(u32);
                    if ((binding->_resource_type & expected_type) == 0u || binding->_buffer_size != expected_size ||
                        binding->_bind_flag != ShaderBindResourceInfo::kBindFlagPerMaterial || binding->_array_size != 1u)
                        return false;
                }
            }
            return true;
        }

        bool HasMeshVertexLayout(const VertexBuffer &vertices, const Shader &shader, u16 pass_index, ShaderVariantHash variant_hash)
        {
            const auto &source = vertices.GetLayout().GetBufferDesc();
            const auto &required = shader.PipelineInputLayout(pass_index, variant_hash).GetBufferDesc();
            for (const auto &element: required)
            {
                const auto match = std::find_if(source.begin(), source.end(), [&](const VertexBufferLayoutDesc &candidate)
                                               { return candidate._semantic == element._semantic && candidate.Type == element.Type; });
                if (match == source.end())
                    return false;
            }
            return true;
        }

        bool HasVfxMaterialContract(const Material &material, u16 pass_index, EVfxBlendMode blend_mode, bool mesh, bool trail)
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
            if ((!trail && !ContainsResource(resources, kInstanceResource, kBuffer)) || !ContainsResource(resources, kColorTexture, kTexture2D) ||
                !ContainsResource(resources, kDepthTexture, kTexture2D))
                return false;
            const StringView uint_fields[] = {kBaseInstance, kRendererType, kColumns, kRows, kBlendMode};
            for (const StringView field: uint_fields)
            {
                if (trail && field == kBaseInstance)
                    continue;
                if (!ContainsResource(resources, field, kCBufferUInt))
                    return false;
            }
            if (mesh && !HasMeshConstantContract(material, pass_index))
                return false;
            return ContainsResource(resources, kSoftDistance, kCBufferFloat);
        }

        i16 FindVfxPass(const Shader &shader, EVfxBlendMode blend_mode, bool mesh, bool trail)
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
            const String pass_name = trail ? "vfx_trail_" + String(required_name.substr(4u)) :
                                     mesh ? "vfx_mesh_" + String(required_name.substr(4u)) : String(required_name);
            for (i16 pass_index = 0; pass_index < shader.PassCount(); ++pass_index)
            {
                if (shader.GetPassInfo(static_cast<u16>(pass_index))._name == pass_name)
                    return pass_index;
            }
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
                for (const auto &trail: emitter._trail_points)
                {
                    for (const auto &point: trail)
                    {
                        if (!IsFinite(point._position))
                            continue;
                        if (!has_point)
                        {
                            bounds = AABB(point._position, point._position);
                            has_point = true;
                        }
                        else
                            AABB::Encapsulate(bounds, point._position);
                    }
                }
                if (!has_point)
                    return AABB::Infinity();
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
            for (size_t renderer_index = 0u; renderer_index < emitter._renderers.size(); ++renderer_index)
            {
                const auto &renderer = emitter._renderers[renderer_index];
                if (renderer._type != EVfxRendererType::kMesh || renderer_index >= emitter._mesh_snapshots.size())
                    continue;
                const auto &mesh = emitter._mesh_snapshots[renderer_index];
                if (mesh == nullptr || renderer._mesh_submesh + 1u >= mesh->BoundBox().size())
                    continue;
                const AABB &mesh_bounds = mesh->GetBoundBox(static_cast<u16>(renderer._mesh_submesh + 1u));
                // Radius from local origin includes off-center pivots and is invariant under all supported rotations/alignment.
                const Vector3f extent(std::max(std::abs(mesh_bounds._min.x), std::abs(mesh_bounds._max.x)),
                                      std::max(std::abs(mesh_bounds._min.y), std::abs(mesh_bounds._max.y)),
                                      std::max(std::abs(mesh_bounds._min.z), std::abs(mesh_bounds._max.z)));
                for (const auto &particle: emitter._particles)
                {
                    const f64 x = static_cast<f64>(extent.x) * renderer._mesh_scale.x * particle._size.x;
                    const f64 y = static_cast<f64>(extent.y) * renderer._mesh_scale.y * particle._size.y;
                    const f64 z = static_cast<f64>(extent.z) * renderer._mesh_scale.z * particle._size.x;
                    padding = std::max(padding, static_cast<f32>(std::hypot(x, y, z)));
                }
            }
            for (const auto &renderer: emitter._renderers)
            {
                if (renderer._type != EVfxRendererType::kTrail)
                    continue;
                f32 max_width = 0.0f;
                for (const auto &key: renderer._trail._width_over_length._keys)
                    max_width = std::max(max_width, key._value);
                padding = std::max(padding, renderer._trail._width * max_width * 0.5f);
            }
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
        AssetRef<Shader> shader_ref = AssetSystem::Get().Load<Shader>("Shaders/hlsl/vfx_particle.alasset");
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
        if (auto *pipeline = RenderPipeline::Instance(); pipeline && pipeline->GetVfxGpuRuntime())
            pipeline->GetVfxGpuRuntime()->RecordView(graph, data);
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

        struct VisibleEmitter
        {
            const VfxCpuEmitterPacket *_emitter = nullptr;
            u64 _instance_serial = 0u;
        };
        Vector<VisibleEmitter> visible_emitters;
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
                const bool has_trail = std::any_of(emitter._trail_points.begin(), emitter._trail_points.end(),
                                                    [](const auto &points) { return points.size() >= 2u; });
                if ((emitter._particles.empty() && !has_trail) || emitter._renderers.empty())
                    continue;
                if (!camera->IsInFrustum(ConservativeBounds(emitter)))
                {
                    ++diagnostics._culled_emitters;
                    continue;
                }
                visible_emitters.push_back({&emitter, snapshot->_instance_serial});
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
            u64 _instance_serial = 0u;
            f32 _depth = 0.0f;
        };
        Vector<EmitterDepth> ordered_emitters;
        ordered_emitters.reserve(visible_emitters.size());
        for (const auto &visible: visible_emitters)
            ordered_emitters.emplace_back(EmitterDepth{visible._emitter, visible._instance_serial,
                                                        ViewDepth(*camera, ConservativeBounds(*visible._emitter).Center())});
        std::stable_sort(ordered_emitters.begin(), ordered_emitters.end(),
                         [](const EmitterDepth &lhs, const EmitterDepth &rhs)
                         {
                             if (lhs._depth != rhs._depth)
                                 return lhs._depth > rhs._depth;
                             if (lhs._emitter->_entity_identity != rhs._emitter->_entity_identity)
                                 return lhs._emitter->_entity_identity < rhs._emitter->_entity_identity;
                             if (lhs._instance_serial != rhs._instance_serial)
                                 return lhs._instance_serial < rhs._instance_serial;
                             return lhs._emitter->_emitter_id < rhs._emitter->_emitter_id;
                         });

        Vector<VfxGpuInstance> gpu_instances;
        Vector<VfxDrawBatch> batches;
        u32 admitted_trail_points = 0u;
        gpu_instances.reserve(4096u);
        batches.reserve(visible_emitters.size());
        constexpr size_t kMaxDrawSources = 256u;
        diagnostics._draw_sources.reserve(std::min(kMaxDrawSources, visible_emitters.size()));
        for (const EmitterDepth &ordered: ordered_emitters)
        {
            const VfxCpuEmitterPacket *emitter = ordered._emitter;
            diagnostics._particles += emitter->_particles.size();
            for (size_t renderer_index = 0u; renderer_index < emitter->_renderers.size(); ++renderer_index)
            {
                const VfxRendererDesc &renderer = emitter->_renderers[renderer_index];
                if (renderer._type > EVfxRendererType::kTrail || renderer._blend > EVfxBlendMode::kPremultiplied ||
                    renderer._sort > EVfxSortMode::kFrontToBack)
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                const bool is_mesh = renderer._type == EVfxRendererType::kMesh;
                const bool is_trail = renderer._type == EVfxRendererType::kTrail;
                if ((!is_trail && emitter->_particles.empty()) || (is_trail && (renderer_index >= emitter->_trail_points.size() ||
                    emitter->_trail_points[renderer_index].size() < 2u)))
                    continue;
                Ref<const Mesh> mesh;
                if (is_mesh)
                {
                    if (renderer_index < emitter->_mesh_snapshots.size())
                        mesh = emitter->_mesh_snapshots[renderer_index];
                    if (mesh == nullptr)
                    {
                        ++diagnostics._missing_resources;
                        continue;
                    }
                    if (renderer._mesh_submesh >= mesh->SubmeshCount() || renderer._mesh_submesh + 1u >= mesh->BoundBox().size() ||
                        !IsFinite(mesh->GetBoundBox(static_cast<u16>(renderer._mesh_submesh + 1u))._min) ||
                        !IsFinite(mesh->GetBoundBox(static_cast<u16>(renderer._mesh_submesh + 1u))._max))
                    {
                        ++diagnostics._invalid_materials;
                        continue;
                    }
                    const auto &vertices = mesh->GetVertexBuffer();
                    const auto &indices = mesh->GetIndexBuffer(static_cast<u16>(renderer._mesh_submesh));
                    if (vertices == nullptr || indices == nullptr || !vertices->IsReady() || !indices->IsReady())
                    {
                        ++diagnostics._pending_materials;
                        continue;
                    }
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
                const i16 pass_index = FindVfxPass(*shader, renderer._blend, is_mesh, is_trail);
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
                if (!HasVfxMaterialContract(*material, static_cast<u16>(pass_index), renderer._blend, is_mesh, is_trail) ||
                    (is_mesh && !HasMeshVertexLayout(*mesh->GetVertexBuffer(), *shader, static_cast<u16>(pass_index),
                                                     material->ActiveVariantHash(static_cast<u16>(pass_index)))))
                {
                    ++diagnostics._invalid_materials;
                    continue;
                }
                const ShaderPropertyId instance_property = Shader::PropertyID(String(kInstanceResource));
                if (std::any_of(material->BoundBuffers().begin(), material->BoundBuffers().end(),
                                [instance_property, is_trail](const auto &binding) { return is_trail || binding.first != instance_property; }))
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
                            texture_snapshot = existing_texture->second;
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
                Vector<VfxGpuInstance> batch_instances;
                VfxDrawBatch batch;
                VfxRenderDrawSource source;
                source._instance_serial = ordered._instance_serial;
                source._entity_identity = emitter->_entity_identity;
                source._emitter_id = emitter->_emitter_id;
                source._renderer_id = renderer._id;
                if (is_trail)
                {
                    const auto &points = emitter->_trail_points[renderer_index];
                    if (points.size() > kMaxViewTrailPoints - admitted_trail_points)
                    {
                        diagnostics._budget_dropped_trail_points += points.size();
                        continue;
                    }
                    admitted_trail_points += static_cast<u32>(points.size());
                    auto *allocator = FrameResourceManager::Get().GetActiveFrameAllocator();
                    VfxTrailGeometry geometry;
                    const Vector3f forward = camera->Forward();
                    if (allocator == nullptr || !BuildVfxTrailGeometry(points, renderer._trail, emitter->_elapsed, camera->Position(), forward,
                                                                      data._view._config._is_perspective, *allocator, geometry))
                    {
                        diagnostics._invalid_trail_points += points.size();
                        continue;
                    }
                    diagnostics._invalid_trail_points += geometry._invalid_points;
                    diagnostics._degenerate_trail_segments += geometry._degenerate_segments;
                    if (geometry._indices.empty())
                        continue;
                    const VertexBufferLayout layout = {
                            {EVertexSemantic::kPosition, EShaderDateType::kFloat3, 0u},
                            {EVertexSemantic::kTexcoord0, EShaderDateType::kFloat2, 1u},
                            {EVertexSemantic::kColor, EShaderDateType::kFloat4, 2u},
                            {EVertexSemantic::kTexcoord1, EShaderDateType::kFloat, 3u}};
                    try
                    {
                        // Each output/View owns a distinct upload wrapper. Native draw snapshots retain exact geometry through its fence.
                        batch._trail_vertices = VertexBuffer::Create(layout, "VfxTrailVertices");
                        if (batch._trail_vertices == nullptr)
                        {
                            ++diagnostics._missing_resources;
                            continue;
                        }
                        batch._trail_vertices->EnableBindlessSRV(false);
                        batch._trail_vertices->SetStream(reinterpret_cast<const u8 *>(geometry._positions.data()),
                                                         static_cast<u32>(geometry._positions.size_bytes()), 0u, true);
                        batch._trail_vertices->SetStream(reinterpret_cast<const u8 *>(geometry._uvs.data()),
                                                         static_cast<u32>(geometry._uvs.size_bytes()), 1u, true);
                        batch._trail_vertices->SetStream(reinterpret_cast<const u8 *>(geometry._colors.data()),
                                                         static_cast<u32>(geometry._colors.size_bytes()), 2u, true);
                        batch._trail_vertices->SetStream(reinterpret_cast<const u8 *>(geometry._normalized_ages.data()),
                                                         static_cast<u32>(geometry._normalized_ages.size_bytes()), 3u, true);
                        batch._trail_indices = IndexBuffer::Create(geometry._indices.data(), static_cast<u32>(geometry._indices.size()),
                                                                   "VfxTrailIndices", true);
                        if (batch._trail_indices == nullptr)
                        {
                            ++diagnostics._missing_resources;
                            continue;
                        }
                        batch._trail_indices->EnableBindlessSRV(false);
                        GraphicsContext::Get().CreateResourceSync(batch._trail_vertices.get());
                        GraphicsContext::Get().CreateResourceSync(batch._trail_indices.get());
                    }
                    catch (const std::exception &)
                    {
                        ++diagnostics._missing_resources;
                        continue;
                    }
                    if (!batch._trail_vertices->IsReady() || !batch._trail_indices->IsReady())
                    {
                        ++diagnostics._pending_materials;
                        continue;
                    }
                    if (!HasMeshVertexLayout(*batch._trail_vertices, *shader, static_cast<u16>(pass_index),
                                             material->ActiveVariantHash(static_cast<u16>(pass_index))))
                    {
                        ++diagnostics._invalid_materials;
                        continue;
                    }
                    batch._trail_index_count = static_cast<u32>(geometry._indices.size());
                    source._trail_points = geometry._point_count;
                    diagnostics._trail_points += geometry._point_count;
                    diagnostics._trail_vertices += geometry._positions.size();
                    diagnostics._trail_indices += geometry._indices.size();
                    diagnostics._upload_bytes += geometry._positions.size_bytes() + geometry._uvs.size_bytes() + geometry._colors.size_bytes() +
                                                 geometry._normalized_ages.size_bytes() + geometry._indices.size_bytes();
                }
                else
                {
                    batch_instances = BuildInstanceData(*emitter, renderer, *camera, diagnostics);
                    if (batch_instances.empty())
                        continue;
                    if (gpu_instances.size() + batch_instances.size() > kMaxViewParticles)
                    {
                        diagnostics._budget_dropped_particles += batch_instances.size();
                        continue;
                    }
                }
                batch._material = std::move(material);
                batch._mesh = std::move(mesh);
                batch._submesh = static_cast<u16>(renderer._mesh_submesh);
                batch._mesh_scale = Vector4f(renderer._mesh_scale, 0.0f);
                batch._mesh_rotation = Vector4f(renderer._mesh_rotation_degrees * (3.14159265358979323846f / 180.0f), 0.0f);
                batch._mesh_alignment = static_cast<u32>(renderer._mesh_alignment);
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
                source._particle_count = static_cast<u32>(batch_instances.size());
                if (diagnostics._draw_sources.size() < kMaxDrawSources)
                    diagnostics._draw_sources.push_back(std::move(source));
                else
                    ++diagnostics._draw_sources_truncated;
                batches.emplace_back(std::move(batch));
            }
        }
        if (batches.empty())
        {
            std::lock_guard lock(_diagnostics_mutex);
            _diagnostics = diagnostics;
            return;
        }

        Ref<GPUBuffer> instance_buffer;
        u64 buffer_bytes = 0u;
        if (!gpu_instances.empty())
        {
            BufferDesc buffer_desc;
            buffer_desc._element_num = static_cast<u32>(gpu_instances.size());
            buffer_desc._element_size = sizeof(VfxGpuInstance);
            buffer_bytes = static_cast<u64>(buffer_desc._element_num) * buffer_desc._element_size;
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
        }

        RDG::RGHandle color_input = data._rg_handles._color_target;
        const RDG::RGHandle depth_handle = data._rg_handles._depth_target;
        const RDG::RGHandle soft_depth_handle = data._rg_handles._depth_tex;
        const bool has_soft_depth = soft_depth_handle.IsValid();
        const bool uses_soft_depth = std::any_of(batches.begin(), batches.end(), [](const VfxDrawBatch &batch) { return batch._soft_distance > 1.0e-5f; });
        diagnostics._soft_depth_unavailable = uses_soft_depth && !has_soft_depth ? 1u : 0u;
        diagnostics._upload_bytes += buffer_bytes;
        const RDG::RGHandle instance_handle = instance_buffer != nullptr ? graph.Import(instance_buffer.get()) : RDG::RGHandle{};
        const Ref<GPUBuffer> retained_instance_buffer = instance_buffer;
        const Ref<Texture> retained_white = std::const_pointer_cast<Texture>(white_snapshot);
        Vector<Ref<VertexBuffer>> retained_vertices;
        std::unordered_set<const VertexBuffer *> seen_vertices;
        for (const auto &batch: batches)
        {
            if (batch._mesh != nullptr && seen_vertices.insert(batch._mesh->GetVertexBuffer().get()).second)
                retained_vertices.push_back(batch._mesh->GetVertexBuffer());
            if (batch._trail_vertices != nullptr && seen_vertices.insert(batch._trail_vertices.get()).second)
                retained_vertices.push_back(batch._trail_vertices);
        }
        // RDG currently has no index-buffer usage enum. Mesh/Trail IB state and exact native ownership use indexed-draw capture/retirement.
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
                 retained_vertices, output_color](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(color_input, EResourceUsage::kWriteRTV);
                    builder.Read(depth_handle, EResourceUsage::kDSV);
                    if (instance_handle.IsValid())
                        (void) builder.Read(instance_handle);
                    for (const auto &vertices: retained_vertices)
                        (void) builder.Read(builder.Import(vertices.get()), EResourceUsage::kVertexBuffer);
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
                        if (batch._trail_vertices == nullptr)
                        {
                            batch._material->SetBuffer(String(kInstanceResource), retained_instance_buffer.get());
                            batch._material->SetInt(String(kBaseInstance), static_cast<i32>(batch._base_instance));
                        }
                        batch._material->SetInt(String(kRendererType), static_cast<i32>(batch._renderer_type));
                        batch._material->SetInt(String(kColumns), static_cast<i32>(batch._columns));
                        batch._material->SetInt(String(kRows), static_cast<i32>(batch._rows));
                        batch._material->SetFloat(String(kSoftDistance), bind_soft_depth ? batch._soft_distance : 0.0f);
                        batch._material->SetInt(String(kBlendMode), static_cast<i32>(batch._blend_mode));
                        batch._material->SetTexture(String(kDepthTexture), scene_depth);
                        if (batch._trail_vertices != nullptr)
                        {
                            command_buffer->DrawIndexed(batch._trail_vertices.get(), batch._trail_indices.get(), nullptr, batch._material.get(),
                                                        batch._pass_index, 0u, batch._trail_index_count);
                        }
                        else if (batch._mesh != nullptr)
                        {
                            batch._material->SetVector("_VfxMeshScale", batch._mesh_scale);
                            batch._material->SetVector("_VfxMeshRotation", batch._mesh_rotation);
                            batch._material->SetInt("_VfxMeshAlignment", static_cast<i32>(batch._mesh_alignment));
                            command_buffer->DrawMesh(const_cast<Mesh *>(batch._mesh.get()), batch._material.get(), static_cast<ConstantBuffer *>(nullptr),
                                                     batch._submesh, batch._pass_index, batch._instance_count);
                        }
                        else
                        {
                            command_buffer->DrawProcedural(batch._material.get(), batch._pass_index, 6u, batch._instance_count);
                        }
                    }
                });
        std::lock_guard lock(_diagnostics_mutex);
        _diagnostics = diagnostics;
    }
}// namespace Ailu::Render
