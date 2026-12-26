#include "Framework/Common/Log.h"
#include <cstring>
#include "Render/RenderingData.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Objects/Type.h"
#include "Render/ShaderNameRegistry.h"
#include "Framework/Core/FnvHash.h"
#include "Render/Features/VolumetricFog.h"
#include <cstdlib>
#include <string_view>
#include "Render/Renderer.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/Texture.h"
#include "Render/CommandBuffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ShaderInterop.h"
#include "Framework/Common/AssetSystem.h"
#include <cmath>
#include <iterator>
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Render/Gizmo.h"

namespace Ailu
{
    namespace Render
    {
        namespace
        {
            bool MatrixNearlyEqual(const Matrix4x4f &lhs, const Matrix4x4f &rhs, f32 epsilon)
            {
                for (u32 row = 0; row < 4; ++row)
                {
                    for (u32 column = 0; column < 4; ++column)
                    {
                        if (std::abs(lhs[row][column] - rhs[row][column]) > epsilon)
                            return false;
                    }
                }
                return true;
            }

            bool IsCameraCut(const VolumetricFogHistory &history, const Camera &camera, f32 fog_far)
            {
                const f32 cut_distance = std::max(1.0f, fog_far * 0.1f);
                const Vector3f position_delta = camera.Position() - history._prev_position;
                return std::sqrt(DotProduct(position_delta, position_delta)) > cut_distance ||
                       DotProduct(camera.Forward(), history._prev_forward) < 0.5f;
            }

            Ref<Texture3D> CreateLightTexture(const Vector3UInt &voxel_num, const String &name)
            {
                TextureDesc desc;
                desc._width = voxel_num.x;
                desc._height = voxel_num.y;
                desc._depth = voxel_num.z;
                desc._format = EALGFormat::kALGFormatR16G16B16A16_FLOAT;
                desc._is_random_access = true;
                desc._mip_num = 0;
                auto texture = Texture3D::Create(desc);
                texture->Name(name);
                texture->Apply();
                return texture;
            }

            Ref<Texture3D> CreateAccumTexture(const Vector3UInt &voxel_num)
            {
                TextureDesc desc;
                desc._width = voxel_num.x;
                desc._height = voxel_num.y;
                desc._depth = voxel_num.z;
                desc._format = EALGFormat::kALGFormatR16G16B16A16_FLOAT;
                desc._is_random_access = true;
                desc._mip_num = 0;
                auto texture = Texture3D::Create(desc);
                texture->Name("VolumetricFogAccumTexture");
                texture->Apply();
                return texture;
            }

            struct VolumetricFogPropertyIds
            {
                ShaderPropertyId _blue_noise = kInvalidShaderPropertyId;
                ShaderPropertyId _local_fog_volumes = kInvalidShaderPropertyId;
                ShaderPropertyId _local_fog_count = kInvalidShaderPropertyId;
                ShaderPropertyId _matrix_iv = kInvalidShaderPropertyId;
                ShaderPropertyId _matrix_ip = kInvalidShaderPropertyId;
                ShaderPropertyId _matrix_pre_v = kInvalidShaderPropertyId;
                ShaderPropertyId _matrix_pre_p = kInvalidShaderPropertyId;
                ShaderPropertyId _cam_near = kInvalidShaderPropertyId;
                ShaderPropertyId _cam_far = kInvalidShaderPropertyId;
                ShaderPropertyId _prev_cam_near = kInvalidShaderPropertyId;
                ShaderPropertyId _prev_cam_far = kInvalidShaderPropertyId;
                ShaderPropertyId _temporal_reprojection = kInvalidShaderPropertyId;
                ShaderPropertyId _has_main_light_shadow = kInvalidShaderPropertyId;
                ShaderPropertyId _has_spot_light_shadow = kInvalidShaderPropertyId;
                ShaderPropertyId _has_point_light_shadow = kInvalidShaderPropertyId;
                ShaderPropertyId _point_light_shadow_maps = kInvalidShaderPropertyId;
                ShaderPropertyId _add_light_shadow_maps = kInvalidShaderPropertyId;
                ShaderPropertyId _main_light_shadow_map = kInvalidShaderPropertyId;
                ShaderPropertyId _has_environment_sh = kInvalidShaderPropertyId;
                ShaderPropertyId _environment_intensity = kInvalidShaderPropertyId;
                ShaderPropertyId _cam_pos = kInvalidShaderPropertyId;
                ShaderPropertyId _volumetric_light = kInvalidShaderPropertyId;
                ShaderPropertyId _history_volumetric_light = kInvalidShaderPropertyId;
                ShaderPropertyId _environment_sh = kInvalidShaderPropertyId;
                ShaderPropertyId _fog_medium = kInvalidShaderPropertyId;
                ShaderPropertyId _local_light_index = kInvalidShaderPropertyId;
                ShaderPropertyId _local_light_type = kInvalidShaderPropertyId;
                ShaderPropertyId _bounds_min = kInvalidShaderPropertyId;
                ShaderPropertyId _bounds_size = kInvalidShaderPropertyId;
                ShaderPropertyId _fog_accum = kInvalidShaderPropertyId;
                ShaderPropertyId _grid_num = kInvalidShaderPropertyId;
                ShaderPropertyId _debug_extinction = kInvalidShaderPropertyId;
                ShaderPropertyId _voxel_src = kInvalidShaderPropertyId;
                ShaderPropertyId _volumetric_fog_accum = kInvalidShaderPropertyId;
                ShaderPropertyId _camera_depth_texture = kInvalidShaderPropertyId;
                ShaderPropertyId _fog_far = kInvalidShaderPropertyId;
                ShaderPropertyId _fog_density = kInvalidShaderPropertyId;
                ShaderPropertyId _fog_height = kInvalidShaderPropertyId;
                ShaderPropertyId _height_falloff = kInvalidShaderPropertyId;
                ShaderPropertyId _temporal_current_weight = kInvalidShaderPropertyId;
                ShaderPropertyId _intensity = kInvalidShaderPropertyId;
                ShaderPropertyId _ambient_intensity = kInvalidShaderPropertyId;
                ShaderPropertyId _g = kInvalidShaderPropertyId;
                ShaderPropertyId _jitter_scale = kInvalidShaderPropertyId;
                ShaderPropertyId _local_light_intensity = kInvalidShaderPropertyId;
                ShaderPropertyId _local_light_supersampling = kInvalidShaderPropertyId;
                ShaderPropertyId _medium_debug_mode = kInvalidShaderPropertyId;
                ShaderPropertyId _local_lights_enabled = kInvalidShaderPropertyId;
                ShaderPropertyId _local_light_shadows = kInvalidShaderPropertyId;

                static const VolumetricFogPropertyIds &Get()
                {
                    static const VolumetricFogPropertyIds s_ids = []()
                    {
                        auto &registry = ShaderPropertyRegistry::Get();
                        VolumetricFogPropertyIds ids;
                        ids._blue_noise = registry.Intern("_BlueNoise");
                        ids._local_fog_volumes = registry.Intern("_LocalFogVolumes");
                        ids._local_fog_count = registry.Intern("_local_fog_count");
                        ids._matrix_iv = registry.Intern("_matrix_iv");
                        ids._matrix_ip = registry.Intern("_matrix_ip");
                        ids._matrix_pre_v = registry.Intern("_matrix_pre_v");
                        ids._matrix_pre_p = registry.Intern("_matrix_pre_p");
                        ids._cam_near = registry.Intern("_cam_near");
                        ids._cam_far = registry.Intern("_cam_far");
                        ids._prev_cam_near = registry.Intern("_prev_cam_near");
                        ids._prev_cam_far = registry.Intern("_prev_cam_far");
                        ids._temporal_reprojection = registry.Intern("_temporal_reprojection");
                        ids._has_main_light_shadow = registry.Intern("_has_main_light_shadow");
                        ids._has_spot_light_shadow = registry.Intern("_has_spot_light_shadow");
                        ids._has_point_light_shadow = registry.Intern("_has_point_light_shadow");
                        ids._point_light_shadow_maps = registry.Intern("_PointLightShadowMaps");
                        ids._add_light_shadow_maps = registry.Intern("_AddLightShadowMaps");
                        ids._main_light_shadow_map = registry.Intern(RenderResourceName::kMainLightShadowMap);
                        ids._has_environment_sh = registry.Intern("_has_environment_sh");
                        ids._environment_intensity = registry.Intern("_environment_intensity");
                        ids._cam_pos = registry.Intern("_cam_pos");
                        ids._volumetric_light = registry.Intern("_VolumetricLight");
                        ids._history_volumetric_light = registry.Intern("_History_VolumetricLight");
                        ids._environment_sh = registry.Intern("g_environment_sh");
                        ids._fog_medium = registry.Intern("_FogMedium");
                        ids._local_light_index = registry.Intern("_local_light_index");
                        ids._local_light_type = registry.Intern("_local_light_type");
                        ids._bounds_min = registry.Intern("_bounds_min");
                        ids._bounds_size = registry.Intern("_bounds_size");
                        ids._fog_accum = registry.Intern("_FogAccum");
                        ids._grid_num = registry.Intern("_GridNum");
                        ids._debug_extinction = registry.Intern("_DebugExtinction");
                        ids._voxel_src = registry.Intern("_VoxelSrc");
                        ids._volumetric_fog_accum = registry.Intern("_VolumetricFogAccum");
                        ids._camera_depth_texture = registry.Intern("_CameraDepthTexture");
                        ids._fog_far = registry.Intern("_fog_far");
                        ids._fog_density = registry.Intern("_FogDensity");
                        ids._fog_height = registry.Intern("_fog_height");
                        ids._height_falloff = registry.Intern("_height_falloff");
                        ids._temporal_current_weight = registry.Intern("_temporal_current_weight");
                        ids._intensity = registry.Intern("_intensity");
                        ids._ambient_intensity = registry.Intern("_ambient_intensity");
                        ids._g = registry.Intern("_g");
                        ids._jitter_scale = registry.Intern("_jitter_scale");
                        ids._local_light_intensity = registry.Intern("_local_light_intensity");
                        ids._local_light_supersampling = registry.Intern("_local_light_supersampling");
                        ids._medium_debug_mode = registry.Intern("_medium_debug_mode");
                        ids._local_lights_enabled = registry.Intern("_local_lights_enabled");
                        ids._local_light_shadows = registry.Intern("_local_light_shadows");
                        return ids;
                    }();
                    return s_ids;
                }
            };
        }

        #pragma region VolumetricFogPass
        VolumetricFogPass::VolumetricFogPass()
        {
            _event = ERenderPassEvent::kAfterDeferedLighting;
            const auto &props = VolumetricFogPropertyIds::Get();
            _blue_noise_handle = AssetSystem::Get().GetHandle<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset");
            _debug_material =
                    MakeRef<Material>(AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/voxel_drawer.alasset").get(),
                                      "VolumeRayDebugLineMat");
            _debug_material->SetVector(props._grid_num, Vector4Int(8,8,8,0));
            _debug_material->SetFloat(props._debug_extinction, 0.0f);
        }
        VolumetricFogPass::~VolumetricFogPass()
        {
        }
        void VolumetricFogPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
        {
            const auto *camera_data = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
            const bool atmosphere = camera_data && camera_data->_atmosphere_transport_enabled > .5f;
            if (atmosphere && _history_state) _history_state->_valid = false; // local-only injection must never seed legacy fog history
            const auto *environment = rendering_data._scene_data._environment;
            const auto aerosol_map = atmosphere && environment ? environment->_aerosol_weather_map : nullptr;
            if (atmosphere && _local_fog_count == 0u && !aerosol_map &&
                (!camera_data || camera_data->_HeightFogParams.x < .5f) && !_debug_voxel_pos && !_debug_extinction)
                return;
            const auto shadow_handle = rendering_data._rg_handles._main_light_shadow_map;
            const auto spot_shadow_handle = rendering_data._rg_handles._addi_shadow_maps;
            const auto point_shadow_handle = rendering_data._rg_handles._point_light_shadow_maps;
            const auto environment_sh_handle = rendering_data._rg_handles._environment_sh;
            const auto volume_handle = graph.Import(_local_fog_buffer.get());
            static const bool cloud_shadowed_fog = []
            {
                const char *setting = std::getenv("AILU_CLOUD_AIRLIGHT_TRIAL");
                const std::string_view mode(setting ? setting : "");
                return mode != "unshadowed" && mode != "reference_unshadowed";
            }();
            const auto aerosol_handle = aerosol_map ? graph.Import(aerosol_map.get()) : RDG::RGHandle{};
            const auto aerosol_world = aerosol_map ? environment->_aerosol_weather_world : Vector4f::kZero;
            const auto aerosol_decode = aerosol_map ? Vector4f(
                std::clamp(environment->_clouds._aerosol_extinction_max, 0.f, .002f),
                std::clamp(environment->_clouds._aerosol_center_height_range, 1.f, 10000.f),
                std::clamp(environment->_clouds._aerosol_half_width_range, 1.f, 10000.f),
                environment->_clouds._aerosol_height_offset) : Vector4f::kZero;
            const f32 aerosol_albedo = aerosol_map ? std::clamp(environment->_clouds._aerosol_scattering_albedo, 0.f, 1.f) : 0.f;
            const bool cloud_shadow = cloud_shadowed_fog && (!atmosphere || (environment && environment->_clouds._m4_air_shadow));
            const auto atlas = cloud_shadow
                ? rendering_data._rg_handles._fog_cloud_solar_atlas : FogCloudSolarAtlas{};
            const auto solar_lut = rendering_data._rg_handles._environment_transmittance_lut;
            const auto fog_shader = _volumetric_fog.Get();
            const auto atlas_kernel = atlas._texture.IsValid() && fog_shader
                ? fog_shader->FindKernel("LightInjectionCloudSolarAtlas") : kInvalidComputeShaderKernelId;
            graph.AddPass("VolumetricFog_LightInject", RDG::PassDesc(RDG::EPassType::kCompute),
                          [&, this, shadow_handle, spot_shadow_handle, point_shadow_handle, environment_sh_handle,
                           volume_handle, atlas, atlas_kernel, solar_lut, atmosphere, aerosol_handle](RDG::RenderGraphBuilder &builder)
            {
                if (shadow_handle.IsValid())
                    builder.Read(shadow_handle);
                if (environment_sh_handle.IsValid())
                    builder.Read(environment_sh_handle);
                builder.Read(volume_handle);
                if (aerosol_handle.IsValid())
                    builder.Read(aerosol_handle, EResourceUsage::kReadSRV);
                if (solar_lut.IsValid()) builder.Read(solar_lut, EResourceUsage::kReadSRV);
                if (atlas_kernel != kInvalidComputeShaderKernelId)
                    builder.Read(atlas._texture, EResourceUsage::kReadSRV);
                if (spot_shadow_handle.IsValid())
                    builder.Read(spot_shadow_handle);
                if (point_shadow_handle.IsValid())
                    builder.Read(point_shadow_handle);
                _history_light_handle = builder.Import(_history_light_texture);
                graph.SetResourceDebugName(_history_light_handle, "VolumetricLightHistory");
                graph.SetTextureDebugSemantic(_history_light_handle, EVolumeTextureAlphaInterpretation::kDensity);
                builder.Read(_history_light_handle);
                _medium_handle = builder.Import(_medium_texture);
                _medium_handle = builder.Write(_medium_handle, EResourceUsage::kWriteUAV);
                _inject_handle = builder.Import(_cur_light_texture);
                graph.SetResourceDebugName(_inject_handle, "VolumetricLightCurrent");
                _inject_handle = builder.Write(_inject_handle,EResourceUsage::kWriteUAV);
                graph.SetTextureDebugSemantic(_inject_handle, EVolumeTextureAlphaInterpretation::kDensity);
            }, 
            [this, shadow_handle, spot_shadow_handle, point_shadow_handle, environment_sh_handle, volume_handle, atlas, atlas_kernel, fog_shader, solar_lut, atmosphere,
             aerosol_map, aerosol_handle, aerosol_world, aerosol_decode, aerosol_albedo]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                const auto volumetric_fog_snapshot = _volumetric_fog.Get();
                auto *cur_light = graph.Resolve<Texture3D>(_inject_handle);
                auto *history_light = graph.Resolve<Texture3D>(_history_light_handle);
                auto *medium_texture = graph.Resolve<Texture3D>(_medium_handle);
                auto *main_light_shadow_map = shadow_handle.IsValid()
                                                  ? graph.Resolve<Texture>(shadow_handle)
                                                  : nullptr;
                if (cur_light == nullptr || history_light == nullptr || medium_texture == nullptr ||
                    (shadow_handle.IsValid() && main_light_shadow_map == nullptr))
                    return;
                auto *volumes = graph.Resolve<GPUBuffer>(volume_handle);
                if (volumes == nullptr || !volumes->IsReady())
                    return;
                if (!_blue_noise_handle.IsValid())
                    _blue_noise_handle = AssetSystem::Get().GetHandle<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset");
                auto blue_noise = _blue_noise_handle.ResolveMutableSnapshot();
                if (blue_noise == nullptr || !blue_noise->IsReady())
                    return;
                auto injection_kernel = _light_injection_kernel;
                auto *atlas_texture = atlas_kernel != kInvalidComputeShaderKernelId && volumetric_fog_snapshot == fog_shader
                    ? graph.Resolve<Texture>(atlas._texture) : nullptr;
                const bool use_atlas = atlas_texture != nullptr && atlas_texture->IsReady();
                if (use_atlas)
                {
                    injection_kernel = atlas_kernel;
                    volumetric_fog_snapshot->SetTexture(injection_kernel, "_FogCloudSolarAtlas", atlas_texture);
                    volumetric_fog_snapshot->SetVector("_FogCloudAtlasU", atlas._world_to_u);
                    volumetric_fog_snapshot->SetVector("_FogCloudAtlasV", atlas._world_to_v);
                    volumetric_fog_snapshot->SetVector("_FogCloudAtlasBounds", Vector4f(atlas._receiver_top, 0.f, 0.f, 0.f));
                }
                const auto &props = VolumetricFogPropertyIds::Get();
                volumetric_fog_snapshot->SetTexture(injection_kernel, props._blue_noise, blue_noise.get());
                volumetric_fog_snapshot->SetBuffer(injection_kernel, props._local_fog_volumes, volumes);
                volumetric_fog_snapshot->SetInt(props._local_fog_count, _local_fog_count);
                auto *aerosol = aerosol_handle.IsValid() ? graph.Resolve<Texture>(aerosol_handle) : nullptr;
                const bool aerosol_ready = aerosol && aerosol->IsReady();
                volumetric_fog_snapshot->SetTexture(injection_kernel, "_AerosolWeatherMap",
                    aerosol_ready ? aerosol : Texture::s_p_default_black);
                volumetric_fog_snapshot->SetVector("_AerosolWeatherWorld", aerosol_world);
                volumetric_fog_snapshot->SetVector("_AerosolWeatherDecode", aerosol_decode);
                volumetric_fog_snapshot->SetVector("_AerosolWeatherOptions",
                    Vector4f(aerosol_ready ? 1.f : 0.f, aerosol_albedo, 0.f, 0.f));
                const Camera *cam = data._view._camera;
                const auto *scene_data = ConstantBuffer::As<CBufferPerSceneData>(data._view._p_per_scene_cbuf);
                // Copy active light slices out of write-combined upload memory once so hashing and froxel bounds read cached stack memory.
                Vector4f active_light_count = Vector4f::kZero;
                std::array<ShaderDirectionalAndPointLightData, kMaxPointLight> point_lights;
                std::array<ShaderSpotlLightData, kMaxSpotLight> spot_lights;
                std::array<ShaderPunctualIESData, kMaxPointLight> point_ies;
                std::array<ShaderPunctualIESData, kMaxSpotLight> spot_ies;
                u32 point_count = 0u;
                u32 spot_count = 0u;
                if (scene_data != nullptr)
                {
                    std::memcpy(&active_light_count, &scene_data->_ActiveLightCount, sizeof(active_light_count));
                    point_count = std::min(static_cast<u32>(point_lights.size()), static_cast<u32>(active_light_count.y));
                    spot_count = std::min(static_cast<u32>(spot_lights.size()), static_cast<u32>(active_light_count.z));
                    if (point_count > 0u)
                        std::memcpy(point_lights.data(), scene_data->_PointLights,
                                    point_count * sizeof(ShaderDirectionalAndPointLightData));
                    if (spot_count > 0u)
                        std::memcpy(spot_lights.data(), scene_data->_SpotLights,
                                    spot_count * sizeof(ShaderSpotlLightData));
                    if (point_count > 0u)
                        std::memcpy(point_ies.data(), scene_data->_PointIES, point_count * sizeof(ShaderPunctualIESData));
                    if (spot_count > 0u)
                        std::memcpy(spot_ies.data(), scene_data->_SpotIES, spot_count * sizeof(ShaderPunctualIESData));
                }
                u64 lighting_signature = Hash::kFnv1a64OffsetBasis;
                const auto hash_bytes = [&lighting_signature](const void *value, size_t size)
                {
                    lighting_signature = Hash::Fnv1a64(value, size, lighting_signature);
                };
                hash_bytes(&_local_lights_enabled, sizeof(_local_lights_enabled));
                hash_bytes(&_max_local_lights, sizeof(_max_local_lights));
                if (use_atlas)
                    hash_bytes(&use_atlas, sizeof(use_atlas)); // Enter/leave trial without consuming incompatible history.
                if (scene_data != nullptr)
                {
                    hash_bytes(&scene_data->_atmosphere_sun_lut_plus_one, sizeof(scene_data->_atmosphere_sun_lut_plus_one));
                    hash_bytes(&point_count, sizeof(point_count));
                    hash_bytes(&spot_count, sizeof(spot_count));
                    hash_bytes(point_lights.data(), point_count * sizeof(ShaderDirectionalAndPointLightData));
                    hash_bytes(spot_lights.data(), spot_count * sizeof(ShaderSpotlLightData));
                    hash_bytes(point_ies.data(), point_count * sizeof(ShaderPunctualIESData));
                    hash_bytes(spot_ies.data(), spot_count * sizeof(ShaderPunctualIESData));
                    const bool overflow = _local_lights_enabled && point_count + spot_count > _max_local_lights;
                    if (overflow && !_local_light_overflow)
                        LOG_WARNING("[VolumetricFog] {} punctual lights exceed cap {}; truncating",
                            point_count + spot_count, _max_local_lights);
                    _local_light_overflow = overflow;
                }
                if (_history_state != nullptr && _history_state->_local_lighting_signature != lighting_signature)
                {
                    _history_valid = false;
                    _history_state->_local_lighting_signature = lighting_signature;
                }
                auto *environment_sh = environment_sh_handle.IsValid()
                                           ? graph.Resolve<GPUBuffer>(environment_sh_handle)
                                           : nullptr;
                const f32 fog_far = std::max(cam->Near() * 1.001f, std::min(cam->Far(), _fog_distance));
                volumetric_fog_snapshot->SetMatrix(props._matrix_iv, MatrixInverse(cam->GetView()));
                volumetric_fog_snapshot->SetMatrix(props._matrix_ip, MatrixInverse(cam->GetProjNoJitter()));
                const VolumetricFogHistory empty_history;
                const auto &history = _history_state != nullptr ? *_history_state : empty_history;
                volumetric_fog_snapshot->SetMatrix(props._matrix_pre_v, history._prev_view);
                volumetric_fog_snapshot->SetMatrix(props._matrix_pre_p, history._prev_proj);
                volumetric_fog_snapshot->SetFloat(props._cam_near, cam->Near());
                volumetric_fog_snapshot->SetFloat(props._cam_far, fog_far);
                volumetric_fog_snapshot->SetFloat(props._prev_cam_near, history._prev_near);
                volumetric_fog_snapshot->SetFloat(props._prev_cam_far, history._prev_far);
                volumetric_fog_snapshot->SetBool(props._temporal_reprojection, _temporal_reprojection && _history_valid && !use_atlas);
                volumetric_fog_snapshot->SetBool(props._has_main_light_shadow, shadow_handle.IsValid());
                volumetric_fog_snapshot->SetBool(props._has_spot_light_shadow, spot_shadow_handle.IsValid());
                volumetric_fog_snapshot->SetBool(props._has_point_light_shadow, point_shadow_handle.IsValid());
                if (point_shadow_handle.IsValid())
                    volumetric_fog_snapshot->SetTexture(injection_kernel, props._point_light_shadow_maps,
                        graph.Resolve<Texture>(point_shadow_handle));
                if (spot_shadow_handle.IsValid())
                    volumetric_fog_snapshot->SetTexture(injection_kernel, props._add_light_shadow_maps,
                        graph.Resolve<Texture>(spot_shadow_handle));
                volumetric_fog_snapshot->SetBool(props._has_environment_sh, environment_sh != nullptr);
                volumetric_fog_snapshot->SetFloat(props._environment_intensity, _environment_intensity);
                volumetric_fog_snapshot->SetVector(props._cam_pos, cam->Position());
                //_volumetric_fog->SetVector("_zmax_uv_scale", maxz_sample_uv_scale);
                volumetric_fog_snapshot->SetTexture(injection_kernel, props._volumetric_light, cur_light);
                volumetric_fog_snapshot->SetTexture(injection_kernel, props._history_volumetric_light, history_light);
                if (shadow_handle.IsValid())
                    volumetric_fog_snapshot->SetTexture(injection_kernel, props._main_light_shadow_map,
                                                 main_light_shadow_map);
                if (environment_sh != nullptr)
                    volumetric_fog_snapshot->SetBuffer(injection_kernel, props._environment_sh, environment_sh);
                auto [x,y,z] = volumetric_fog_snapshot->CalculateDispatchNum(injection_kernel, cur_light->Width(),
                                                                      cur_light->Height(), cur_light->Depth());
                volumetric_fog_snapshot->SetTexture(injection_kernel, props._fog_medium, medium_texture);
                cmd->Dispatch(volumetric_fog_snapshot.get(), injection_kernel, x, y, z);
                cmd->UavBarrier(medium_texture);
                cmd->UavBarrier(cur_light);
                volumetric_fog_snapshot->SetTexture(_local_light_kernel, props._fog_medium, medium_texture);
                volumetric_fog_snapshot->SetTexture(_local_light_kernel, props._volumetric_light, cur_light);
                volumetric_fog_snapshot->SetTexture(_local_light_kernel, props._blue_noise, blue_noise.get());
                if (spot_shadow_handle.IsValid())
                    volumetric_fog_snapshot->SetTexture(_local_light_kernel, props._add_light_shadow_maps,
                        graph.Resolve<Texture>(spot_shadow_handle));
                if (point_shadow_handle.IsValid())
                    volumetric_fog_snapshot->SetTexture(_local_light_kernel, props._point_light_shadow_maps,
                        graph.Resolve<Texture>(point_shadow_handle));
                _local_light_count = 0u;
                _local_light_froxel_count = 0u;
                cmd->BeginProfiler("VolumetricFog_LocalLights");
                if (_local_lights_enabled && scene_data != nullptr)
                {
                    Vector<i32> bounds_min_vec(4u, 0);
                    Vector<i32> bounds_size_vec(4u, 0);
                    const std::array<u32, 2> counts{point_count, spot_count};
                    for (u32 light_type = 0u; light_type < 2u; ++light_type)
                    {
                        const u32 count = counts[light_type];
                        for (u32 light_index = 0u; light_index < count && _local_light_count < _max_local_lights;
                             ++light_index)
                        {
                            const auto position = light_type == 0u ? point_lights[light_index]._LightPos
                                : spot_lights[light_index]._LightPos;
                            const f32 range = light_type == 0u ? point_lights[light_index]._LightParam0
                                : spot_lights[light_index]._Rdius;
                            const auto bounds = _bounded_local_lights
                                ? CalculateFroxelBounds(position, range, cam->GetView(), cam->GetProjNoJitter(),
                                    cam->Near(), fog_far, _voxel_num)
                                : FroxelBounds{Vector3UInt(0u, 0u, 0u), _voxel_num};
                            ++_local_light_count;
                            _local_light_froxel_count += bounds.Count();
                            if (bounds.IsEmpty())
                                continue;
                            const auto size = bounds._max - bounds._min;
                            bounds_min_vec[0] = static_cast<i32>(bounds._min.x);
                            bounds_min_vec[1] = static_cast<i32>(bounds._min.y);
                            bounds_min_vec[2] = static_cast<i32>(bounds._min.z);
                            bounds_size_vec[0] = static_cast<i32>(size.x);
                            bounds_size_vec[1] = static_cast<i32>(size.y);
                            bounds_size_vec[2] = static_cast<i32>(size.z);
                            volumetric_fog_snapshot->SetInt(props._local_light_index, light_index);
                            volumetric_fog_snapshot->SetInt(props._local_light_type, light_type);
                            volumetric_fog_snapshot->SetInts(props._bounds_min, bounds_min_vec);
                            volumetric_fog_snapshot->SetInts(props._bounds_size, bounds_size_vec);
                            const auto [lx, ly, lz] = volumetric_fog_snapshot->CalculateDispatchNum(_local_light_kernel,
                                size.x, size.y, size.z);
                            cmd->Dispatch(volumetric_fog_snapshot.get(), _local_light_kernel, lx, ly, lz);
                            // UAV RMW is ordered between lights; dispatch snapshots retain each light's constants.
                            cmd->UavBarrier(cur_light);
                        }
                    }
                }
                cmd->EndProfiler();
                if (_temporal_reprojection && _history_valid && !use_atlas && !atmosphere)
                {
                    const auto volumetric_fog_snapshot = _volumetric_fog.Get();
                    volumetric_fog_snapshot->SetTexture(_temporal_kernel, props._volumetric_light, cur_light);
                    volumetric_fog_snapshot->SetTexture(_temporal_kernel, props._history_volumetric_light, history_light);
                    const auto [tx, ty, tz] = volumetric_fog_snapshot->CalculateDispatchNum(_temporal_kernel,
                        _voxel_num.x, _voxel_num.y, _voxel_num.z);
                    cmd->Dispatch(volumetric_fog_snapshot.get(), _temporal_kernel, tx, ty, tz);
                    cmd->UavBarrier(cur_light);
                }
                if (_history_state != nullptr)
                {
                    _history_state->_prev_proj = cam->GetProjNoJitter();
                    _history_state->_prev_view = cam->GetView();
                    _history_state->_prev_position = cam->Position();
                    _history_state->_prev_forward = cam->Forward();
                    _history_state->_prev_near = cam->Near();
                    _history_state->_prev_far = fog_far;
                    _history_state->_valid = !atmosphere;
                    _history_state->_is_cur_a = !_history_state->_is_cur_a;
                }
            });
            if (atmosphere)
            {
                rendering_data._rg_handles._local_fog_source = _inject_handle;
                return; // The RGB atmosphere integration consumes the unintegrated local source.
            }
            const auto fog_accum = graph.Import(_accum_texture);
            graph.SetTextureDebugSemantic(fog_accum, EVolumeTextureAlphaInterpretation::kAccumulatedTransmittance);
            graph.AddPass("VolumetricFog_LightIntegration", RDG::PassDesc(RDG::EPassType::kCompute), [&, this, fog_accum](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(_inject_handle, EResourceUsage::kWriteUAV);
                _accum_handle = builder.Write(fog_accum, EResourceUsage::kWriteUAV);
                rendering_data._rg_handles._volumetric_fog_accum = _accum_handle;
            },
            [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                const auto volumetric_fog_snapshot = _volumetric_fog.Get();
                auto *cur_light = graph.Resolve<Texture3D>(_inject_handle);
                auto *accum_tex = graph.Resolve<Texture3D>(_accum_handle);
                if (cur_light == nullptr || accum_tex == nullptr)
                    return;
                // const Camera* cam = Camera::sSelected? Camera::sSelected : data._view._camera;
                // _volumetric_fog->SetMatrix("_matrix_iv",MatrixInverse(cam->GetView()));
                // _volumetric_fog->SetMatrix("_matrix_ip",MatrixInverse(cam->GetProjNoJitter()));
                // _volumetric_fog->SetFloat("_cam_near", cam->Near());
                // _volumetric_fog->SetFloat("_cam_far", cam->Far());
                // _volumetric_fog->SetVector("_cam_pos", cam->Position());
                const auto &props = VolumetricFogPropertyIds::Get();
                volumetric_fog_snapshot->SetTexture(_light_integration_kernel, props._volumetric_light, cur_light);
                volumetric_fog_snapshot->SetTexture(_light_integration_kernel, props._fog_accum, accum_tex);
                auto [x,y,z] = volumetric_fog_snapshot->CalculateDispatchNum(_light_integration_kernel, cur_light->Width(), cur_light->Height(), cur_light->Depth());
                cmd->Dispatch(volumetric_fog_snapshot.get(), _light_integration_kernel, x, y, 1);
            });
            if (_debug_voxel_pos || _debug_extinction)
            {
                graph.AddPass("Debug Ray", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
                            {
                    builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                    builder.Read(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                    builder.Read(_inject_handle);
                    rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
                    rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
                }, 
                [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
                            { 
                    auto *cur_light = graph.Resolve<Texture3D>(_inject_handle);
                    if (cur_light == nullptr)
                        return;
                    auto w = cur_light->Width();
                    auto h = cur_light->Height();
                    auto d = cur_light->Depth();
                    const auto &props = VolumetricFogPropertyIds::Get();
                    _debug_material->SetVector(props._grid_num, Vector4Int(w,h,d,1));
                    _debug_material->SetFloat(props._debug_extinction, _debug_extinction ? 1.0f : 0.0f);
                    _debug_material->SetTexture(props._voxel_src, cur_light);
                    cmd->SetRenderTarget(data._rg_handles._color_target,data._rg_handles._depth_target);
                    cmd->DrawProcedural(_debug_material.get(), 1u, 2u,w*h*d);
                });
            }

        }
        #pragma endregion

        VolumetricFogCompositePass::VolumetricFogCompositePass() : RenderPass("VolumetricFog_Composite")
        {
            _event = ERenderPassEvent::kAfterSkybox;
            auto shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/volumetric_fog_composite.alasset");
            _composite_material = MakeRef<Material>(shader.get(), "VolumetricFogComposite");
        }

        void VolumetricFogCompositePass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
        {
            const auto *cb = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
            if ((cb && cb->_atmosphere_transport_enabled > .5f) ||
                !rendering_data._rg_handles._volumetric_fog_accum.IsValid())
                return;
            const auto fog_handle = rendering_data._rg_handles._volumetric_fog_accum;
            const auto depth_handle = rendering_data._rg_handles._depth_tex;
            graph.AddPass(_name, RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(fog_handle);
                builder.Read(depth_handle);
                if (rendering_data._rg_handles._environment_transmittance_lut.IsValid())
                    builder.Read(rendering_data._rg_handles._environment_transmittance_lut, EResourceUsage::kReadSRV);
                if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                    builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
                // Keep the existing sky/opaque color as the blend destination without sampling it as an SRV.
                rendering_data._rg_handles._color_target = builder.WriteAfter(rendering_data._rg_handles._color_target,
                                                                             EResourceUsage::kWriteRTV);
            }, [this, fog_handle, depth_handle](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
            {
                const auto &props = VolumetricFogPropertyIds::Get();
                _composite_material->SetTexture(props._volumetric_fog_accum, graph.Resolve<Texture>(fog_handle));
                _composite_material->SetTexture(props._camera_depth_texture, graph.Resolve<Texture>(depth_handle));
                const auto *cam = data._view._camera;
                _composite_material->SetFloat(props._fog_far, std::max(cam->Near() * 1.001f,
                                                                  std::min(cam->Far(), _fog_distance)));
                cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(data._rg_handles._color_target);
                cmd->DrawFullScreenQuad(_composite_material.get());
            });
        }
        
        #pragma region VolumetricFog
        VolumetricFog::VolumetricFog() : RenderFeature("VolumetricFog")
        {
            BufferDesc volume_desc;
            volume_desc._target = EGPUBufferTarget::kStructured;
            volume_desc._element_size = sizeof(LocalFogVolumeData);
            volume_desc._element_num = kMaxLocalFogVolumes;
            volume_desc._is_random_write = false;
            volume_desc._is_create_uav = false;
            _local_fog_buffer = GPUBuffer::Create(volume_desc, "VolumetricFogLocalVolumes");
            _volumetric_fog_pass = MakeScope<VolumetricFogPass>();
            _composite_pass = MakeScope<VolumetricFogCompositePass>();
            _volumetric_fog_cs =
                    AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/volumetric_light.alasset");
            const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
            volumetric_fog_cs_snapshot->SetFloat("_FogDensity", _fog_density);
            volumetric_fog_cs_snapshot->SetFloat("_fog_height", _fog_height);
            volumetric_fog_cs_snapshot->SetFloat("_height_falloff", _height_falloff);
            volumetric_fog_cs_snapshot->SetFloat("_temporal_current_weight", _blend_factor);
            volumetric_fog_cs_snapshot->SetBool("_temporal_reprojection", _temporal_reprojection);
            volumetric_fog_cs_snapshot->SetFloat("_intensity", _intensity);
            volumetric_fog_cs_snapshot->SetFloat("_ambient_intensity", _ambient_intensity);
            volumetric_fog_cs_snapshot->SetFloat("_g", _g);
            _volumetric_fog_pass->_volumetric_fog = _volumetric_fog_cs;
            _volumetric_fog_pass->_light_injection_kernel = volumetric_fog_cs_snapshot->FindKernel("LightInjection");
            _volumetric_fog_pass->_local_light_kernel = volumetric_fog_cs_snapshot->FindKernel("LocalLightInjection");
            _volumetric_fog_pass->_temporal_kernel = volumetric_fog_cs_snapshot->FindKernel("TemporalLighting");
            _volumetric_fog_pass->_light_integration_kernel = volumetric_fog_cs_snapshot->FindKernel("LightIntegration");
            const auto blue_noise_path = EnginePath::kEngineTexturePath + "blue_noise.alasset";
            auto blue_noise = AssetSystem::Get().GetHandle<Texture2D>(blue_noise_path).ResolveMutableSnapshot();
            volumetric_fog_cs_snapshot->SetTexture(_volumetric_fog_pass->_light_injection_kernel, "_BlueNoise", blue_noise.get());
            _volumetric_fog_pass->_voxel_num = _voxel_num;
        }
        
        VolumetricFog::~VolumetricFog()
        {

        }

        void VolumetricFog::UpdateLocalFogVolumes(const RenderPassContext &rendering_data)
        {
            Vector<LocalFogVolumeData> volumes;
            u32 enabled_count = 0u;
            if (rendering_data._scene_data._scene != nullptr)
            {
                const auto &registry = rendering_data._scene_data._scene->GetRegister();
                u32 volume_index = 0u;
                for (const auto &volume : registry.View<ECS::LocalFogVolumeComponent>())
                {
                    const auto entity = registry.GetEntity<ECS::LocalFogVolumeComponent>(volume_index++);
                    const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
                    if (!registry.IsEntityEnabled(entity) ||
                        !registry.IsComponentEnabled<ECS::LocalFogVolumeComponent>(entity) ||
                        !volume._enabled || transform == nullptr)
                        continue;
                    const auto scale = transform->GetRenderScale();
                    if (std::abs(scale.x) < 1e-4f || std::abs(scale.y) < 1e-4f || std::abs(scale.z) < 1e-4f)
                        continue;
                    if (++enabled_count > kMaxLocalFogVolumes)
                        continue;
                    LocalFogVolumeData data;
                    const auto &local_to_world = transform->GetRenderWorldMatrix();
                    data._world_to_local = MatrixInverse(local_to_world);
                    if (_debug_local_fog_bounds)
                    {
                        const Color color(0.3f, 0.8f, 1.0f, 1.0f);
                        if (volume._shape == ECS::ELocalFogVolumeShape::kBox)
                        {
                            for (u32 corner = 0u; corner < 8u; ++corner)
                            {
                                const Vector3f local((corner & 1u) ? 0.5f : -0.5f,
                                    (corner & 2u) ? 0.5f : -0.5f, (corner & 4u) ? 0.5f : -0.5f);
                                for (u32 axis = 0u; axis < 3u; ++axis)
                                {
                                    if (corner & (1u << axis))
                                        continue;
                                    auto other = local;
                                    other[axis] = 0.5f;
                                    Gizmo::DrawLine(TransformCoord(local_to_world, local),
                                        TransformCoord(local_to_world, other), color);
                                }
                            }
                        }
                        else
                        {
                            for (u32 axis = 0u; axis < 3u; ++axis)
                            {
                                for (u32 segment = 0u; segment < 32u; ++segment)
                                {
                                    const f32 angle_a = segment * 6.2831853f / 32.0f;
                                    const f32 angle_b = (segment + 1u) * 6.2831853f / 32.0f;
                                    Vector3f a = Vector3f::kZero, b = Vector3f::kZero;
                                    a[(axis + 1u) % 3u] = std::cos(angle_a);
                                    a[(axis + 2u) % 3u] = std::sin(angle_a);
                                    b[(axis + 1u) % 3u] = std::cos(angle_b);
                                    b[(axis + 2u) % 3u] = std::sin(angle_b);
                                    Gizmo::DrawLine(TransformCoord(local_to_world, a),
                                        TransformCoord(local_to_world, b), color);
                                }
                            }
                        }
                    }
                    data._density = std::max(volume._density, 0.0f);
                    data._scattering_albedo = Vector3f(std::clamp(volume._scattering_albedo.x, 0.0f, 1.0f),
                        std::clamp(volume._scattering_albedo.y, 0.0f, 1.0f),
                        std::clamp(volume._scattering_albedo.z, 0.0f, 1.0f));
                    data._edge_fade = std::max(volume._edge_fade, 1e-4f);
                    data._shape = static_cast<u32>(volume._shape);
                    volumes.push_back(data);
                }
            }
            const bool medium_changed = volumes.size() != _previous_local_fog_volumes.size() ||
                (!volumes.empty() && std::memcmp(volumes.data(), _previous_local_fog_volumes.data(),
                                               volumes.size() * sizeof(LocalFogVolumeData)) != 0);
            if (medium_changed)
            {
                for (auto &entry : _histories)
                    entry.second._valid = false;
                _previous_local_fog_volumes = volumes;
            }
            const bool overflow = enabled_count > kMaxLocalFogVolumes;
            if (overflow && !_local_fog_overflow)
                LOG_WARNING("[VolumetricFog] Local volume count {} exceeds {}; truncating",
                    enabled_count, kMaxLocalFogVolumes);
            _local_fog_overflow = overflow;
            _volumetric_fog_pass->_local_fog_count = static_cast<u32>(volumes.size());
            _local_fog_volume_count = static_cast<u32>(volumes.size());
            // Keep a valid initialized binding even when there are no volumes.
            if (volumes.empty())
                volumes.push_back(LocalFogVolumeData{});
            _local_fog_buffer->SetData(volumes);
            _volumetric_fog_pass->_local_fog_buffer = _local_fog_buffer;
        }

        VolumetricFogHistory &VolumetricFog::UpdateFroxelResolution(u64 view_id, u64 frame_index,
                                                                   u32 viewport_width, u32 viewport_height, u32 z_slices)
        {
            const u32 tile_size = std::clamp(_xy_tile_size, 1u, 32u);
            const u32 slice_count = std::clamp(z_slices, 16u, 256u);
            _voxel_num = Vector3UInt(
                std::max(1u, (viewport_width + tile_size - 1u) / tile_size),
                std::max(1u, (viewport_height + tile_size - 1u) / tile_size),
                slice_count);
            const std::array<u64,4> key{view_id,_voxel_num.x,_voxel_num.y,_voxel_num.z};
            auto &entry = _histories[key];
            entry._last_used_frame = frame_index;
            // Retain normal + one temporary resolution; bound interactive resize memory.
            while (std::count_if(_histories.begin(),_histories.end(),
                [view_id](const auto &item){return item.first[0]==view_id;})>2)
            {
                auto oldest = _histories.end();
                for (auto it=_histories.begin();it!=_histories.end();++it)
                    if(it->first[0]==view_id && it->first!=key &&
                       (oldest==_histories.end() || it->second._last_used_frame<oldest->second._last_used_frame))
                        oldest=it;
                if(oldest==_histories.end()) break;
                _histories.erase(oldest);
            }
            if (!entry._accum || !entry._medium || !entry._light_a || !entry._light_b)
            {
                entry._accum = CreateAccumTexture(_voxel_num);
                entry._medium = CreateLightTexture(_voxel_num, "VolumetricFogMedium");
                entry._light_a = CreateLightTexture(_voxel_num, std::format("VolumetricLight_{}_A",view_id));
                entry._light_b = CreateLightTexture(_voxel_num, std::format("VolumetricLight_{}_B",view_id));
                entry._valid = false;
            }
            _accum_texture = entry._accum;
            _medium_texture = entry._medium;
            _scratch_light_a = entry._light_a;
            _scratch_light_b = entry._light_b;
            _volumetric_fog_pass->_voxel_num = _voxel_num;
            return entry;
        }

        bool VolumetricFog::SupportsView(const ResolvedRenderViewConfig &view_config) const
        {
            return view_config._path == ERenderPath::kDeferred && view_config._purpose == ERenderPurpose::kCamera &&
                   view_config._is_perspective;
        }

        void VolumetricFog::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                            const ResolvedRenderViewConfig &view_config)
        {
            const Camera *camera = rendering_data._view._camera;
            if (camera == nullptr)
                return;
            // Volumetric fog is a perspective 3D effect. Orthographic cameras (2D games,
            // isometric views) have no meaningful froxel depth distribution, and height fog
            // would darken sprites by their screen position. Keep the shader path disabled.
            if (!view_config._is_perspective)
            {
                if (rendering_data._view._p_per_camera_cbuf != nullptr)
                {
                    auto *camera_data = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
                    camera_data->_volumetric_fog_enabled = 0.0f;
                }
                return;
            }
            const auto *environment = rendering_data._scene_data._environment;
            const auto *clouds = environment ? &environment->_clouds : nullptr;
            const bool use_hybrid_grid = clouds && clouds->_height_fog_hybrid;
            auto &view_history = UpdateFroxelResolution(rendering_data._view._view_id, rendering_data._frame._frame_index,
                rendering_data._view._width, rendering_data._view._height,
                use_hybrid_grid ? clouds->_height_fog_near_z_slices : _z_slice_count);
            UpdateLocalFogVolumes(rendering_data);
            const bool use_airlight_profile = clouds && std::isfinite(clouds->_cloud_airlight_distance) &&
                clouds->_cloud_airlight_distance > 0.0f;
            const f32 legacy_distance = use_airlight_profile ? std::clamp(clouds->_cloud_airlight_distance, 1.0f, 10000.0f) : _fog_distance;
            const bool hybrid = clouds && clouds->_height_fog_hybrid && _medium_debug_mode != 2u;
            const auto bounded = [](f32 value, f32 lo, f32 hi, f32 fallback)
            { return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback; };
            const f32 global_reach = hybrid && clouds->_height_fog_far_distance > 0.f
                ? bounded(clouds->_height_fog_far_distance, 1.f, 2000000.f, legacy_distance) : legacy_distance;
            const f32 distance = hybrid
                ? std::min(global_reach, bounded(clouds->_height_fog_near_distance, 1.f, 10000.f, 200.f))
                : legacy_distance;
            const f32 base_density = use_airlight_profile && std::isfinite(clouds->_cloud_airlight_density)
                ? std::clamp(clouds->_cloud_airlight_density, 0.0f, 1.0f) : _fog_density;
            const auto &weather = rendering_data._scene_data._weather;
            const f32 density = weather._fog_weight > 0 ? std::lerp(base_density, weather._fog_density, weather._fog_weight) : base_density;
            const f32 falloff = use_airlight_profile && std::isfinite(clouds->_cloud_airlight_height_falloff)
                ? std::clamp(clouds->_cloud_airlight_height_falloff, 0.0f, 1.0f) : _height_falloff;
            const f32 anisotropy = use_airlight_profile && std::isfinite(clouds->_cloud_airlight_anisotropy)
                ? std::clamp(clouds->_cloud_airlight_anisotropy, -0.95f, 0.95f) : _g;
            const f32 base_layer0_density = hybrid && clouds->_height_fog_primary_density >= 0.f
                ? bounded(clouds->_height_fog_primary_density, 0.f, 10.f, base_density) : base_density;
            const f32 layer0_density = weather._fog_weight > 0
                ? std::lerp(base_layer0_density, weather._fog_density, weather._fog_weight) : base_layer0_density;
            const f32 layer0_base = hybrid
                ? bounded(clouds->_height_fog_primary_base, -100000.f, 100000.f, _fog_height) : _fog_height;
            const f32 layer0_falloff = hybrid && clouds->_height_fog_primary_falloff >= 0.f
                ? bounded(clouds->_height_fog_primary_falloff, 0.f, 1.f, falloff) : falloff;
            const f32 layer1_density = hybrid ? bounded(clouds->_height_fog_second_density, 0.f, 10.f, 0.f) : 0.f;
            const f32 layer1_base = hybrid ? bounded(clouds->_height_fog_second_base, -100000.f, 100000.f, 0.f) : 0.f;
            const f32 layer1_falloff = hybrid ? bounded(clouds->_height_fog_second_falloff, 0.f, 1.f, .0015f) : 0.f;
            const bool spherical = hybrid && clouds->_height_fog_spherical;
            const f32 far_ambient = hybrid ? bounded(clouds->_height_fog_far_ambient, 0.f, 10.f, .05f) : 0.f;
            const f32 far_sun = hybrid ? bounded(clouds->_height_fog_far_sun, 0.f, 10.f, 0.f) : 0.f;
            const std::array<f32, 28> fog_settings{density, _fog_height, falloff, _intensity,
                _ambient_intensity, anisotropy, _blend_factor, f32(_medium_debug_mode), f32(_max_local_lights),
                _local_light_shadows ? 1.0f : 0.0f, _jitter_enabled ? 1.0f : 0.0f,
                _local_light_intensity, _local_light_supersampling ? 1.0f : 0.0f,
                hybrid ? 1.f : 0.f, spherical ? 1.f : 0.f,
                layer0_density, layer0_base, layer0_falloff, layer1_density, layer1_base,
                layer1_falloff, far_ambient, far_sun,
                spherical ? clouds->_planet_radius_km : 0.f,
                spherical ? clouds->_planet_atmosphere_height_km : 0.f,
                spherical ? clouds->_planet_anchor_x_m : 0.f,
                spherical ? clouds->_planet_anchor_y_m : 0.f,
                spherical ? clouds->_planet_anchor_z_m : 0.f};
            if (fog_settings != _previous_fog_settings)
            {
                for (auto &entry : _histories)
                    entry.second._valid = false;
                _previous_fog_settings = fog_settings;
            }
            const auto &props = VolumetricFogPropertyIds::Get();
            const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
            volumetric_fog_cs_snapshot->SetFloat(props._jitter_scale, _jitter_enabled ? .8f : 0.0f);
            volumetric_fog_cs_snapshot->SetFloat(props._local_light_intensity, _local_light_intensity);
            volumetric_fog_cs_snapshot->SetBool(props._local_light_supersampling, _local_light_supersampling);
            volumetric_fog_cs_snapshot->SetFloat(props._fog_density, density);
            volumetric_fog_cs_snapshot->SetFloat(props._fog_height, _fog_height);
            volumetric_fog_cs_snapshot->SetFloat(props._height_falloff, falloff);
            volumetric_fog_cs_snapshot->SetFloat(props._intensity, _intensity);
            volumetric_fog_cs_snapshot->SetFloat(props._ambient_intensity, _ambient_intensity);
            volumetric_fog_cs_snapshot->SetFloat(props._g, anisotropy);
            volumetric_fog_cs_snapshot->SetFloat(props._temporal_current_weight, _blend_factor);
            volumetric_fog_cs_snapshot->SetInt(props._medium_debug_mode, _medium_debug_mode);
            volumetric_fog_cs_snapshot->SetBool(props._local_lights_enabled, _local_lights_enabled);
            volumetric_fog_cs_snapshot->SetBool(props._local_light_shadows, _local_light_shadows);
            const u64 frame_index = rendering_data._frame._frame_index;
            std::erase_if(_histories, [frame_index](const auto &entry)
            {
                return frame_index > entry.second._last_used_frame && frame_index - entry.second._last_used_frame > 120u;
            });
            const f32 fog_far = std::max(camera->Near() * 1.001f, std::min(camera->Far(), distance));
            if (rendering_data._view._p_per_camera_cbuf != nullptr)
            {
                auto *camera_data = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
                camera_data->_volumetric_fog_far = fog_far;
                camera_data->_volumetric_fog_enabled = 1.0f;
                const f32 far_reach = std::max(fog_far, std::min(camera->Far(), global_reach));
                camera_data->_HeightFogLayer0 = Vector4f(std::max(layer0_density, 0.f)*.01f, layer0_base, layer0_falloff,
                                                       _medium_debug_mode != 2u ? 1.f : 0.f);
                camera_data->_HeightFogLayer1 = Vector4f(layer1_density*.01f, layer1_base, layer1_falloff, 0.f);
                camera_data->_HeightFogParams = Vector4f(hybrid ? 1.f : 0.f, spherical ? 1.f : 0.f,
                                                         far_reach, std::clamp(anisotropy, -.999f, .999f));
                camera_data->_HeightFogFarSource = Vector4f(far_ambient, far_ambient, far_ambient,
                                                            far_sun*std::max(_intensity, 0.f));
            }
            const bool temporal_allowed = _temporal_reprojection && !view_config._is_cubemap;
            VolumetricFogHistory *history_state = nullptr;
            Texture3D *cur_light = nullptr;
            Texture3D *history_light = nullptr;
            bool history_valid = false;
            if (view_config._is_cubemap)
            {
                cur_light = _scratch_is_cur_a ? _scratch_light_a.get() : _scratch_light_b.get();
                history_light = _scratch_is_cur_a ? _scratch_light_b.get() : _scratch_light_a.get();
                _scratch_is_cur_a = !_scratch_is_cur_a;
            }
            else
            {
                auto &history = view_history;
                const bool projection_changed = history._valid &&
                    (!MatrixNearlyEqual(camera->GetProjNoJitter(), history._prev_proj, 1e-4f) ||
                     std::abs(camera->Near() - history._prev_near) > 1e-4f ||
                     std::abs(fog_far - history._prev_far) > 1e-4f);
                const bool history_invalid = !history._valid || projection_changed ||
                    IsCameraCut(history, *camera, fog_far) || (temporal_allowed && !history._temporal_was_enabled);
                if (history_invalid)
                    history._valid = false;
                history_valid = temporal_allowed && history._valid;
                history_state = &history;
                cur_light = history._is_cur_a ? history._light_a.get() : history._light_b.get();
                history_light = history._is_cur_a ? history._light_b.get() : history._light_a.get();
                history._temporal_was_enabled = temporal_allowed;
            }
            if (!cur_light->IsReady() || !history_light->IsReady() || !_medium_texture->IsReady() ||
                !_accum_texture->IsReady() || !_local_fog_buffer->IsReady())
            {
                if (rendering_data._view._p_per_camera_cbuf != nullptr)
                {
                    auto *camera_data = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
                    camera_data->_volumetric_fog_enabled = 0.0f;
                }
                return;
            }
            if (_debug_local_light_bounds && rendering_data._view._p_per_scene_cbuf != nullptr)
            {
                const auto *lights = ConstantBuffer::As<CBufferPerSceneData>(rendering_data._view._p_per_scene_cbuf);
                Vector4f active_light_count = Vector4f::kZero;
                std::memcpy(&active_light_count, &lights->_ActiveLightCount, sizeof(active_light_count));
                const u32 point_count = std::min(static_cast<u32>(kMaxPointLight), static_cast<u32>(active_light_count.y));
                const u32 spot_count = std::min(static_cast<u32>(kMaxSpotLight), static_cast<u32>(active_light_count.z));
                std::array<ShaderDirectionalAndPointLightData, kMaxPointLight> point_lights;
                std::array<ShaderSpotlLightData, kMaxSpotLight> spot_lights;
                if (point_count > 0u)
                    std::memcpy(point_lights.data(), lights->_PointLights,
                                point_count * sizeof(ShaderDirectionalAndPointLightData));
                if (spot_count > 0u)
                    std::memcpy(spot_lights.data(), lights->_SpotLights, spot_count * sizeof(ShaderSpotlLightData));
                const std::array<u32, 2> counts{point_count, spot_count};
                for (u32 type = 0u; type < 2u; ++type)
                {
                    const u32 count = counts[type];
                    for (u32 index = 0u; index < count; ++index)
                    {
                        const Vector3f position = type == 0u ? point_lights[index]._LightPos
                            : spot_lights[index]._LightPos;
                        const f32 range = type == 0u ? point_lights[index]._LightParam0
                            : spot_lights[index]._Rdius;
                        const auto bounds = CalculateFroxelBounds(position, range, camera->GetView(),
                            camera->GetProjNoJitter(), camera->Near(), fog_far, _voxel_num);
                        if (bounds.IsEmpty())
                            continue;
                        Vector3f corners[8];
                        const auto inverse_projection = MatrixInverse(camera->GetProjNoJitter());
                        const auto inverse_view = MatrixInverse(camera->GetView());
                        for (u32 corner = 0u; corner < 8u; ++corner)
                        {
                            const f32 x = f32((corner & 1u) ? bounds._max.x : bounds._min.x) / _voxel_num.x;
                            const f32 y = f32((corner & 2u) ? bounds._max.y : bounds._min.y) / _voxel_num.y;
                            const f32 z = f32((corner & 4u) ? bounds._max.z : bounds._min.z) / _voxel_num.z;
                            auto ray = TransformVector(inverse_projection, Vector4f(x * 2 - 1, y * 2 - 1, 1, 1));
                            ray /= ray.w;
                            const f32 depth = camera->Near() * std::pow(fog_far / camera->Near(), z);
                            corners[corner] = TransformCoord(inverse_view, Vector3f(ray.xyz) * (depth / ray.z));
                        }
                        for (u32 corner = 0u; corner < 8u; ++corner)
                            for (u32 axis = 0u; axis < 3u; ++axis)
                                if (!(corner & (1u << axis)))
                                    Gizmo::DrawLine(corners[corner], corners[corner | (1u << axis)],
                                        Color(1.0f, .6f, .1f, 1.0f));
                    }
                }
            }
            _volumetric_fog_pass->_debug_voxel_pos = _debug_voxel_pos;
            _volumetric_fog_pass->_debug_extinction = _debug_extinction || _medium_debug_mode == 3u;
            _volumetric_fog_pass->_fog_distance = distance;
            _volumetric_fog_pass->_temporal_reprojection = temporal_allowed;
            _volumetric_fog_pass->_history_valid = history_valid;
            _volumetric_fog_pass->_history_state = history_state;
            _volumetric_fog_pass->_environment_intensity =
                rendering_data._scene_data._environment != nullptr && rendering_data._scene_data._environment->_enable_ibl
                    ? rendering_data._scene_data._environment->_intensity
                    : 0.0f;
            _composite_pass->_fog_distance = distance;
            _volumetric_fog_pass->_cur_light_texture = cur_light;
            _volumetric_fog_pass->_history_light_texture = history_light;
            _volumetric_fog_pass->_accum_texture = _accum_texture.get();
            _volumetric_fog_pass->_medium_texture = _medium_texture.get();
            _volumetric_fog_pass->_local_lights_enabled = _local_lights_enabled;
            _volumetric_fog_pass->_bounded_local_lights = _bounded_local_lights;
            _volumetric_fog_pass->_max_local_lights = std::min(_max_local_lights, 8u);
            _debug_light_texture = cur_light;
            renderer.EnqueuePass(_volumetric_fog_pass.get());
            renderer.EnqueuePass(_composite_pass.get());
        }
        u32 VolumetricFog::GetLocalLightCount() const { return _volumetric_fog_pass->_local_light_count; }
        u64 VolumetricFog::GetLocalLightFroxelCount() const { return _volumetric_fog_pass->_local_light_froxel_count; }

        void VolumetricFog::OnPropertyChanged(const PropertyInfo &prop)
        {
            const auto &props = VolumetricFogPropertyIds::Get();
            if(prop.Name() == "_fog_density")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._fog_density, _fog_density);
            }
            else if (prop.Name() == "_fog_height")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._fog_height, _fog_height);
            }
            else if (prop.Name() == "_height_falloff")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._height_falloff, _height_falloff);
            }
            else if(prop.Name() == "_blend_factor")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._temporal_current_weight, _blend_factor);
            }
            else if (prop.Name() == "_temporal_reprojection")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetBool(props._temporal_reprojection, _temporal_reprojection);
                if (!_temporal_reprojection)
                {
                    for (auto &entry : _histories)
                    {
                        auto &history = entry.second;
                        history._valid = false;
                        history._temporal_was_enabled = false;
                    }
                }
            }
            else if (prop.Name() == "_g")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._g, _g);
            }
            else if (prop.Name() == "_intensity")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._intensity, _intensity);
            }
            else if (prop.Name() == "_ambient_intensity")
            {
                const auto volumetric_fog_cs_snapshot = _volumetric_fog_cs.Get();
                volumetric_fog_cs_snapshot->SetFloat(props._ambient_intensity, _ambient_intensity);
            }
        }
        #pragma endregion
    }// namespace Render
}// namespace Ailu
