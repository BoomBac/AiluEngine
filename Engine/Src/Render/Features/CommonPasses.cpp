#include "Framework/Common/StringConversion.h"
#include "Render/Shader.h"
#include "pch.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/RenderDefaults.h"
#include "Render/Features/CommonPasses.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/ScratchAllocator.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Buffer.h"
#include "Render/SceneDrawSubmission.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Texture.h"
#include "Render/RenderConstants.h"
#include "Render/ShaderInterop.h"
#include "Render/ShaderFeatureInterop.h"
#include "Render/RenderingData.h"
#include "UI/TextRenderer.h"

#include "Framework/Common/EngineConfig.h"

#include "Render/Renderer.h"
#include "Render/FrameResource.h"
#include "Render/RenderGraph/RenderGraph.h"

#include <cmath>
#include <cstdlib>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string_view>

/* 模版说明
0 = 天空，大气和体积云绘制时会与其进行相等判断
1 = 静态物体
2 = 动态物体，Camera MotionVector绘制时会与其进行小于判断
*/

namespace Ailu::Render
{
    namespace
    {
        void BindDDGILighting(Material *material, const RenderPassContext &data, Texture *irradiance_atlas,
                              Texture *distance_atlas)
        {
            const auto &ddgi = data._rg_handles._ddgi_lighting;
            material->SetTexture("_DDGI_IrradianceAtlas",
                                 irradiance_atlas != nullptr ? irradiance_atlas : Texture::s_p_default_black);
            material->SetTexture("_DDGI_DistanceAtlas",
                                 distance_atlas != nullptr ? distance_atlas : Texture::s_p_default_black);
            material->SetMatrix("_DDGI_LocalToWorld", ddgi._local_to_world);
            material->SetMatrix("_DDGI_WorldToLocal", ddgi._world_to_local);
            material->SetVector("_DDGI_ProbeSpacing",
                                Vector4f(ddgi._probe_spacing.x, ddgi._probe_spacing.y, ddgi._probe_spacing.z, 0.0f));
            material->SetVector("_DDGI_ProbeCount",
                                Vector4f(static_cast<f32>(ddgi._probe_count_x), static_cast<f32>(ddgi._probe_count_y),
                                         static_cast<f32>(ddgi._probe_count_z), 0.0f));
            material->SetVector("_DDGI_AtlasInfo",
                                Vector4f(static_cast<f32>(ddgi._atlas_width), static_cast<f32>(ddgi._atlas_height),
                                         static_cast<f32>(ddgi._atlas_tiles_x), static_cast<f32>(ddgi._atlas_tiles_y)));
            material->SetVector("_DDGI_DistanceAtlasInfo",
                                Vector4f(static_cast<f32>(ddgi._distance_atlas_width),
                                         static_cast<f32>(ddgi._distance_atlas_height),
                                         static_cast<f32>(ddgi._distance_atlas_tiles_x),
                                         static_cast<f32>(ddgi._distance_atlas_tiles_y)));
            material->SetFloat("_DDGI_UseVisibility", ddgi._use_visibility ? 1.0f : 0.0f);
            material->SetFloat("_DDGI_ProbeNormalBias", ddgi._probe_normal_bias);
            material->SetFloat("_DDGI_ProbeViewBias", ddgi._probe_view_bias);
            material->SetBuffer("_DDGI_ProbeData", ddgi._probe_data.get());
            material->SetFloat("_DDGI_UseProbeRelocation", ddgi._use_probe_relocation ? 1.0f : 0.0f);
            material->SetFloat("_DDGI_DebugMode", static_cast<f32>(ddgi._debug_mode));
            material->SetFloat("_DDGI_Enabled", ddgi._enabled ? 1.0f : 0.0f);
        }

        void DrawShadowView(CommandBuffer *cmd, RenderTexture *shadow_map, const ShadowView &view)
        {
            if (cmd == nullptr || shadow_map == nullptr)
                return;
            const bool is_point_shadow = view._type == EShadowViewType::kPoint;
            const u16 dsv_view_index = is_point_shadow
                ? shadow_map->CalculateViewIndex(Texture::ETextureViewType::kDSV,
                                                 static_cast<ECubemapFace>(view._target_slice + 1u), 0u,
                                                 view._shadow_map_index)
                : shadow_map->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, view._target_slice);
            cmd->SetRenderTarget(nullptr, shadow_map, 0u, dsv_view_index);
            cmd->ClearRenderTarget(kZFar, 0u);

            CBufferPerCameraData camera_data{};
            camera_data._MatrixVP = view._shadow_matrix;
            camera_data._CameraPos = Vector4f(view._light_world_position, 0.0f);
            // Shadow-caster VS uses z only for directional near-plane pancaking.
            camera_data._ZBufferParams.z = view._type == EShadowViewType::kDirectional ? 1.0f : 0.0f;
            if (is_point_shadow)
                camera_data._ZBufferParams = Vector4f(view._camera_near, view._camera_far, 0.0f, 0.0f);
            cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, &camera_data, sizeof(CBufferPerCameraData));

            ScratchScope scratch(GetThreadScratchAllocator());
            ScratchVector<QueuedDrawItem> draw_items(scratch.Resource());
            for (const auto &[queue, objects] : view._cull_result)
            {
                for (const auto &object : objects)
                {
                    Material *shadow_material = object._material;
                    if (shadow_material == nullptr || shadow_material->GetActiveShader() == nullptr)
                        continue;
                    const i16 shadow_pass = shadow_material->GetActiveShader()->ShadowCasterPassIndex();
                    if (shadow_pass == -1)
                        continue;
                    const bool force_alpha_test = shadow_material->SurfaceType() == ESurfaceType::kTransparent;
                    const ShaderVariantHash variant_hash = shadow_material->GetShadowVariantHash(
                        static_cast<u16>(shadow_pass), is_point_shadow, force_alpha_test);
                    draw_items.emplace_back(MakeQueuedDrawItem(queue, object, shadow_material,
                                                               static_cast<u16>(shadow_pass),
                                                               force_alpha_test, variant_hash));
                }
            }
            EmitQueuedDraws(cmd, draw_items, EDrawSortPolicy::kShadow);
        }
    }

#pragma region ForwardPass
    //-------------------------------------------------------------OpaqueRenderPass-------------------------------------------------------------
    ForwardPass::ForwardPass() : RenderPass("TransparentPass")
    {
        shader_state_mat =
                MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/debug.alasset").ResolveMutableSnapshot().get(), "ShaderStateDebug");
        _error_shader_pass_id = 0;
        _compiling_shader_pass_id = 1;
        const auto forward_lit_shader = AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/forwardlit.alasset").ResolveMutableSnapshot();
        AL_ASSERT(forward_lit_shader != nullptr);
        _brdf_lut = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/ibl_brdf_lut.alasset");
        TextureDesc shadow_desc(1u, 1u, ERenderTargetFormat::kShadowMap);
        shadow_desc._array_size = 1u;
        shadow_desc._dimension = ETextureDimension::kTex2DArray;
        _dummy_main_light_shadow_map = RenderTexture::Create(shadow_desc, "_DummyForwardMainLightShadowMap");
        _dummy_add_light_shadow_maps = RenderTexture::Create(shadow_desc, "_DummyForwardAddLightShadowMaps");
        shadow_desc._dimension = ETextureDimension::kCubeArray;
        _dummy_point_light_shadow_maps = RenderTexture::Create(shadow_desc, "_DummyForwardPointLightShadowMaps");
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeTransparent) + 25u);
    }
    ForwardPass::~ForwardPass()
    {
    }

    void Ailu::Render::ForwardPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext & rendering_data)
    {
        bool has_thin_glass = false;
        bool has_transparent = false;
        for (const auto &[queue, objects] : *rendering_data._view._cull_results)
        {
            if (queue < Shader::kRenderQueueTransparent)
                continue;
            has_transparent |= !objects.empty();
            for (const auto &object : objects)
                has_thin_glass |= object._material != nullptr && object._material->GetFloat("_Transmission") > 0.f;
        }
        if (!has_transparent)
            return;
        RDG::RGHandle glass_color{};
        if (has_thin_glass)
        {
            const auto source = rendering_data._rg_handles._color_target;
            auto desc = rendering_data._view._camera_data._camera_color_target_desc;
            desc._width = static_cast<u16>(rendering_data._view._width);
            desc._height = static_cast<u16>(rendering_data._view._height);
            const auto snapshot = graph.CreateResource(desc, "_ThinGlassSceneColor");
            auto output = std::make_shared<RDG::RGHandle>();
            graph.AddPass("ThinGlassSceneColor", {}, [source, snapshot, output](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(source);
                *output = builder.Write(snapshot);
            }, [source, output](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
            {
                cmd->Blit(source, *output);
            });
            glass_color = *output;
        }
        const bool use_shadow_maps = rendering_data._view._shadow_set != nullptr;
        const bool use_volumetric_fog = rendering_data._rg_handles._volumetric_fog_accum.IsValid();
        const auto fog_handle = rendering_data._rg_handles._volumetric_fog_accum;
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      { 
                          builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                          builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                          if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                              builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                          if (glass_color.IsValid())
                              builder.Read(glass_color);
                          if (rendering_data._rg_handles._environment_transmittance_lut.IsValid())
                              builder.Read(rendering_data._rg_handles._environment_transmittance_lut, EResourceUsage::kReadSRV);
                          if (use_volumetric_fog)
                              builder.Read(fog_handle);
                if (rendering_data._rg_handles._atmosphere_l.IsValid()) {
                    builder.Read(rendering_data._rg_handles._atmosphere_l);
                    builder.Read(rendering_data._rg_handles._atmosphere_t);
                }
                          if (use_shadow_maps)
                          {
                              builder.Read(rendering_data._rg_handles._main_light_shadow_map);
                              builder.Read(rendering_data._rg_handles._addi_shadow_maps);
                              builder.Read(rendering_data._rg_handles._point_light_shadow_maps);
                          }
                          if (rendering_data._rg_handles._ao_tex.IsValid())
                              builder.Read(rendering_data._rg_handles._ao_tex);
                          if (rendering_data._rg_handles._environment_sh.IsValid())
                          builder.Read(rendering_data._rg_handles._environment_sh);
                          builder.Read(rendering_data._rg_handles._raster_area_lights, EResourceUsage::kReadSRV);
                          builder.Read(rendering_data._rg_handles._environment_diffuse);
                          builder.Read(rendering_data._rg_handles._environment_specular);
                          rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                          rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target,EResourceUsage::kDSV);
                      }, 
        [this, use_shadow_maps, use_volumetric_fog, fog_handle, glass_color](RDG::RenderGraph& graph,CommandBuffer* cmd,
                                                                const RenderPassContext &rendering_data){
        auto &all_renderable = *rendering_data._view._cull_results;
        u32 lowerBound = Shader::kRenderQueueOpaque, upperBound = Shader::kRenderQueueEnd;
        auto filtered = all_renderable | std::views::filter([lowerBound, upperBound](const auto &kv)
                                                            { return kv.first >= lowerBound && kv.first <= upperBound; }) | std::views::values;
        u32 obj_num = 0;
        for (auto &r: filtered)
        {
            obj_num += (u32)r.size();
        }
        if (obj_num == 0)
            return;
        Texture *main_light_shadow_map = _dummy_main_light_shadow_map.get();
        Texture *add_light_shadow_maps = _dummy_add_light_shadow_maps.get();
        Texture *point_light_shadow_maps = _dummy_point_light_shadow_maps.get();
        if (use_shadow_maps)
        {
            main_light_shadow_map = graph.Resolve<Texture>(rendering_data._rg_handles._main_light_shadow_map);
            add_light_shadow_maps = graph.Resolve<Texture>(rendering_data._rg_handles._addi_shadow_maps);
            point_light_shadow_maps = graph.Resolve<Texture>(rendering_data._rg_handles._point_light_shadow_maps);
        }
        auto *occlusion_tex = rendering_data._rg_handles._ao_tex.IsValid()
            ? graph.Resolve<Texture>(rendering_data._rg_handles._ao_tex) : Texture::s_p_default_white;
        auto *glass_texture = glass_color.IsValid() ? graph.Resolve<Texture>(glass_color) : Texture::s_p_default_black;
        auto *area_lights = rendering_data._view._raster_area_light_buffer;
        if (occlusion_tex == nullptr || !occlusion_tex->IsReady() || glass_texture == nullptr || !glass_texture->IsReady() ||
            area_lights == nullptr || !area_lights->IsReady())
            return;
        cmd->SetGlobalTexture("IBLLut", _brdf_lut.get());
        cmd->SetGlobalTexture("_ThinGlassSceneColor", glass_texture);
        if (rendering_data._scene_data._environment != nullptr)
        {
            cmd->SetGlobalTexture("RadianceTex", graph.Resolve<Texture>(rendering_data._rg_handles._environment_diffuse));
            cmd->SetGlobalTexture("PrefilterEnvTex", graph.Resolve<Texture>(rendering_data._rg_handles._environment_specular));
        }
        cmd->SetGlobalTexture("_OcclusionTex", occlusion_tex ? occlusion_tex : Texture::s_p_default_white);
        if (use_volumetric_fog)
            cmd->SetGlobalTexture("_VolumetricFogAccum", graph.Resolve<Texture>(fog_handle));
                if (rendering_data._rg_handles._atmosphere_l.IsValid()) {
                    cmd->SetGlobalTexture("_AtmosphereL",graph.Resolve<Texture>(rendering_data._rg_handles._atmosphere_l));
                    cmd->SetGlobalTexture("_AtmosphereT",graph.Resolve<Texture>(rendering_data._rg_handles._atmosphere_t));
                }
        cmd->SetGlobalTexture(RenderResourceName::kMainLightShadowMap, main_light_shadow_map);
        cmd->SetGlobalTexture(RenderResourceName::kAddLightShadowMap, add_light_shadow_maps);
        cmd->SetGlobalTexture(RenderResourceName::kPointLightShadowMap, point_light_shadow_maps);
        cmd->SetRenderTargetLoadAction(rendering_data._rg_handles._color_target, ELoadStoreAction::kLoad);
        cmd->SetRenderTargetLoadAction(rendering_data._rg_handles._depth_target, ELoadStoreAction::kLoad);
        cmd->SetRenderTarget(rendering_data._rg_handles._color_target, rendering_data._rg_handles._depth_target);
            for (auto &it: all_renderable)
            {
                auto &[queue, objs] = it;
                if (queue >= Shader::kRenderQueueTransparent)
                {
                    for (auto &obj: objs)
                    {
                        if (obj._material == nullptr)
                            cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, shader_state_mat.get(), obj._submesh_index,
                                               _error_shader_pass_id, CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                        else
                            cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, obj._material, obj._submesh_index, 0u,
                                               CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                    }
                }
            } });
    }


#pragma endregion

#pragma region ShadowCastPass
    //-------------------------------------------------------------OpaqueRenderPass-------------------------------------------------------------

    //-------------------------------------------------------------ShadowCastPass-------------------------------------------------------------
    ShadowCastPass::ShadowCastPass(ShadowSystem *shadow_system) : RenderPass("ShadowCastPass"), _shadow_system(shadow_system)
    {
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeShaodwMap) + 25u);
    }

    void Ailu::Render::ShadowCastPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext & rendering_data)
    {
        graph.AddPass(_name, RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
        {
            if (rendering_data._view._render_shadow_maps && rendering_data._view._shadow_set != nullptr)
            {
                rendering_data._rg_handles._main_light_shadow_map =
                    builder.Write(rendering_data._rg_handles._main_light_shadow_map, EResourceUsage::kDSV);
                rendering_data._rg_handles._addi_shadow_maps =
                    builder.Write(rendering_data._rg_handles._addi_shadow_maps, EResourceUsage::kDSV);
                rendering_data._rg_handles._point_light_shadow_maps =
                    builder.Write(rendering_data._rg_handles._point_light_shadow_maps, EResourceUsage::kDSV);
            }
            else
            {
                builder.Read(rendering_data._rg_handles._main_light_shadow_map);
                builder.Read(rendering_data._rg_handles._addi_shadow_maps);
                builder.Read(rendering_data._rg_handles._point_light_shadow_maps);
            }
        }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            if (!data._view._render_shadow_maps || data._view._shadow_set == nullptr)
                return;
            auto *directional_map = graph.Resolve<RenderTexture>(data._rg_handles._main_light_shadow_map);
            auto *additional_map = graph.Resolve<RenderTexture>(data._rg_handles._addi_shadow_maps);
            auto *point_map = graph.Resolve<RenderTexture>(data._rg_handles._point_light_shadow_maps);
            // Even unused depth arrays retain the shader's Texture2DArray/TextureCubeArray
            // contract. Initialize the tiny fallback faces before any consumer can sample.
            const auto clear_empty = [cmd](RenderTexture *texture, bool cube)
            {
                if (!texture)
                    return;
                for (u16 face = 0u; face < (cube ? 6u : 1u); ++face)
                {
                    const u16 view = cube
                        ? texture->CalculateViewIndex(Texture::ETextureViewType::kDSV,
                            static_cast<ECubemapFace>(face + 1u), 0u, 0u)
                        : texture->CalculateViewIndex(Texture::ETextureViewType::kDSV, 0u, 0u);
                    cmd->SetRenderTarget(nullptr, texture, 0u, view);
                    cmd->ClearRenderTarget(kZFar, 0u);
                }
            };
            const auto &shadows = *data._view._shadow_set;
            if (shadows._directional._view_count == 0u)
                clear_empty(directional_map, false);
            if (shadows._additional_shadow_num == 0u)
                clear_empty(additional_map, false);
            if (shadows._point_shadow_num == 0u)
                clear_empty(point_map, true);
            for (const ShadowView &view : shadows._views)
            {
                RenderTexture *target = view._type == EShadowViewType::kDirectional ? directional_map
                    : view._type == EShadowViewType::kPoint ? point_map : additional_map;
                DrawShadowView(cmd, target, view);
            }
        });
    }


#pragma endregion

    //-------------------------------------------------------------ShadowCastPass-------------------------------------------------------------


#pragma region CubeMapGenPass
    //-------------------------------------------------------------CubeMapGenPass-------------------------------------------------------------

    CubeMapGenPass::CubeMapGenPass(Texture *src_tex, u16 size) : RenderPass("CubeMapGenPass")
    {
        Initialize(src_tex, nullptr, size);
    }

    CubeMapGenPass::CubeMapGenPass(Material *source_material, u16 size) : RenderPass("CubeMapGenPass")
    {
        Initialize(nullptr, source_material, size);
    }

    void CubeMapGenPass::Initialize(Texture *src_tex, Material *source_material, u16 size)
    {
        _cube_mesh = AssetSystem::Get().LoadSnapshot<Mesh>("Meshs/src_res/cube.alasset");
        if (_cube_mesh == nullptr)
            throw std::runtime_error("Cubemap generation requires the builtin cube mesh");
        _source_texture = src_tex != nullptr ? std::dynamic_pointer_cast<Texture>(src_tex->SharedFromThis()) : nullptr;
        _is_procedural_source = source_material != nullptr;
        _is_src_cubemap = !_is_procedural_source && src_tex->Dimension() == ETextureDimension::kCube;
        _cubemap_rect = Rect{0, 0, size, size};
        _ibl_rect = Rect{0, 0, (u16) (size / 4), (u16) (size / 4)};
        const String source_name = _is_procedural_source ? "ProceduralSky" : src_tex->Name();
        float x = 0.f, y = 0.f, z = 0.f;
        Vector3f center = {x, y, z};
        Vector3f world_up = Vector3f::kUp;
        if (!_is_src_cubemap)
        {
            _src_cubemap = RenderTexture::Create(size, source_name + "_src_cubemap", ERenderTargetFormat::kDefaultHDR,
                                                 true, true, true);
        }

        _prefilter_cubemap = RenderTexture::Create(size, source_name + "_prefilter_cubemap", ERenderTargetFormat::kDefaultHDR,
                                                   true, true, true);
        _prefilter_cubemap->_load_action = ELoadStoreAction::kNotCare;
        _radiance_map = RenderTexture::Create(size / 4, source_name + "_radiance", ERenderTargetFormat::kDefaultHDR, false);
        _radiance_map->_load_action = ELoadStoreAction::kNotCare;
        _p_gen_material = source_material != nullptr ? source_material
                                                     : Application::Get().GetRenderDefaults()->CubemapGenMaterial().get();
        if (!_is_procedural_source)
            _p_gen_material->SetTexture("env", src_tex);
        _p_filter_material = Application::Get().GetRenderDefaults()->EnvmapFilterMaterial().get();
        Matrix4x4f view, proj;
        BuildPerspectiveFovLHMatrix(proj, 90 * k2Radius, 1.0f, 0.01f, 100.f);
        //BuildPerspectiveFovLHMatrix(proj, 2.0 * atan((f32)size / ((f32)size - 0.5)), 1.0, 1.0, 100000);
        float scale = 20.0f;
        MatrixScale(_world_mat, scale, scale, scale);
        _per_obj_cb = ConstantBuffer::Create(sizeof(CBufferPerObjectData));
        _per_obj_cb->SetData(reinterpret_cast<const u8 *>(&_world_mat), sizeof(Matrix4x4f));
        Vector3f targets[] =
                {
                        {x + 1.f, y, z},//+x
                        {x - 1.f, y, z},//-x
                        {x, y + 1.f, z},//+y
                        {x, y - 1.f, z},//-y
                        {x, y, z + 1.f},//+z
                        {x, y, z - 1.f} //-z
                };
        Vector3f ups[] =
                {
                        {0.f, 1.f, 0.f}, //+x
                        {0.f, 1.f, 0.f}, //-x
                        {0.f, 0.f, -1.f},//+y
                        {0.f, 0.f, 1.f}, //-y
                        {0.f, 1.f, 0.f}, //+z
                        {0.f, 1.f, 0.f}  //-z
                };
        for (u16 i = 0; i < 6; i++)
        {
            BuildViewMatrixLookToLH(view, center, targets[i], ups[i]);
            // Environment generation stores canonical radiance, independently of the view exposure history.
            CBufferPerCameraData camera_data{};
            camera_data._pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            camera_data._pre_exposure = 1.0f;
            camera_data._MatrixVP = view * proj;
            camera_data._CameraPos = {0.0f, 0.f, 0.f, 0.f};
            _per_camera_cb[i] = ConstantBuffer::Create(sizeof(CBufferPerCameraData));
            memcpy(_per_camera_cb[i]->GetData(), &camera_data, sizeof(CBufferPerCameraData));
        }
        f32 mipmap_level = _prefilter_cubemap->MipmapLevel();
        for (f32 i = 0.0f; i < mipmap_level; i++)
        {
            u16 cur_mipmap_size = size >> (u16) i;
            _reflection_prefilter_mateirals.emplace_back(MakeRef<Material>(
                    AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/filter_irradiance.alasset").ResolveMutableSnapshot().get(), "ReflectionPrefilter"));
            _reflection_prefilter_mateirals.back()->SetFloat("_roughness", i / mipmap_level);
            _reflection_prefilter_mateirals.back()->SetFloat("_width", cur_mipmap_size);
            //_reflection_prefilter_mateirals.back()->SetTexture("SrcTex", ToWChar(src_texture_name));
            _reflection_prefilter_mateirals.back()->SetTexture("EnvMap", _src_cubemap.get());
        }
    }

    u16 CubeMapGenPass::ResolveSourcePassIndex() const
    {
        if (!_is_procedural_source) return 0u;
        auto *shader = _p_gen_material->GetActiveShader();
        if (shader == nullptr || shader->PassCount() == 0u) throw std::invalid_argument("Cubemap source material has no shader pass");
        const i16 named_pass = shader->FindPass("SkyAtmosphereCubemap");
        const u16 pass_index = named_pass >= 0 ? static_cast<u16>(named_pass) : 0u;
        const auto &depth = shader->PipelineDepthStencilState(pass_index);
        if (depth._b_depth_write || depth._depth_test_func != ECompareFunc::kAlways || depth._b_front_stencil)
            throw std::invalid_argument("Cubemap source requires a color-only pass: use SkyAtmosphereCubemap with ZTest Always, ZWrite Off and no stencil");
        return pass_index;
    }

    void CubeMapGenPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        RDG::RGHandle source = graph.Import(_is_src_cubemap ? _source_texture.get() : _src_cubemap.get());
        if (!_is_src_cubemap)
        {
            const u16 source_pass_index = ResolveSourcePassIndex();
            const auto input = graph.Import(_source_texture.get());
            const auto destination = source;
            graph.AddPass("GenCubeMap", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                if (_is_procedural_source)
                {
                    builder.Read(rendering_data._rg_handles._sky_view_lut);
                    builder.Read(rendering_data._rg_handles._environment_transmittance_lut);
                }
                else
                    builder.Read(input);
                source = builder.WriteRange(destination, EResourceUsage::kWriteRTV, 0u, 1u, 0u, 6u);
            }, [this, destination, input, source_pass_index](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                auto *dst_cubemap = pass_graph.Resolve<RenderTexture>(destination);
                if (dst_cubemap == nullptr)
                    return;
                if (_is_procedural_source && data._scene_data._environment != nullptr)
                {
                    _p_gen_material->SetTexture("_TexSkyViewLUT", pass_graph.Resolve<Texture>(data._rg_handles._sky_view_lut));
                    _p_gen_material->SetTexture("_TexTransmittanceLUT", pass_graph.Resolve<Texture>(data._rg_handles._environment_transmittance_lut));
                    _p_gen_material->SetFloat("_EnvironmentIntensity", 1.0f);
                    _p_gen_material->SetFloat("_EnvironmentRotation", 0.0f);
                    _p_gen_material->SetVector("_SkyColor", data._scene_data._environment->_sky_color);
                    _p_gen_material->SetVector("_GroundColor", data._scene_data._environment->_ground_color);
                }
                else if (!_is_procedural_source)
                    _p_gen_material->SetTexture("env", pass_graph.Resolve<Texture>(input));
                for (u16 face_index = 0u; face_index < 6u; ++face_index)
                {
                    const u16 rt_index = dst_cubemap->CalculateViewIndex(Texture::ETextureViewType::kRTV,
                                                                       static_cast<ECubemapFace>(face_index + 1u), 0u, 0u);
                    cmd->SetRenderTarget(dst_cubemap, rt_index);
                    cmd->ClearRenderTarget(Colors::kBlack);
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _per_camera_cb[face_index].get());
                    cmd->DrawMesh(_cube_mesh.get(), _p_gen_material, _per_obj_cb.get(), 0u, source_pass_index, 1u);
                }
            });
        }
        // Importing again retrieves the current version, including a CaptureJob's last face producer.
        // Both external cubemaps and generated cubemaps are explicit reads of all six base faces.
        const auto radiance = graph.Import(_radiance_map.get());
        graph.AddPass("RadianceGen", RDG::PassDesc(), [source, radiance](RDG::RenderGraphBuilder &builder)
        {
            builder.ReadRange(source, EResourceUsage::kReadSRV, 0u, 1u, 0u, 6u);
            (void)builder.WriteRange(radiance, EResourceUsage::kWriteRTV, 0u, 1u, 0u, 6u);
        }, [this, source, radiance](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            auto *source_texture = pass_graph.Resolve<Texture>(source);
            auto *radiance_map = pass_graph.Resolve<RenderTexture>(radiance);
            if (source_texture == nullptr || radiance_map == nullptr)
                return;
            _p_filter_material->SetTexture("EnvMap", source_texture);
            for (u16 face_index = 0u; face_index < 6u; ++face_index)
            {
                const u16 rt_index = radiance_map->CalculateViewIndex(Texture::ETextureViewType::kRTV,
                                                                    static_cast<ECubemapFace>(face_index + 1u), 0u, 0u);
                cmd->SetRenderTarget(radiance_map, rt_index);
                cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _per_camera_cb[face_index].get());
                cmd->DrawMesh(_cube_mesh.get(), _p_filter_material, _per_obj_cb.get());
            }
        });
        const auto prefilter = graph.Import(_prefilter_cubemap.get());
        const u32 mip_count = _prefilter_cubemap->MipmapLevel();
        graph.AddPass("EnvmapGen", RDG::PassDesc(), [source, prefilter, mip_count](RDG::RenderGraphBuilder &builder)
        {
            builder.ReadRange(source, EResourceUsage::kReadSRV, 0u, 1u, 0u, 6u);
            (void)builder.WriteRange(prefilter, EResourceUsage::kWriteRTV, 0u, mip_count, 0u, 6u);
        }, [this, source, prefilter, mip_count](RDG::RenderGraph &pass_graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            auto *source_texture = pass_graph.Resolve<Texture>(source);
            auto *prefilter_map = pass_graph.Resolve<RenderTexture>(prefilter);
            if (source_texture == nullptr || prefilter_map == nullptr)
                return;
            for (u16 face_index = 0u; face_index < 6u; ++face_index)
            {
                for (u16 mip_index = 0u; mip_index < mip_count; ++mip_index)
                {
                    auto *material = _reflection_prefilter_mateirals[mip_index].get();
                    material->SetTexture("EnvMap", source_texture);
                    const u16 rt_index = prefilter_map->CalculateViewIndex(Texture::ETextureViewType::kRTV,
                                                                         static_cast<ECubemapFace>(face_index + 1u), mip_index, 0u);
                    cmd->SetRenderTarget(prefilter_map, rt_index);
                    cmd->SetViewport(Rect{0, 0, static_cast<u16>(std::max<u32>(1u, prefilter_map->Width() >> mip_index)),
                                          static_cast<u16>(std::max<u32>(1u, prefilter_map->Height() >> mip_index))});
                    cmd->SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _per_camera_cb[face_index].get());
                    cmd->DrawMesh(_cube_mesh.get(), material, _per_obj_cb.get(), 0u, 1u, 1u);
                }
            }
        });
        if (!_is_src_cubemap)
            rendering_data._rg_handles._environment_sky = source;
    }

#pragma endregion

#pragma region DeferredGeometryPass
    //-------------------------------------------------------------CubeMapGenPass-------------------------------------------------------------

    //-------------------------------------------------------------DeferedGeometryPass-------------------------------------------------------------
    DeferredGeometryPass::DeferredGeometryPass() : RenderPass("DeferedGeometryPass")
    {
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeGbuffer) + 25u);
    }

    void Ailu::Render::DeferredGeometryPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        // Same raster sample, depth test and alpha test as the GBuffer; zero means no supported surface.
        TextureDesc identity_desc(rendering_data._view._width, rendering_data._view._height, ERenderTargetFormat::kRFloat);
        identity_desc._format = EALGFormat::kALGFormatR32_UINT;
        rendering_data._rg_handles._surface_primitive = graph.CreateResource(identity_desc, "_SurfacePrimitiveIdentity");
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      { 
                          rendering_data._rg_handles._gbuffers[0] = builder.Write(rendering_data._rg_handles._gbuffers[0]);
                          rendering_data._rg_handles._gbuffers[1] = builder.Write(rendering_data._rg_handles._gbuffers[1]);
                          rendering_data._rg_handles._gbuffers[2] = builder.Write(rendering_data._rg_handles._gbuffers[2]);
                          rendering_data._rg_handles._gbuffers[3] = builder.Write(rendering_data._rg_handles._gbuffers[3]);
                          rendering_data._rg_handles._surface_primitive = builder.Write(rendering_data._rg_handles._surface_primitive);
                          rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target,EResourceUsage::kDSV);
                          if (rendering_data._rg_handles._environment_sh.IsValid())
                              builder.Read(rendering_data._rg_handles._environment_sh);
                      },
                      [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                      {
                          const auto *env=rendering_data._scene_data._environment;
                          if(env && env->_clouds._cloud_aware_diffuse_sh && rendering_data._rg_handles._environment_sh.IsValid())
                              cmd->SetGlobalBuffer("g_environment_sh",graph.Resolve<GPUBuffer>(rendering_data._rg_handles._environment_sh));
                          auto targets = rendering_data._rg_handles._gbuffers;
                          targets.push_back(rendering_data._rg_handles._surface_primitive);
                          cmd->SetRenderTarget(rendering_data._rg_handles._surface_primitive);
                          cmd->ClearRenderTarget(Colors::kBlack);
                          cmd->SetRenderTargets(targets, rendering_data._rg_handles._depth_target);
                        cmd->ClearRenderTarget(kZFar, 0u);
                        ScratchScope scratch(GetThreadScratchAllocator());
                        ScratchVector<QueuedDrawItem> draw_items(scratch.Resource());
                        for (auto &it: *rendering_data._view._cull_results)
                        {
                            auto &[queue, objs] = it;
                            if (queue >= Shader::kRenderQueueTransparent)
                                break;
                            for (auto &obj: objs)
                            {
                                draw_items.emplace_back(MakeQueuedDrawItem(queue, obj, obj._material, 0u));
                            }
                        }
                        EmitQueuedDraws(cmd, draw_items);
                      });
    }

#pragma endregion

#pragma region DeferedLightingPass
    //-------------------------------------------------------------DeferedGeometryPass-------------------------------------------------------------

    //-------------------------------------------------------------DeferedLightingPass-------------------------------------------------------------
    DeferredLightingPass::DeferredLightingPass() : RenderPass("DeferredLightingPass")
    {
        _p_lighting_material = MakeRef<Material>(
                AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/deferred_lighting.alasset").ResolveMutableSnapshot().get(), "DeferedGbufferLighting");
        _p_lighting_material->EnableKeyword("STATIC_DIFFUSE_PROBE_GPU");
        _brdf_lut = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/ibl_brdf_lut.alasset");
        TextureDesc shadow_desc(1u, 1u, ERenderTargetFormat::kShadowMap);
        shadow_desc._array_size = 1u;
        shadow_desc._dimension = ETextureDimension::kTex2DArray;
        _dummy_main_light_shadow_map = RenderTexture::Create(shadow_desc, "_DummyMainLightShadowMap");
        _dummy_add_light_shadow_maps = RenderTexture::Create(shadow_desc, "_DummyAddLightShadowMaps");
        shadow_desc._dimension = ETextureDimension::kCubeArray;
        _dummy_point_light_shadow_map = RenderTexture::Create(shadow_desc, "_DummyPointLightShadowMap");

        BufferDesc surfel_desc;
        surfel_desc._target = EGPUBufferTarget::kStructured;
        surfel_desc._element_size = sizeof(Surfel);
        surfel_desc._element_num = 1u;
        surfel_desc._size = sizeof(Surfel);
        surfel_desc._is_readable = false;
        surfel_desc._is_random_write = false;
        surfel_desc._is_create_srv = true;
        surfel_desc._is_create_uav = false;
        _dummy_surfel_buffer = GPUBuffer::CreateSync(surfel_desc, "_DummySurfelBuffer");
        if (_dummy_surfel_buffer != nullptr)
        {
            const Surfel zero_surfel{};
            _dummy_surfel_buffer->SetPersistentData(reinterpret_cast<const u8 *>(&zero_surfel), sizeof(zero_surfel));
        }

        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeDeferedLighting) + 25u);
    }

    void Ailu::Render::DeferredLightingPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        // Exactly the opaque list consumed by DeferredGeometryPass, before instancing batches.
        // A view with no visible, tagged snow compiles/runs the ordinary lighting variant.
        // Recompute each view (including probe/camera) rather than retaining scene-global state.
        static const String snow_keyword = "AL_SNOW_OPTICS";
        static const String crystal_keyword = "AL_SNOW_GLINT";
        // Priority 0: normal; 1: original snow optics; 2: crystalline snow.
        // The GLINT lighting variant decodes both snow tags in mixed views,
        // while an optics-only view executes the original V2 shader.
        const u8 snow_variant = [&]() -> u8
        {
            if (rendering_data._view._cull_results == nullptr)
                return 0u;
            u8 mode = 0u;
            Material *previous = nullptr;
            for (const auto &[queue, objects] : *rendering_data._view._cull_results)
            {
                if (queue >= Shader::kRenderQueueTransparent)
                    break;
                for (const auto &object : objects)
                {
                    Material *material = object._material;
                    if (material == nullptr || material == previous)
                        continue;
                    previous = material;
                    const auto *shader = material->GetActiveShader();
                    if (shader == nullptr)
                        continue;
                    const auto &keywords = material->SavedKeyworkds();
                    if (keywords.contains(crystal_keyword) && shader->IsKeywordValid(0u, crystal_keyword) &&
                        material->GetFloat("_SnowSurfaceOptics") >= 0.5f)
                        return 2u;
                    if (mode == 0u && keywords.contains(snow_keyword) && shader->IsKeywordValid(0u, snow_keyword) &&
                        material->GetFloat("_SnowSurfaceOptics") >= 0.5f)
                        mode = 1u;
                }
            }
            return mode;
        }();
        static const bool surface_cloud_shadows_enabled = []
        {
            const char *setting = std::getenv("AILU_CLOUD_SURFACE_SHADOWS");
            return setting == nullptr || std::string_view(setting) != "0";
        }();
        const auto *env = rendering_data._scene_data._environment;
        const bool m4_surface_enabled = !env || env->_is_texture_source || env->_clouds._m4_surface_shadow;
        const auto cloud_solar_atlas = surface_cloud_shadows_enabled && m4_surface_enabled
            ? rendering_data._rg_handles._fog_cloud_solar_atlas : FogCloudSolarAtlas{};
        // Only skip background when a sky producer is scheduled and resources are defined.
        // Unknown/custom GBuffer writers retain the original full-screen pass.
        const bool sky_resources_valid = env != nullptr && (env->_is_texture_source ?
            rendering_data._rg_handles._environment_sky.IsValid() && rendering_data._rg_handles._environment_background.IsValid() :
            rendering_data._rg_handles._camera_sky_view_lut.IsValid() && rendering_data._rg_handles._environment_transmittance_lut.IsValid());
        RHI::TextureDesc depth_desc;
        const bool stencil_target = graph.GetPhysicalTextureDesc(rendering_data._rg_handles._depth_target, depth_desc) &&
            RHI::HasAnyFlags(RHI::GetFormatInfo(depth_desc._format)._aspects, RHI::EFormatAspect::kStencil);
        // Profiling escape hatch: both candidates run in the same executable and scene.
        static const bool stencil_mask_enabled = []
        {
            const char *value = std::getenv("AILU_DEFERRED_STENCIL");
            return value == nullptr || std::string_view(value) != "0";
        }();
        const bool stencil_mask = stencil_mask_enabled && _sky_mask && sky_resources_valid && stencil_target && [&]()
        {
            if (rendering_data._view._cull_results == nullptr)
                return false;
            Material *previous = nullptr;
            for (const auto &[queue, objects] : *rendering_data._view._cull_results)
            {
                if (queue >= Shader::kRenderQueueTransparent)
                    break;
                for (const auto &object : objects)
                {
                    auto *material = object._material;
                    if (material == nullptr || material == previous)
                        continue;
                    previous = material;
                    const auto *shader = material->GetActiveShader();
                    if (shader == nullptr || shader->PassCount() == 0)
                        return false;
                    const auto &stencil = shader->PipelineDepthStencilState(0u);
                    if (!stencil._b_front_stencil || stencil._stencil_ref_value == 0 ||
                        stencil._stencil_test_func != ECompareFunc::kAlways || stencil._stencil_test_pass_op != EStencilOp::kReplace)
                        return false;
                }
            }
            return true;
        }();
        const bool use_shadow_maps = rendering_data._view._shadow_set != nullptr;
        const auto &surfel_lighting = rendering_data._rg_handles._surfel_lighting;
        Ref<GPUBuffer> surfel_buffer = surfel_lighting._buffer;
        u32 surfel_count = surfel_lighting._surfel_count;
        RDG::RGHandle surfel_buffer_handle = surfel_lighting._buffer_handle;
        if (surfel_buffer == nullptr || !surfel_buffer_handle.IsValid() || surfel_count == 0u)
        {
            surfel_buffer = _dummy_surfel_buffer;
            surfel_count = 0u;
            surfel_buffer_handle = surfel_buffer != nullptr ? graph.Import(surfel_buffer.get()) : RDG::RGHandle{};
        }

        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      { 
                          builder.Read(rendering_data._rg_handles._gbuffers[0]);
                          builder.Read(rendering_data._rg_handles._gbuffers[1]);
                          builder.Read(rendering_data._rg_handles._gbuffers[2]);
                          builder.Read(rendering_data._rg_handles._gbuffers[3]);
                          builder.Read(rendering_data._rg_handles._depth_target, stencil_mask ?
                              EResourceUsage::kReadSRV | EResourceUsage::kReadDSV : EResourceUsage::kReadSRV);
                          if (cloud_solar_atlas._texture.IsValid())
                              builder.Read(cloud_solar_atlas._texture, EResourceUsage::kReadSRV);
                          if (rendering_data._rg_handles._environment_transmittance_lut.IsValid())
                              builder.Read(rendering_data._rg_handles._environment_transmittance_lut);
                          if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                              builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                          if (use_shadow_maps)
                          {
                              builder.Read(rendering_data._rg_handles._main_light_shadow_map);
                              builder.Read(rendering_data._rg_handles._addi_shadow_maps);
                              builder.Read(rendering_data._rg_handles._point_light_shadow_maps);
                          }
                          if (rendering_data._rg_handles._ao_tex.IsValid())
                              builder.Read(rendering_data._rg_handles._ao_tex);
                          builder.Read(rendering_data._rg_handles._raster_area_lights, EResourceUsage::kReadSRV);
                          builder.Read(rendering_data._rg_handles._environment_diffuse);
                          builder.Read(rendering_data._rg_handles._environment_specular);
                          if (rendering_data._rg_handles._ddgi_lighting._irradiance_atlas_handle.IsValid())
                              builder.Read(rendering_data._rg_handles._ddgi_lighting._irradiance_atlas_handle);
                          if (rendering_data._rg_handles._ddgi_lighting._distance_atlas_handle.IsValid())
                              builder.Read(rendering_data._rg_handles._ddgi_lighting._distance_atlas_handle);
                          if (rendering_data._rg_handles._ddgi_lighting._probe_data_handle.IsValid())
                              builder.Read(rendering_data._rg_handles._ddgi_lighting._probe_data_handle);
                          if (surfel_buffer_handle.IsValid())
                              builder.Read(surfel_buffer_handle, EResourceUsage::kReadSRV);
                          rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                      },
                          [this, surfel_buffer_handle, surfel_count, cloud_solar_atlas, snow_variant, stencil_mask](RDG::RenderGraph &graph,
                                 CommandBuffer *cmd,
                                 const RenderPassContext &data)
                      {
                            // Change the material before binding/recording. DrawFullScreenQuad captures the variant state.
                            if (snow_variant == 2u)
                            {
                                _p_lighting_material->DisableKeyword("AL_SNOW_OPTICS");
                                _p_lighting_material->EnableKeyword("AL_SNOW_GLINT");
                            }
                            else
                            {
                                _p_lighting_material->DisableKeyword("AL_SNOW_GLINT");
                                if (snow_variant == 1u)
                                    _p_lighting_material->EnableKeyword("AL_SNOW_OPTICS");
                                else
                                    _p_lighting_material->DisableKeyword("AL_SNOW_OPTICS");
                            }
                            _p_lighting_material->SetInt("_override_background", data._view._request._override_background ? 1 : 0);
                            _p_lighting_material->SetInt("_SkipSpecularIBL", data._rg_handles._ssr_active ? 1 : 0);
                            _p_lighting_material->SetVector("_background_color", data._view._request._background_color);
                            _p_lighting_material->SetTexture("_GBuffer0", graph.Resolve<Texture>(data._rg_handles._gbuffers[0]));
                            _p_lighting_material->SetTexture("_GBuffer1", graph.Resolve<Texture>(data._rg_handles._gbuffers[1]));
                            _p_lighting_material->SetTexture("_GBuffer2", graph.Resolve<Texture>(data._rg_handles._gbuffers[2]));
                            _p_lighting_material->SetTexture("_GBuffer3", graph.Resolve<Texture>(data._rg_handles._gbuffers[3]));
                            _p_lighting_material->SetTexture("_CameraDepthTexture", graph.Resolve<Texture>(data._rg_handles._depth_target));
                            auto *cloud_atlas_texture = cloud_solar_atlas._texture.IsValid()
                                ? graph.Resolve<Texture>(cloud_solar_atlas._texture) : nullptr;
                            const bool use_cloud_atlas = cloud_atlas_texture && cloud_atlas_texture->IsReady();
                            _p_lighting_material->SetTexture("_SurfaceCloudSolarAtlas",
                                                             use_cloud_atlas ? cloud_atlas_texture : Texture::s_p_default_white);
                            _p_lighting_material->SetVector("_SurfaceCloudAtlasU", cloud_solar_atlas._world_to_u);
                            _p_lighting_material->SetVector("_SurfaceCloudAtlasV", cloud_solar_atlas._world_to_v);
                            _p_lighting_material->SetVector("_SurfaceCloudAtlasBounds",
                                Vector4f(cloud_solar_atlas._receiver_top, use_cloud_atlas ? 1.0f : 0.0f, 0.0f, 0.0f));
                            if (data._view._shadow_set != nullptr)
                            {
                                _p_lighting_material->SetTexture("_MainLightShadowMap",
                                                                  graph.Resolve<Texture>(data._rg_handles._main_light_shadow_map));
                                _p_lighting_material->SetTexture("_AddLightShadowMaps",
                                                                  graph.Resolve<Texture>(data._rg_handles._addi_shadow_maps));
                                _p_lighting_material->SetTexture("_PointLightShadowMaps",
                                                                  graph.Resolve<Texture>(data._rg_handles._point_light_shadow_maps));
                            }
                            else
                            {
                                _p_lighting_material->SetTexture("_MainLightShadowMap",
                                                                  _dummy_main_light_shadow_map.get());
                                _p_lighting_material->SetTexture("_AddLightShadowMaps",
                                                                  _dummy_add_light_shadow_maps.get());
                                _p_lighting_material->SetTexture("_PointLightShadowMaps",
                                                                  _dummy_point_light_shadow_map.get());
                            }
                            _p_lighting_material->SetTexture("IBLLut", _brdf_lut.get());
                            _p_lighting_material->SetTexture("RadianceTex",
                                                              graph.Resolve<Texture>(data._rg_handles._environment_diffuse));
                            _p_lighting_material->SetTexture("PrefilterEnvTex",
                                                              graph.Resolve<Texture>(data._rg_handles._environment_specular));
                            auto *occlusion_tex = data._rg_handles._ao_tex.IsValid()
                                ? graph.Resolve<Texture>(data._rg_handles._ao_tex) : nullptr;
                            _p_lighting_material->SetTexture("_OcclusionTex", occlusion_tex ? occlusion_tex : Texture::s_p_default_white);
                            Texture *ddgi_atlas = data._rg_handles._ddgi_lighting._irradiance_atlas_handle.IsValid()
                                ? graph.Resolve<Texture>(data._rg_handles._ddgi_lighting._irradiance_atlas_handle) : nullptr;
                            Texture *ddgi_distance_atlas = data._rg_handles._ddgi_lighting._distance_atlas_handle.IsValid()
                                ? graph.Resolve<Texture>(data._rg_handles._ddgi_lighting._distance_atlas_handle) : nullptr;
                            BindDDGILighting(_p_lighting_material.get(), data, ddgi_atlas, ddgi_distance_atlas);
                            GPUBuffer *ddgi_probe_data = data._rg_handles._ddgi_lighting._probe_data_handle.IsValid()
                                ? graph.Resolve<GPUBuffer>(data._rg_handles._ddgi_lighting._probe_data_handle) : nullptr;
                            _p_lighting_material->SetBuffer("_DDGI_ProbeData", ddgi_probe_data);
                            GPUBuffer *surfel_data = surfel_buffer_handle.IsValid()
                                ? graph.Resolve<GPUBuffer>(surfel_buffer_handle) : _dummy_surfel_buffer.get();
                            _p_lighting_material->SetBuffer("_SurfelBuffer", surfel_data);
                            _p_lighting_material->SetInt("_SurfelCount", static_cast<i32>(surfel_count));
                            cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kNotCare);
                            const auto *shader = _p_lighting_material->GetActiveShader();
                            const bool mask_ready = stencil_mask && shader && shader->PassCount() > 1 &&
                                shader->GetVariantState(1u, _p_lighting_material->ActiveVariantHash(1u)) == EShaderVariantState::kReady;
                            if (mask_ready)
                            {
                                // Every untouched background pixel has a defined HDR value even on a cold sky PSO.
                                cmd->SetRenderTargetReadOnlyDepth(data._rg_handles._color_target, data._rg_handles._depth_target);
                                cmd->ClearRenderTarget(Colors::kBlack);
                                cmd->DrawFullScreenQuad(_p_lighting_material.get(), 1u);
                            }
                            else
                            {
                                cmd->SetRenderTarget(data._rg_handles._color_target);
                                cmd->DrawFullScreenQuad(_p_lighting_material.get());
                            }
                      }
        );
    }
#pragma endregion
    //-------------------------------------------------------------DeferedLightingPass-------------------------------------------------------------

#pragma region SkyPass
    //-------------------------------------------------------------SkyboxPass-------------------------------------------------------------
    SkyPass::SkyPass() : RenderPass("SkyPass")
    {
        _p_skybox_material = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/skybox.alasset").ResolveMutableSnapshot().get(), "Skybox");
        _p_procedural_material = _p_skybox_material;
        // SkyPass is constructed on the owner; the Material retains the concrete Shader for later recording.
        const auto texture_sky_shader = AssetSystem::Get().LoadSnapshot<Shader>("engine://Shaders/hlsl/texture_sky.alasset");
        _p_texture_material = MakeRef<Material>(texture_sky_shader.get(), "TextureSky");
        _p_skybox_material->SetCullMode(ECullMode::kFront);
        _p_texture_material->SetCullMode(ECullMode::kFront);
        Matrix4x4f world_mat;
        MatrixScale(world_mat, 1000000.f, 1000000.f, 1000000.f);
        _p_cbuffer = ConstantBuffer::Create(sizeof(CBufferPerObjectData));
        _p_cbuffer->SetData(reinterpret_cast<u8 *>(&world_mat), sizeof(Matrix4x4f));
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kBeforeSkybox) + 25u);
    }

    bool SkyPass::CanRenderBackground(const RenderPassContext &data) const
    {
        const auto *env = data._scene_data._environment;
        if (env == nullptr || !env->_render_sky || !Mesh::s_sphere.lock())
            return false;
        const auto &material = env->_is_texture_source ? _p_texture_material : _p_skybox_material;
        const auto *shader = material ? material->GetActiveShader() : nullptr;
        return shader && shader->PassCount() > 0 &&
            shader->GetVariantState(0u, material->ActiveVariantHash(0u)) == EShaderVariantState::kReady;
    }

    void Ailu::Render::SkyPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (rendering_data._scene_data._environment == nullptr || !rendering_data._scene_data._environment->_render_sky)
            return;
        if (rendering_data._scene_data._environment != nullptr && rendering_data._scene_data._environment->_is_texture_source)
        {
            graph.AddPass("DrawTextureSky", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(rendering_data._rg_handles._environment_sky);
                builder.Read(rendering_data._rg_handles._environment_background);
                if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                    builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                if (!_is_clear)
                {
                    builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                    builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                }
                rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
            }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                _p_texture_material->SetTexture("_EnvironmentSky", graph.Resolve<Texture>(data._rg_handles._environment_sky));
                _p_texture_material->SetTexture("_EnvironmentBackground",
                    graph.Resolve<Texture>(data._rg_handles._environment_background));
                _p_texture_material->SetInt("_UseSeparateBackground",
                    data._scene_data._environment->_background_latlong != nullptr);
                _p_texture_material->SetFloat("_EnvironmentIntensity", data._scene_data._environment->_intensity);
                _p_texture_material->SetFloat("_EnvironmentRotation", data._scene_data._environment->_rotation);
                cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, _is_clear ? ELoadStoreAction::kClear : ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, _is_clear ? ELoadStoreAction::kClear : ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data._rg_handles._color_target, data._rg_handles._depth_target);
                if (_is_clear)
                {
                    cmd->ClearRenderTarget(Colors::kBlack);
                    cmd->ClearRenderTarget(kZFar, 0u);
                }
                cmd->DrawMesh(Mesh::s_sphere.lock().get(), _p_texture_material.get(), _p_cbuffer.get(), 0, 1);
            });
            return;
        }
        graph.AddPass("DrawSkyBox", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      { 
                          builder.Read(rendering_data._rg_handles._camera_sky_view_lut);
                          builder.Read(rendering_data._rg_handles._environment_transmittance_lut);
                          if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                              builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                          if (!_is_clear)
                          {
                              builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                              builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                          }
                          rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                          rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target,EResourceUsage::kDSV);
                      }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                      {
                        _p_skybox_material->SetTexture(
                            "_TexSkyViewLUT", graph.Resolve<RenderTexture>(rendering_data._rg_handles._camera_sky_view_lut));
                        _p_skybox_material->SetTexture("_TexTransmittanceLUT",
                                                       graph.Resolve<Texture>(rendering_data._rg_handles._environment_transmittance_lut));
                        _p_skybox_material->SetFloat("_EnvironmentIntensity", rendering_data._scene_data._environment->_intensity);
                        _p_skybox_material->SetFloat("_EnvironmentRotation", rendering_data._scene_data._environment->_rotation);
                        _p_skybox_material->SetVector("_SkyColor", rendering_data._scene_data._environment->_sky_color);
                        _p_skybox_material->SetVector("_GroundColor", rendering_data._scene_data._environment->_ground_color);
                        cmd->SetRenderTargetLoadAction(rendering_data._rg_handles._color_target, _is_clear ? ELoadStoreAction::kClear : ELoadStoreAction::kLoad);
                        cmd->SetRenderTargetLoadAction(rendering_data._rg_handles._depth_target, _is_clear ? ELoadStoreAction::kClear : ELoadStoreAction::kLoad);
                        cmd->SetRenderTarget(rendering_data._rg_handles._color_target, rendering_data._rg_handles._depth_target);
                        if (_is_clear)
                        {
                            cmd->ClearRenderTarget(Colors::kBlack);
                            cmd->ClearRenderTarget(kZFar, 0u);
                        }
                        if (auto sphere_mesh = Mesh::s_sphere.lock())
                            cmd->DrawMesh(sphere_mesh.get(), _p_skybox_material.get(), _p_cbuffer.get(), 0, 1);
        });
    }
#pragma endregion
    //-------------------------------------------------------------SkyPass-------------------------------------------------------------

#pragma region GizmoPass
    //-------------------------------------------------------------GizmoPass-------------------------------------------------------------
    GizmoPass::GizmoPass() : RenderPass("GizmoPass")
    {
        _event = ERenderPassEvent::kAfterPostprocess;
    }
    static void GetScreenAxis(const RenderPassContext &rendering_data, Vector4f *out)
    {
        auto &cam = rendering_data._view._camera;
        const static f32 s_axis_length = 34.f;
        const static f32 s_axis_margin = 58.f;
        Vector2f origin((f32) rendering_data._view._width - s_axis_margin, (f32) rendering_data._view._height - s_axis_margin);

        auto GetAxisEnd = [&](const Vector3f &world_axis)
        {
            Vector2f axis_dir(DotProduct(world_axis, cam->Right()), DotProduct(world_axis, cam->Up()));
            return origin + axis_dir * s_axis_length;
        };

        Vector2f y_axis_end = GetAxisEnd(Vector3f::kUp);
        Vector2f x_axis_end = GetAxisEnd(Vector3f::kRight);
        Vector2f z_axis_end = GetAxisEnd(Vector3f::kForward);
        out[0] = Vector4f(origin.x, origin.y, y_axis_end.x, y_axis_end.y);
        out[1] = Vector4f(origin.x, origin.y, x_axis_end.x, x_axis_end.y);
        out[2] = Vector4f(origin.x, origin.y, z_axis_end.x, z_axis_end.y);
    }

    static Matrix4x4f GetGridPlaneMatrix(const RenderPassContext &rendering_data)
    {
        Matrix4x4f scale = MatrixScale(1000.0f, 1000.0f, 1000.0f);
        if (rendering_data._view._camera == nullptr || rendering_data._view._camera->Type() != ECameraType::kOrthographic)
            return scale;

        Vector3f forward = rendering_data._view._camera->Forward();
        Vector3f abs_forward(std::abs(forward.x), std::abs(forward.y), std::abs(forward.z));
        Vector3f grid_position = rendering_data._view._camera->Position() + forward * std::max(1.0f, rendering_data._view._camera->Near() + 0.01f);
        if (abs_forward.x >= abs_forward.y && abs_forward.x >= abs_forward.z)
            return scale * MatrixRotationZ(k2Radius * 90.0f) * MatrixTranslation(grid_position);
        if (abs_forward.z >= abs_forward.x && abs_forward.z >= abs_forward.y)
            return scale * MatrixRotationX(k2Radius * 90.0f) * MatrixTranslation(grid_position);
        return scale * MatrixTranslation(grid_position);
    }

    static bool Is2DGridCamera(const RenderPassContext &rendering_data)
    {
        return rendering_data._view._camera != nullptr && rendering_data._view._camera->Type() == ECameraType::kOrthographic;
    }

    static void SetGridPlaneAxisMode(Material *material, const RenderPassContext &rendering_data)
    {
        if (material == nullptr)
            return;

        f32 axis_mode = 0.0f;// XZ
        if (Is2DGridCamera(rendering_data))
        {
            Vector3f forward = rendering_data._view._camera->Forward();
            Vector3f abs_forward(std::abs(forward.x), std::abs(forward.y), std::abs(forward.z));
            if (abs_forward.z >= abs_forward.x && abs_forward.z >= abs_forward.y)
                axis_mode = 1.0f;// XY
            else if (abs_forward.x >= abs_forward.y && abs_forward.x >= abs_forward.z)
                axis_mode = 2.0f;// YZ
        }
        material->SetVector("_grid_axis_mode", Vector4f(axis_mode, 0.0f, 0.0f, 0.0f));
    }
    using SceneManagement::SceneMgr;

    void Ailu::Render::GizmoPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        auto mat_point_light = _billboard_materials._point_light;
        auto mat_directional_light = _billboard_materials._directional_light;
        auto mat_spot_light = _billboard_materials._spot_light;
        auto mat_area_light = _billboard_materials._area_light;
        auto mat_camera = _billboard_materials._camera;
        auto mat_gird_plane = Application::Get().GetRenderDefaults()->GridMaterial();
        auto mat_lightprobe = _billboard_materials._light_probe;
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                { 
                    // Gizmo 叠加在后处理结果之上，不再读写场景颜色。
                    if (rendering_data._rg_handles._volumetric_fog_accum.IsValid())
                    {
                        builder.Read(rendering_data._rg_handles._volumetric_fog_accum, EResourceUsage::kReadSRV);
                        if (rendering_data._rg_handles._environment_transmittance_lut.IsValid())
                            builder.Read(rendering_data._rg_handles._environment_transmittance_lut, EResourceUsage::kReadSRV);
                    }
                if (rendering_data._rg_handles._atmosphere_l.IsValid()) {
                    builder.Read(rendering_data._rg_handles._atmosphere_l);
                    builder.Read(rendering_data._rg_handles._atmosphere_t);
                }
                    RDG::RGHandle &color_target = rendering_data.FinalColorHandle();
                    builder.Read(color_target, EResourceUsage::kWriteRTV);
                    builder.Read(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                    color_target = builder.Write(color_target);
                    rendering_data.FinalDepthHandle() = builder.Write(rendering_data.FinalDepthHandle(),EResourceUsage::kDSV);
                }, [this, mat_point_light, mat_directional_light, mat_spot_light, mat_area_light, mat_camera, mat_lightprobe, mat_gird_plane]
                (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                {
                    Vector4f axis[3];
                    if (rendering_data._rg_handles._volumetric_fog_accum.IsValid())
                        cmd->SetGlobalTexture("_VolumetricFogAccum", graph.Resolve<Texture>(rendering_data._rg_handles._volumetric_fog_accum));
                if (rendering_data._rg_handles._atmosphere_l.IsValid()) {
                    cmd->SetGlobalTexture("_AtmosphereL",graph.Resolve<Texture>(rendering_data._rg_handles._atmosphere_l));
                    cmd->SetGlobalTexture("_AtmosphereT",graph.Resolve<Texture>(rendering_data._rg_handles._atmosphere_t));
                }
                    GetScreenAxis(rendering_data, axis);
                    Gizmo::DrawLine(axis[0].xy, axis[0].zw, Colors::kGreen);
                    Gizmo::DrawLine(axis[1].xy, axis[1].zw, Colors::kRed);
                    Gizmo::DrawLine(axis[2].xy, axis[2].zw, Colors::kBlue);
                    bool is_2d_grid = Is2DGridCamera(rendering_data);
                    cmd->SetRenderTargetLoadAction(rendering_data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTargetLoadAction(rendering_data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                    if (is_2d_grid)
                        cmd->SetRenderTarget(rendering_data.FinalColorHandle());
                    else
                        cmd->SetRenderTarget(rendering_data.FinalColorHandle(), rendering_data.FinalDepthHandle());

                    const auto color_request = graph.GetTextureCreateDesc(rendering_data.FinalColorHandle());
                    const auto &color_desc = color_request._key._resource;
                    cmd->SetViewport(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));
                    cmd->SetScissorRect(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));

                    Matrix4x4f grid_plane_pos = GetGridPlaneMatrix(rendering_data);
                    SetGridPlaneAxisMode(mat_gird_plane.get(), rendering_data);
                    const i16 grid_pass_index = is_2d_grid ? mat_gird_plane->GetActiveShader()->FindPass("plane_grid_2d") : 0;
                    if (grid_pass_index < 0)
                        throw std::invalid_argument("2D grid requires the color-only plane_grid_2d pass");
                    cmd->DrawMesh(Mesh::s_plane.lock().get(), mat_gird_plane.get(), grid_plane_pos, 0, static_cast<u16>(grid_pass_index), 1);
                    if (is_2d_grid)
                        cmd->SetRenderTarget(rendering_data.FinalColorHandle(), rendering_data.FinalDepthHandle());
                    u16 entity_index = 0;
                    for (auto &light_comp: rendering_data._scene_data._scene->GetRegister().View<ECS::LightComponent>())
                    {
                        const auto &t = rendering_data._scene_data._scene->GetRegister().GetComponent<ECS::LightComponent, ECS::TransformComponent>(entity_index++);
                        auto world_pos = t->GetPosition();
                        auto m = MatrixTranslation(world_pos);
                        f32 scale = 2.0f;
                        m = MatrixScale(scale, scale, scale) * m;
                        switch (light_comp._type)
                        {
                            case ECS::ELightType::kDirectional:
                            {
                                cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_directional_light.get(), m);
                            }
                            break;
                            case ECS::ELightType::kPoint:
                            {
                                cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_point_light.get(), m);
                            }
                            break;
                            case ECS::ELightType::kSpot:
                            {
                                cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_spot_light.get(), m);
                            }
                            break;
                            case ECS::ELightType::kArea:
                            {
                                cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_area_light.get(), m);
                            }
                            break;
                        }
                    }
                    entity_index = 0;
                    for (auto &light_comp: rendering_data._scene_data._scene->GetRegister().View<ECS::CLightProbe>())
                    {
                        const auto &t = rendering_data._scene_data._scene->GetRegister().GetComponent<ECS::CLightProbe, ECS::TransformComponent>(entity_index++);
                        auto world_pos = t->GetPosition();
                        auto m = MatrixTranslation(world_pos);
                        f32 scale = 2.0f;
                        m = MatrixScale(scale, scale, scale) * m;
                        cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_lightprobe.get(), m);
                    }
                    entity_index = 0;
                    for (auto &light_comp: rendering_data._scene_data._scene->GetRegister().View<ECS::CCamera>())
                    {
                        const auto &t = rendering_data._scene_data._scene->GetRegister().GetComponent<ECS::CCamera, ECS::TransformComponent>(entity_index++);
                        auto world_pos = t->GetPosition();
                        auto m = MatrixTranslation(world_pos);
                        f32 scale = 2.0f;
                        m = MatrixScale(scale, scale, scale) * m;
                        cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_camera.get(), m);
                    }
                    Gizmo::Submit(cmd, &rendering_data); 
                });
    }

#pragma endregion
//-------------------------------------------------------------GizmoPass-------------------------------------------------------------

//-------------------------------------------------------------CopyColorPass-------------------------------------------------------------
#pragma region CopyColorPass
    CopyColorPass::CopyColorPass() : RenderPass("CopyColor")
    {
        _event = ERenderPassEvent::kAfterTransparent;
    }
    CopyColorPass::~CopyColorPass()
    {
    }
    void Ailu::Render::CopyColorPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
        { 
            builder.Read(rendering_data._rg_handles._color_target);
            rendering_data._rg_handles._color_tex = builder.Write(rendering_data._rg_handles._color_tex);
        }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        { 
            cmd->Blit(data._rg_handles._color_target, data._rg_handles._color_tex);
        });
    }
#pragma endregion

#pragma region CopyDepthPass
    //-------------------------------------------------------------CopyColorPass-------------------------------------------------------------

    //-------------------------------------------------------------CopyDepthPass-------------------------------------------------------------
    CopyDepthPass::CopyDepthPass() : RenderPass("CopyDepthPass")
    {
        _event = ERenderPassEvent::kAfterGbuffer;
    }
    CopyDepthPass::~CopyDepthPass()
    {
    }
    void Ailu::Render::CopyDepthPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
        { 
            builder.Read(rendering_data._rg_handles._depth_target);
            rendering_data._rg_handles._depth_tex = builder.Write(rendering_data._rg_handles._depth_tex);
        }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        { 
            cmd->Blit(data._rg_handles._depth_target, data._rg_handles._depth_tex); 
        });
    }
#pragma endregion
//-------------------------------------------------------------CopyDepthPass-------------------------------------------------------------

//-------------------------------------------------------------WireFramePass-------------------------------------------------------------
#pragma region WireFramePass
    WireFramePass::WireFramePass() : RenderPass("WireFramePass")
    {

        _event = ERenderPassEvent::kAfterPostprocess;
    }
    WireFramePass::~WireFramePass()
    {
    }
    void Ailu::Render::WireFramePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      { 
                    builder.Read(rendering_data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                    builder.Read(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                    rendering_data.FinalColorHandle() = builder.Write(rendering_data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                    rendering_data.FinalDepthHandle() = builder.Write(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                      }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                      {
                          auto &all_renderable = *rendering_data._view._cull_results;
                        cmd->SetRenderTargetLoadAction(rendering_data.FinalColorHandle(), ELoadStoreAction::kLoad);
                        cmd->SetRenderTargetLoadAction(rendering_data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                        cmd->SetRenderTarget(rendering_data.FinalColorHandle(), rendering_data.FinalDepthHandle());
                        const auto color_request = graph.GetTextureCreateDesc(rendering_data.FinalColorHandle());
                        const auto &color_desc = color_request._key._resource;
                        cmd->SetViewport(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));
                        cmd->SetScissorRect(Rect(0, 0, color_desc._extent._width, color_desc._extent._height));
                        for (auto &it: all_renderable)
                        {
                            auto &[queue, objs] = it;
                            for (auto &obj: objs)
                            {
                                if (!_wireframe_mats.contains(obj._material->Name()))
                                {
                                    String shader_name = obj._material->GetShader()->Name();
                                    shader_name = std::format("Runtime/Shader/Wireframe_{}", shader_name);
                                    if (!_wireframe_shaders.contains(shader_name))
                                    {
                                        auto wireframe_shader = Shader::Create(
                                                AssetSystem::GetResSysPath("Shaders/hlsl/wireframe.hlsl"));
                                        auto &pass = obj._material->GetShader()->GetPassInfo(0);
                                        wireframe_shader->SetVertexShader(0, pass._vert_src_file, pass._vert_entry);
                                        wireframe_shader->Compile();
                                        _wireframe_shaders.emplace(shader_name, std::move(wireframe_shader));
                                    }
                                    auto mat = MakeRef<Material>(*obj._material);
                                    mat->ChangeShader(_wireframe_shaders.at(shader_name).get());
                                    _wireframe_mats[obj._material->Name()] = mat;
                                }
                                cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, _wireframe_mats[obj._material->Name()].get(),
                                                   obj._submesh_index, 0u, CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                            }
                        }
        });
    }

#pragma endregion
    //-------------------------------------------------------------WireFramePass-------------------------------------------------------------

#pragma region MotionVectorPass
    MotionVectorPass::MotionVectorPass() : RenderPass("MotionVectorPass")
    {
        _event = ERenderPassEvent::kBeforeTransparent;
        auto motion_vector_shader = AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/motion_vector.alasset").ResolveMutableSnapshot();
        _motion_vector_mat = MakeRef<Material>(motion_vector_shader.get(), "Runtime/MotionVector");
        _motion_vector_debug_mat = MakeRef<Material>(motion_vector_shader.get(), "Runtime/MotionVectorDebug");
    }

    MotionVectorPass::~MotionVectorPass()
    {
    }

    void Ailu::Render::MotionVectorPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        graph.AddPass("StaticMotion", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      {
                          builder.Read(rendering_data._rg_handles._depth_tex);
                          rendering_data._rg_handles._motion_vector_tex = builder.Write(rendering_data._rg_handles._motion_vector_tex);
                      }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                      {
                          cmd->SetRenderTarget(rendering_data._rg_handles._motion_vector_tex);
                          _motion_vector_mat->SetTexture("_CameraDepthTexture", graph.Resolve<Texture>(rendering_data._rg_handles._depth_tex));
                          cmd->DrawFullScreenQuad(_motion_vector_mat.get(), 0); 
                      });
        graph.AddPass("DynamicMotion", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                      {
                            // Preserve StaticMotion contents as an RTV load dependency; this pass never samples the motion target.
                            builder.Read(rendering_data._rg_handles._motion_vector_tex, EResourceUsage::kWriteRTV);
                            builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                            rendering_data._rg_handles._motion_vector_tex = builder.Write(
                                rendering_data._rg_handles._motion_vector_tex);
                        }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                        {
                            cmd->SetRenderTarget(rendering_data._rg_handles._motion_vector_tex,
                                                 rendering_data._rg_handles._depth_target);
                          ScratchScope scratch(GetThreadScratchAllocator());
                          ScratchVector<QueuedDrawItem> draw_items(scratch.Resource());
                          for (const auto &[queue, objects] : *rendering_data._view._cull_results)
                          {
                              draw_items.clear();
                              draw_items.reserve(objects.size());
                              for (const auto &object : objects)
                              {
                                  Material *material = object._material;
                                  if ((object._flags & kPrimitivePerObjectMotion) == 0u || material == nullptr)
                                      continue;
                                  material->RefreshAssetReferences();
                                  Shader *shader = material->GetActiveShader();
                                  const i16 motion_pass = shader != nullptr ? shader->MotionVectorPassIndex() : -1;
                                  if (motion_pass < 0)
                                      continue;
                                  const auto pass_index = static_cast<u16>(motion_pass);
                                  const auto variant = material->GetMotionVectorVariantHash(pass_index, object._vertex_buffer);
                                  draw_items.emplace_back(MakeQueuedDrawItem(queue, object, material, pass_index, false, variant,
                                      shader->PipelineDepthStencilState(pass_index)._stencil_ref_value));
                              }
                              EmitQueuedDraws(cmd, draw_items,
                                  queue >= Shader::kRenderQueueTransparent ? EDrawSortPolicy::kTransparent : EDrawSortPolicy::kOpaque);
                          }
                      });
        if (_is_debug_view_active)
        {
            graph.AddPass("MotionVectorDebugView", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                              builder.Read(rendering_data._rg_handles._motion_vector_tex);
                              RDG::RGHandle &color_target = rendering_data._rg_handles._color_target;
                              builder.Read(color_target, EResourceUsage::kWriteRTV);
                              color_target = builder.Write(color_target);
                          }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                          {
                              cmd->SetRenderTarget(data._rg_handles._color_target);
                              _motion_vector_debug_mat->SetTexture(
                                  "_MotionVectorDebugTexture", graph.Resolve<Texture>(data._rg_handles._motion_vector_tex));
                              const i16 pass = _motion_vector_debug_mat->GetActiveShader()->FindPass(
                                  "Internal/MotionVectorDebug");
                              cmd->DrawFullScreenQuad(_motion_vector_debug_mat.get(), static_cast<u16>(pass));
                          });
        }
    }



#pragma endregion

#pragma region HZB
    HZBPass::HZBPass() : RenderPass("HZB")
    {
        _hzb_gen = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/hzb.alasset");
        const auto hzb_gen_snapshot = _hzb_gen.Get();
        _hzb_kernel = hzb_gen_snapshot->FindKernel("CSMain");
        _event = ERenderPassEvent::kAfterGbuffer;
    }
    HZBPass::~HZBPass()
    {
    }
    void Ailu::Render::HZBPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        u16 w = (rendering_data._view._width + 1) >> 1;
        u16 h = (rendering_data._view._height + 1) >> 1;
        u16 mip = Texture::MaxMipmapCount(w, h);
        u16 first_dispatch_mip_num = std::min<u16>(4, mip);
        graph.AddPass("HZB0", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
                          { 
                              builder.Read(rendering_data._rg_handles._depth_tex);
                          rendering_data._rg_handles._hzb = builder.WriteRange(rendering_data._rg_handles._hzb, EResourceUsage::kWriteUAV,
                                                                               0u, first_dispatch_mip_num);
                      }, [=](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                      {
                            const auto hzb_gen_snapshot = _hzb_gen.Get();
                            auto *depth_tex = graph.Resolve<Texture>(rendering_data._rg_handles._depth_tex);
                            auto *hzb_tex = graph.Resolve<Texture>(rendering_data._rg_handles._hzb);
                            hzb_gen_snapshot->SetTexture(_hzb_kernel, "_DepthInput", depth_tex);
                            {
                                const auto hzb_gen_snapshot = _hzb_gen.Get();
                                hzb_gen_snapshot->SetInt("NumMipLevels", first_dispatch_mip_num);
                                hzb_gen_snapshot->SetVector("HZInputParams",
                                                            Vector4f(static_cast<f32>(rendering_data._view._width),
                                                                     static_cast<f32>(rendering_data._view._height), 0.0f, 0.0f));
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip1", hzb_tex, ECubemapFace::kUnknown, 0);
                                // The shader skips unused outputs, but all reflected UAV slots still need valid views.
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip2", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(1u, mip - 1u));
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip3", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(2u, mip - 1u));
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip4", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(3u, mip - 1u));
                                auto [x, y, z] = hzb_gen_snapshot->CalculateDispatchNum(_hzb_kernel, w, h, 1);
                                cmd->Dispatch(hzb_gen_snapshot.get(), _hzb_kernel, x, y);
                            }
                      });
        if (u16 second_dispatch_mip_num = mip - first_dispatch_mip_num; second_dispatch_mip_num > 0)
        {
            graph.AddPass("HZB1", RDG::PassDesc{RDG::EPassType::kCompute}, [&](RDG::RenderGraphBuilder &builder)
                          { 
                              builder.ReadRange(rendering_data._rg_handles._hzb, EResourceUsage::kReadSRV, first_dispatch_mip_num - 1u, 1u);
                              rendering_data._rg_handles._hzb = builder.WriteRange(rendering_data._rg_handles._hzb, EResourceUsage::kWriteUAV,
                                                                                   first_dispatch_mip_num, std::min<u16>(4u, second_dispatch_mip_num));
                          }, [=](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                          {
                                const auto hzb_gen_snapshot = _hzb_gen.Get();
                                const auto [input_w, input_h] = Texture::CalculateMipSize(w, h, 3);
                                hzb_gen_snapshot->SetInt("NumMipLevels", second_dispatch_mip_num);
                                hzb_gen_snapshot->SetVector("HZInputParams",
                                                            Vector4f(static_cast<f32>(input_w), static_cast<f32>(input_h), 1.0f, 0.0f));
                                auto *hzb_tex = graph.Resolve<Texture>(rendering_data._rg_handles._hzb);
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_DepthInput", hzb_tex, ECubemapFace::kUnknown, 3);
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip1", hzb_tex, ECubemapFace::kUnknown, 4);
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip2", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(5u, mip - 1u));
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip3", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(6u, mip - 1u));
                                hzb_gen_snapshot->SetTexture(_hzb_kernel, "_HZ_Buffer_Mip4", hzb_tex, ECubemapFace::kUnknown, std::min<u16>(7u, mip - 1u));
                                //u16 base_w = w, base_h = h;
                                auto [base_w, base_h] = Texture::CalculateMipSize(w, h, 4);
                                auto [x, y, z] = hzb_gen_snapshot->CalculateDispatchNum(_hzb_kernel, base_w, base_h, 1);
                                cmd->Dispatch(hzb_gen_snapshot.get(), _hzb_kernel, x, y);
                          });
        }

    }

#pragma endregion

#pragma region DepthOnlyPass

    DepthOnlyPass::DepthOnlyPass() : RenderPass("DepthOnlyPass")
    {
        _event = ERenderPassEvent::kBeforeGbuffer;
    }

    void DepthOnlyPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext & rendering_data)
    {
        graph.AddPass(_name,RDG::PassDesc(),[&,this](RDG::RenderGraphBuilder &builder)
        {
            rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target,EResourceUsage::kDSV);
        },
        [this](RDG::RenderGraph& graph, CommandBuffer *cmd, const RenderPassContext &data){
            cmd->SetRenderTarget(nullptr,graph.Resolve<RenderTexture>(data._rg_handles._depth_target));
            cmd->ClearRenderTarget(kZFar, 0u);
            ScratchScope scratch(GetThreadScratchAllocator());
            ScratchVector<QueuedDrawItem> draw_items(scratch.Resource());
            for (auto &it: *data._view._cull_results)
            {
                auto &[queue, objs] = it;
                for (auto &obj: objs)
                {
                    if (i16 shadow_pass = obj._material->GetActiveShader()->FindPass("DepthOnly"); shadow_pass != -1)
                    {
                        draw_items.emplace_back(MakeQueuedDrawItem(queue, obj, obj._material, (u16) shadow_pass));
                    }
                }
            }
            EmitQueuedDraws(cmd, draw_items, EDrawSortPolicy::kDepthOnly);
        });
    }

#pragma endregion
}// namespace Ailu::Render
