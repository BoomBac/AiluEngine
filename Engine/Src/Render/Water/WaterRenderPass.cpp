#include "Render/Water/WaterRenderPass.h"

#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/Geometry.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/Material.h"
#include "Render/RenderConstants.h"
#include "Render/Renderer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShadowSystem.h"
#include "Render/Texture.h"

#include <algorithm>
#include <cmath>
#include <memory>

namespace Ailu::Render
{
    namespace
    {
        constexpr u32 kMinWaterGridResolution = 4u;
        constexpr u32 kMaxWaterGridResolution = 256u;
        constexpr f32 kMaxSubmergedDepth = 200.0f;

        bool IsWaterInstanceVisible(const WaterRenderInstance &instance, const RenderPassContext &rendering_data)
        {
            if (instance._size.x <= 1e-4f || instance._size.y <= 1e-4f)
            {
                return false;
            }
            if (const Camera *camera = rendering_data._view._camera; camera != nullptr)
            {
                if ((instance._layer_mask & camera->_layer_mask) == 0u)
                {
                    return false;
                }
                if (!camera->IsInFrustum(instance._world_bounds))
                {
                    return false;
                }
            }
            return true;
        }

        i32 FindSubmergedWaterIndex(const Vector<WaterRenderInstance> &waters, const Camera *camera)
        {
            if (camera == nullptr)
            {
                return -1;
            }
            const Vector3f cam_pos = camera->Position();
            i32 best_index = -1;
            f32 best_surface_y = -1e30f;
            for (u32 i = 0u; i < static_cast<u32>(waters.size()); ++i)
            {
                const WaterRenderInstance &water = waters[i];
                if (water._underwater_fog_density <= 1e-4f)
                {
                    continue;
                }
                const Matrix4x4f inv_world = MatrixInverse(water._world_matrix);
                const Vector3f local_cam = TransformCoord(inv_world, cam_pos);
                const f32 half_x = water._size.x * 0.5f;
                const f32 half_z = water._size.y * 0.5f;
                const f32 surface_margin = std::abs(water._wave_amplitude) + 0.02f;
                if (std::abs(local_cam.x) <= half_x && std::abs(local_cam.z) <= half_z &&
                    local_cam.y < surface_margin && local_cam.y > -kMaxSubmergedDepth)
                {
                    const f32 surface_y = TransformCoord(water._world_matrix, Vector3f(0.0f, 0.0f, 0.0f)).y;
                    if (best_index < 0 || surface_y > best_surface_y)
                    {
                        best_index = static_cast<i32>(i);
                        best_surface_y = surface_y;
                    }
                }
            }
            return best_index;
        }

        void ApplyWaterMaterialParams(Material *mat, const WaterRenderInstance &water, u32 grid_res)
        {
            if (mat == nullptr)
            {
                return;
            }
            const f32 water_surface_y = TransformCoord(water._world_matrix, Vector3f(0.0f, 0.0f, 0.0f)).y;
            mat->SetMatrix("_WaterWorldMatrix", water._world_matrix);
            mat->SetVector("_WaterSizeAndGrid",
                           Vector4f(water._size.x, water._size.y, static_cast<f32>(grid_res), 0.0f));
            mat->SetVector("_WaterShallowColor",
                           Vector4f(water._shallow_color.r, water._shallow_color.g, water._shallow_color.b, water._shallow_color.a));
            mat->SetVector("_WaterDeepColor",
                           Vector4f(water._deep_color.r, water._deep_color.g, water._deep_color.b, water._deep_color.a));
            mat->SetVector("_WaterAbsorption",
                           Vector4f(water._absorption.x, water._absorption.y, water._absorption.z, water._refraction_strength));
            mat->SetVector("_WaterWaveParams",
                           Vector4f(water._wave_amplitude, water._wave_frequency, water._wave_speed, water._wind_influence));
            mat->SetVector("_WaterSurfaceParams",
                           Vector4f(water._roughness, water._normal_strength, water._normal_scale, water._edge_fade_depth));
            mat->SetVector("_WaterFoamParams",
                           Vector4f(water._foam_depth, water._foam_intensity, 0.0f, 0.0f));
            mat->SetVector("_WaterP2WaveAndCaustics",
                           Vector4f(water._wave_steepness, water._sss_intensity, water._caustics_intensity, water._caustics_scale));
            mat->SetVector("_WaterP2ReflectionAndSubmerge",
                           Vector4f(water._ssr_intensity, water._ssr_max_distance, water._underwater_fog_density, water_surface_y));
        }
    }// namespace

    WaterRenderPass::WaterRenderPass() : RenderPass("WaterSurfacePass")
    {
        // Execute after Sky, VolumetricFog, and VolumetricClouds (kAfterMotionVector = 455),
        // and before Sprite (460) and Transparent ForwardPass (475).
        _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kAfterMotionVector) + 2u);
    }

    bool WaterRenderPass::EnsureResources()
    {
        if (_shader == nullptr)
        {
            _shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/water_surface.alasset");
            if (_shader == nullptr)
            {
                _shader = AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/water_surface.alasset").ResolveMutableSnapshot();
            }
            if (_shader == nullptr)
            {
                return false;
            }
        }
        if (_base_material == nullptr)
        {
            _base_material = MakeRef<Material>(_shader.get(), "WaterSurfaceRuntime");
        }
        if (_brdf_lut == nullptr)
        {
            _brdf_lut = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/ibl_brdf_lut.alasset");
        }
        if (_water_normal_map == nullptr)
        {
            _water_normal_map = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/Water/T_Water_Detail_N.alasset");
        }
        if (_water_foam_map == nullptr)
        {
            _water_foam_map = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/Water/T_Water_Foam.alasset");
        }
        if (_water_caustics_map == nullptr)
        {
            _water_caustics_map = AssetSystem::Get().LoadSnapshot<Texture2D>("Textures/Water/T_Water_Caustics.alasset");
        }
        if (!_water_texture_fallback_warned &&
            (_water_normal_map == nullptr || _water_foam_map == nullptr || _water_caustics_map == nullptr))
        {
            _water_texture_fallback_warned = true;
            LOG_WARNING("WaterRenderPass: missing default water textures (normal={}, foam={}, caustics={}); using built-in fallback textures",
                        _water_normal_map != nullptr, _water_foam_map != nullptr, _water_caustics_map != nullptr);
        }
        if (_dummy_main_light_shadow_map == nullptr)
        {
            TextureDesc shadow_desc(1u, 1u, ERenderTargetFormat::kShadowMap);
            shadow_desc._array_size = 1u;
            shadow_desc._dimension = ETextureDimension::kTex2DArray;
            _dummy_main_light_shadow_map = RenderTexture::Create(shadow_desc, "_DummyWaterMainLightShadowMap");
        }
        return _base_material != nullptr && _dummy_main_light_shadow_map != nullptr;
    }

    void WaterRenderPass::BindWaterTextures(CommandBuffer *cmd) const
    {
        Texture *normal_tex = _water_normal_map != nullptr ? _water_normal_map.get() : Texture::s_p_default_normal;
        Texture *foam_tex = _water_foam_map != nullptr ? _water_foam_map.get() : Texture::s_p_default_black;
        Texture *caustics_tex = _water_caustics_map != nullptr ? _water_caustics_map.get() : Texture::s_p_default_black;
        if (normal_tex == nullptr)
        {
            normal_tex = Texture::s_p_default_white;
        }
        if (foam_tex == nullptr)
        {
            foam_tex = Texture::s_p_default_white;
        }
        if (caustics_tex == nullptr)
        {
            caustics_tex = Texture::s_p_default_white;
        }
        if (normal_tex != nullptr)
        {
            cmd->SetGlobalTexture("_WaterNormalMap", normal_tex);
        }
        if (foam_tex != nullptr)
        {
            cmd->SetGlobalTexture("_WaterFoamMap", foam_tex);
        }
        if (caustics_tex != nullptr)
        {
            cmd->SetGlobalTexture("_WaterCausticsMap", caustics_tex);
        }
    }

    Material *WaterRenderPass::AcquireInstanceMaterial(u32 index)
    {
        if (index >= _instance_materials.size())
        {
            const u32 old_size = static_cast<u32>(_instance_materials.size());
            _instance_materials.resize(index + 1u);
            for (u32 i = old_size; i <= index; ++i)
            {
                _instance_materials[i] = _base_material->CreateInstance();
            }
        }
        return _instance_materials[index].get();
    }

    void WaterRenderPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (rendering_data._scene_data._waters == nullptr || rendering_data._scene_data._waters->empty())
        {
            return;
        }

        Vector<WaterRenderInstance> visible_waters;
        visible_waters.reserve(rendering_data._scene_data._waters->size());
        for (const WaterRenderInstance &instance : *rendering_data._scene_data._waters)
        {
            if (IsWaterInstanceVisible(instance, rendering_data))
            {
                visible_waters.emplace_back(instance);
            }
        }
        if (visible_waters.empty())
        {
            return;
        }
        if (!EnsureResources())
        {
            return;
        }

        const i32 submerged_water_index = FindSubmergedWaterIndex(visible_waters, rendering_data._view._camera);

        // Snapshot current HDR scene color (Opaque + Sky + VolumetricFog + VolumetricClouds) for refraction and SSR.
        const RDG::RGHandle source_color = rendering_data._rg_handles._color_target;
        auto desc = rendering_data._view._camera_data._camera_color_target_desc;
        desc._width = static_cast<u16>(rendering_data._view._width);
        desc._height = static_cast<u16>(rendering_data._view._height);
        const RDG::RGHandle snapshot_handle = graph.CreateResource(desc, "_WaterSceneColor");
        auto water_scene_color_out = std::make_shared<RDG::RGHandle>();
        graph.AddPass(
            "WaterSceneColorCopy", RDG::PassDesc(),
            [source_color, snapshot_handle, water_scene_color_out](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(source_color);
                *water_scene_color_out = builder.Write(snapshot_handle);
            },
            [source_color, water_scene_color_out](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
            {
                cmd->Blit(source_color, *water_scene_color_out);
            });

        const RDG::RGHandle water_scene_color = *water_scene_color_out;
        const RDG::RGHandle depth_tex_handle = rendering_data._rg_handles._depth_tex;
        const bool use_shadow_maps = rendering_data._view._shadow_set != nullptr && rendering_data._view._shadow_set->_valid;
        const bool use_volumetric_fog = rendering_data._rg_handles._volumetric_fog_accum.IsValid();
        const RDG::RGHandle fog_handle = rendering_data._rg_handles._volumetric_fog_accum;

        graph.AddPass(
            _name, RDG::PassDesc(),
            [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                builder.Read(water_scene_color);
                if (depth_tex_handle.IsValid())
                {
                    builder.Read(depth_tex_handle);
                }
                if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                {
                    builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                }
                if (use_volumetric_fog)
                {
                    builder.Read(fog_handle);
                    if (rendering_data._rg_handles._environment_transmittance_lut.IsValid())
                        builder.Read(rendering_data._rg_handles._environment_transmittance_lut, EResourceUsage::kReadSRV);
                }
                if (rendering_data._rg_handles._atmosphere_l.IsValid()) {
                    builder.Read(rendering_data._rg_handles._atmosphere_l);
                    builder.Read(rendering_data._rg_handles._atmosphere_t);
                }
                if (use_shadow_maps && rendering_data._rg_handles._main_light_shadow_map.IsValid())
                {
                    builder.Read(rendering_data._rg_handles._main_light_shadow_map);
                }
                if (rendering_data._rg_handles._environment_diffuse.IsValid())
                {
                    builder.Read(rendering_data._rg_handles._environment_diffuse);
                }
                if (rendering_data._rg_handles._environment_specular.IsValid())
                {
                    builder.Read(rendering_data._rg_handles._environment_specular);
                }
                rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
            },
            [this, visible_waters, water_scene_color, depth_tex_handle, use_shadow_maps,
             use_volumetric_fog, fog_handle](RDG::RenderGraph &rdg, CommandBuffer *cmd, const RenderPassContext &data)
            {
                Texture *scene_color_tex = rdg.Resolve<Texture>(water_scene_color);
                Texture *depth_tex = depth_tex_handle.IsValid() ? rdg.Resolve<Texture>(depth_tex_handle) : Texture::s_p_default_black;
                if (scene_color_tex == nullptr || !scene_color_tex->IsReady() || depth_tex == nullptr || !depth_tex->IsReady())
                {
                    return;
                }

                Texture *main_light_shadow_map = _dummy_main_light_shadow_map.get();
                if (use_shadow_maps && data._rg_handles._main_light_shadow_map.IsValid())
                {
                    if (Texture *resolved = rdg.Resolve<Texture>(data._rg_handles._main_light_shadow_map); resolved != nullptr)
                    {
                        main_light_shadow_map = resolved;
                    }
                }

                cmd->SetGlobalTexture("_WaterSceneColor", scene_color_tex);
                cmd->SetGlobalTexture("_CameraDepthTexture", depth_tex);
                BindWaterTextures(cmd);
                if (_brdf_lut != nullptr)
                {
                    cmd->SetGlobalTexture("IBLLut", _brdf_lut.get());
                }
                if (data._scene_data._environment != nullptr)
                {
                    if (data._rg_handles._environment_diffuse.IsValid())
                    {
                        cmd->SetGlobalTexture("RadianceTex", rdg.Resolve<Texture>(data._rg_handles._environment_diffuse));
                    }
                    if (data._rg_handles._environment_specular.IsValid())
                    {
                        cmd->SetGlobalTexture("PrefilterEnvTex", rdg.Resolve<Texture>(data._rg_handles._environment_specular));
                    }
                }
                if (use_volumetric_fog)
                {
                    cmd->SetGlobalTexture("_VolumetricFogAccum", rdg.Resolve<Texture>(fog_handle));
                }
                if (data._rg_handles._atmosphere_l.IsValid()) {
                    cmd->SetGlobalTexture("_AtmosphereL",rdg.Resolve<Texture>(data._rg_handles._atmosphere_l));
                    cmd->SetGlobalTexture("_AtmosphereT",rdg.Resolve<Texture>(data._rg_handles._atmosphere_t));
                }
                cmd->SetGlobalTexture(RenderResourceName::kMainLightShadowMap, main_light_shadow_map);

                cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data._rg_handles._color_target, data._rg_handles._depth_target);

                for (u32 i = 0u; i < static_cast<u32>(visible_waters.size()); ++i)
                {
                    const WaterRenderInstance &water = visible_waters[i];
                    Material *mat = AcquireInstanceMaterial(i);
                    if (mat == nullptr || !mat->IsReadyForDraw(0u))
                    {
                        continue;
                    }

                    const u32 grid_res = std::clamp(water._grid_resolution, kMinWaterGridResolution, kMaxWaterGridResolution);
                    ApplyWaterMaterialParams(mat, water, grid_res);

                    const u32 vertex_count = grid_res * grid_res * 6u;
                    cmd->DrawProcedural(mat, 0u, vertex_count, 1u);
                }
            });

        // P2 Underwater camera post-pass: only runs when the camera is submerged inside a visible water volume.
        if (submerged_water_index >= 0)
        {
            const RDG::RGHandle post_water_color = rendering_data._rg_handles._color_target;
            const RDG::RGHandle underwater_src_handle = graph.CreateResource(desc, "_WaterUnderwaterSrc");
            auto underwater_src_out = std::make_shared<RDG::RGHandle>();
            graph.AddPass(
                "WaterUnderwaterColorCopy", RDG::PassDesc(),
                [post_water_color, underwater_src_handle, underwater_src_out](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(post_water_color);
                    *underwater_src_out = builder.Write(underwater_src_handle);
                },
                [post_water_color, underwater_src_out](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &)
                {
                    cmd->Blit(post_water_color, *underwater_src_out);
                });

            const RDG::RGHandle underwater_src = *underwater_src_out;
            const u32 submerged_idx = static_cast<u32>(submerged_water_index);
            const WaterRenderInstance submerged_water = visible_waters[submerged_idx];
            graph.AddPass(
                "WaterUnderwaterPass", RDG::PassDesc(),
                [&](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(underwater_src);
                    if (depth_tex_handle.IsValid())
                    {
                        builder.Read(depth_tex_handle);
                    }
                    if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                    {
                        builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                    }
                    if (rendering_data._rg_handles._environment_diffuse.IsValid())
                    {
                        builder.Read(rendering_data._rg_handles._environment_diffuse);
                    }
                    rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                },
                [this, underwater_src, depth_tex_handle, submerged_idx, submerged_water](RDG::RenderGraph &rdg, CommandBuffer *cmd, const RenderPassContext &data)
                {
                    Texture *src_tex = rdg.Resolve<Texture>(underwater_src);
                    Texture *depth_tex = depth_tex_handle.IsValid() ? rdg.Resolve<Texture>(depth_tex_handle) : Texture::s_p_default_black;
                    Material *mat = AcquireInstanceMaterial(submerged_idx);
                    if (src_tex == nullptr || !src_tex->IsReady() || depth_tex == nullptr || !depth_tex->IsReady() ||
                        mat == nullptr || !mat->IsReadyForDraw(1u))
                    {
                        return;
                    }

                    const u32 grid_res = std::clamp(submerged_water._grid_resolution, kMinWaterGridResolution, kMaxWaterGridResolution);
                    ApplyWaterMaterialParams(mat, submerged_water, grid_res);
                    cmd->SetGlobalTexture("_WaterSceneColor", src_tex);
                    cmd->SetGlobalTexture("_CameraDepthTexture", depth_tex);
                    BindWaterTextures(cmd);
                    if (data._scene_data._environment != nullptr && data._rg_handles._environment_diffuse.IsValid())
                    {
                        cmd->SetGlobalTexture("RadianceTex", rdg.Resolve<Texture>(data._rg_handles._environment_diffuse));
                    }

                    cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kNotCare);
                    cmd->SetRenderTarget(data._rg_handles._color_target);
                    cmd->DrawProcedural(mat, 1u, 3u, 1u);
                });
        }
    }
}// namespace Ailu::Render
