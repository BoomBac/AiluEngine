#include "Render/RenderingData.h"
#include "Render/Texture.h"
#include "Render/Features/VolumetricClouds.h"
#include "Inc/Framework/Common/Application.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Inc/Framework/Common/JobSystem.h"
#include "Inc/Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Interface/ImportSettings.h"
#include "Inc/Framework/Math/Random.hpp"
#include "Inc/Render/Gizmo.h"
#include "Render/Camera.h"
#include "Inc/Render/Renderer.h"
#include "Render/CommandBuffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "pch.h"

#pragma region NoiseUtils
namespace
{
    using Ailu::u32;
    using Ailu::Math::Vector3UInt;

    static Vector3UInt FromLinearIndex(u32 id, Vector3UInt dim)
    {
        Vector3UInt index;
        index.z = id / (dim.x * dim.y);
        index.y = (id % (dim.x * dim.y)) / dim.x;
        index.x = id % dim.x;
        return index;
    }
}// namespace
#pragma endregion
namespace Ailu::Render
{
#pragma region VolumetricCloudsPass
    VolumetricCloudsPass::VolumetricCloudsPass(const VolumetricCloudsPass *shared_resources) : RenderPass("VolumetricCloudsPass")
    {
        if (shared_resources != nullptr)
        {
            // Static noise/shaders are shared; every View owns its output textures and temporal state.
            _event = shared_resources->_event;
            _global_cloud = shared_resources->_global_cloud;
            _shape_noise = shared_resources->_shape_noise;
            _detail_noise = shared_resources->_detail_noise;
            _blue_noise = shared_resources->_blue_noise;
            _curl_noise = shared_resources->_curl_noise;
            _weather_map = shared_resources->_weather_map;
            _noise_gen = shared_resources->_noise_gen;
            _cloud_gen = shared_resources->_cloud_gen;
            _cloud_main_kernel = shared_resources->_cloud_main_kernel;
            _cloud_reprojection_kernel = shared_resources->_cloud_reprojection_kernel;
            return;
        }
        //r覆盖率,g降雨概率,b类型(0.0层云，0.5积云，1.0积雨云)
        TextureImportSetting setting;
        setting._generate_mipmap = true;
        _weather_map =
                AssetSystem::Get().LoadSnapshot<Texture2D>(EnginePath::kEngineTexturePath + "weather_map.alasset", &setting);
        auto cloud_shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/global_volumetric_cloud.alasset");
        _global_cloud = MakeRef<Material>(cloud_shader.get(), "Runtime/VolumetricClouds");
        _event = ERenderPassEvent::kAfterMotionVector;
        _noise_gen = AssetSystem::Get().Load<ComputeShader>(
                "Shaders/hlsl/Compute/volumetric_noise_generator.alasset");
        _cloud_gen = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/volumetric_cloud.alasset");
        const auto cloud_gen_snapshot = _cloud_gen.Get();
        _cloud_main_kernel = cloud_gen_snapshot->FindKernel("CloudMain");
        _cloud_reprojection_kernel = cloud_gen_snapshot->FindKernel("CloudReprojection");
        cloud_gen_snapshot->EnableKeyword("_QUALITY_HIGH");
        u16 w = 128, h = w, d = w;
        TextureDesc desc;
        desc._width = w;
        desc._height = h;
        desc._depth = d;
        desc._mip_num = Texture::MaxMipmapCount(w,h,d);
        desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBA32);
        desc._is_readable = false;
        desc._is_random_access = true;
        desc._dimension = ETextureDimension::kTex3D;
        _shape_noise = Texture3D::Create(desc);
        _shape_noise->Name("VolumetricCloudsShapeNoise");
        _shape_noise->Apply();
        u16 thread_size_x, thread_size_y, thread_size_z;
        const auto noise_gen_snapshot = _noise_gen.Get();
        auto shape_kernel = noise_gen_snapshot->FindKernel("ShapeNoiseMain");
        noise_gen_snapshot->SetVector("_Size", Vector4f((f32) w, (f32) w, (f32) w, 0.f));
        noise_gen_snapshot->SetTexture(shape_kernel, "_OutNoise3D", _shape_noise.get());
        noise_gen_snapshot->GetThreadNum(shape_kernel, thread_size_x, thread_size_y, thread_size_z);
        auto cmd = CommandBufferPool::Get("CloudNoiseGen");
        cmd->Dispatch(noise_gen_snapshot.get(), shape_kernel, w / thread_size_x, h / thread_size_y, d / thread_size_z);
        w = h = d = 32;
        desc._width = w;
        desc._height = h;
        desc._depth = d;
        _detail_noise = Texture3D::Create(desc);
        _detail_noise->Name("VolumetricCloudsDetailNoise");
        _detail_noise->Apply();
        shape_kernel = noise_gen_snapshot->FindKernel("DetailNoiseMain");
        noise_gen_snapshot->SetVector("_Size", Vector4f((f32) w, (f32) w, (f32) w, 0.f));
        noise_gen_snapshot->SetTexture(shape_kernel, "_OutNoise3D", _detail_noise.get());
        cmd->Dispatch(noise_gen_snapshot.get(), shape_kernel, w / thread_size_x, h / thread_size_y, d / thread_size_z);
        TextureDesc curl_desc;
        curl_desc._width = 128;
        curl_desc._height = 128;
        curl_desc._mip_num = 1;
        curl_desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBA32);
        curl_desc._is_readable = false;
        curl_desc._is_random_access = true;
        _curl_noise = Texture2D::Create(curl_desc);
        _curl_noise->Apply();
        _curl_noise->Name("CurlNoise");
        auto curl_kernel = noise_gen_snapshot->FindKernel("CurlNoiseMain");
        noise_gen_snapshot->SetVector("_Size", Vector4f(128.0f, 128.0f, 1.0f / 128.0f, 1.0f / 128.0f));
        noise_gen_snapshot->SetTexture(curl_kernel, "_CurlOut", _curl_noise.get());
        noise_gen_snapshot->GetThreadNum(curl_kernel, thread_size_x, thread_size_y, thread_size_z);
        cmd->Dispatch(noise_gen_snapshot.get(), curl_kernel, 128 / thread_size_x, 128 / thread_size_y, 1);
        g_pGfxContext->ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
        _shape_noise->GenerateMipmap();
        _detail_noise->GenerateMipmap();
        _blue_noise = AssetSystem::Get().LoadSnapshot<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset");
    }
    VolumetricCloudsPass::~VolumetricCloudsPass()
    {
    }
    void VolumetricCloudsPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (rendering_data._view._camera == nullptr)
            return;

        const auto depth_handle = rendering_data._rg_handles._depth_tex;
        const auto sky_view_lut_handle = rendering_data._rg_handles._sky_view_lut;
        const auto motion_handle = rendering_data._rg_handles._motion_vector_tex;
        if (!depth_handle.IsValid() || !sky_view_lut_handle.IsValid())
        {
            _history_valid = false;
            return;
        }

        EnsureRenderTargets(rendering_data);
        UpdateShaderParams();

        const Camera &camera = *rendering_data._view._camera;
        const u64 camera_hash = rendering_data._view._view_id;
        const u64 frame_index = rendering_data._frame._frame_index;
        const Vector3f camera_position = camera.Position();
        const Vector3f camera_forward = camera.Forward();
        const Vector3f camera_up = camera.Up();
        const Vector4f camera_jitter = camera.GetJitter();
        const Vector2f current_uv_jitter(camera_jitter.z, camera_jitter.w);
        const bool changed_camera = _has_rendered && _history_camera_hash != camera_hash;
        const bool changed_dimensions = _history_width != rendering_data._view._width ||
                                        _history_height != rendering_data._view._height;
        const bool skipped_frame = _has_rendered && frame_index != _last_render_frame + 1u;
        const bool camera_cut = _has_rendered &&
            (Math::Magnitude(camera_position - _previous_position) > 1.0f ||
             Math::DotProduct(camera_forward, _previous_forward) < 0.5f ||
             Math::DotProduct(camera_up, _previous_up) < 0.5f ||
             static_cast<u8>(camera.Type()) != _previous_projection_type ||
             std::abs(camera.FovH() - _previous_fov) > 1.0f ||
             std::abs(camera.Aspect() - _previous_aspect) > 1.0e-3f ||
             std::abs(camera.Near() - _previous_near) > std::max(_previous_near, 1.0e-3f) * 0.1f ||
             std::abs(camera.Far() - _previous_far) > std::max(_previous_far, 1.0e-3f) * 0.1f);
        const bool cloud_settings_changed = _has_rendered &&
            (_params._height != _previous_height || _params._thickness != _previous_thickness ||
             _params._density_multply != _previous_density_multiplier || _params._threshold != _previous_threshold ||
             _params._params.w != _previous_type_offset || _params._params.z != _previous_speed ||
             _params._exposure != _previous_exposure || _params._base_pos.x != _previous_base_pos.x ||
             _params._base_pos.y != _previous_base_pos.y || _params._base_pos.z != _previous_base_pos.z ||
             _params._absorption.x != _previous_absorption.x || _params._absorption.y != _previous_absorption.y ||
             _params._absorption.z != _previous_absorption.z || _params._scattering.x != _previous_scattering.x ||
             _params._scattering.y != _previous_scattering.y || _params._scattering.z != _previous_scattering.z ||
             _params._is_tile_render != _previous_tile_render ||
             _params._is_high_quailty != _previous_high_quality);
        if (changed_camera || changed_dimensions || skipped_frame || camera_cut || cloud_settings_changed ||
            rendering_data._view._is_res_changed)
            _history_valid = false;

        _history_width = rendering_data._view._width;
        _history_height = rendering_data._view._height;
        _history_write_executed = false;
        _reprojection_executed = false;
        const bool can_reproject = _history_valid;
        const bool tile_render = _params._is_tile_render;
        const Vector2f previous_uv_jitter = can_reproject ? _previous_uv_jitter : current_uv_jitter;
        const Vector3f current_position = camera_position;
        const Vector3f current_forward = camera_forward;
        const Vector3f current_up = camera_up;
        const f32 current_height = _params._height;
        const f32 current_thickness = _params._thickness;
        const f32 current_density_multiplier = _params._density_multply;
        const f32 current_threshold = _params._threshold;
        const f32 current_type_offset = _params._params.w;
        const f32 current_speed = _params._params.z;
        const f32 current_exposure = _params._exposure;
        const Vector3f current_base_pos = _params._base_pos;
        const Vector3f current_absorption = _params._absorption;
        const Vector3f current_scattering = _params._scattering;
        const bool current_high_quality = _params._is_high_quailty;
        const f32 current_fov = camera.FovH();
        const f32 current_aspect = camera.Aspect();
        const f32 current_near = camera.Near();
        const f32 current_far = camera.Far();
        const u8 current_projection_type = static_cast<u8>(camera.Type());

        const auto cloud_gen_snapshot = _cloud_gen.Get();
        if (tile_render && can_reproject)
            cloud_gen_snapshot->EnableKeyword("_TILE_RENDER");
        else
            cloud_gen_snapshot->DisableKeyword("_TILE_RENDER");

        static const Vector2UInt kOffsetTable[16] = {
                Vector2UInt(0u, 0u),
                Vector2UInt(2u, 2u),
                Vector2UInt(2u, 0u),
                Vector2UInt(0u, 2u),
                Vector2UInt(1u, 1u),
                Vector2UInt(3u, 3u),
                Vector2UInt(3u, 1u),
                Vector2UInt(1u, 3u),
                Vector2UInt(1u, 0u),
                Vector2UInt(3u, 2u),
                Vector2UInt(3u, 0u),
                Vector2UInt(1u, 2u),
                Vector2UInt(0u, 1u),
                Vector2UInt(2u, 3u),
                Vector2UInt(2u, 1u),
                Vector2UInt(0u, 3u),
        };
        const auto cur_offset = kOffsetTable[frame_index % 16];

        graph.AddPass("VolumetricClouds_Compute", RDG::PassDesc{RDG::EPassType::kCompute}, [&, this](RDG::RenderGraphBuilder &builder)
        {
            _cloud_cur_handle = builder.Import(_is_cur_a ? _cloud_rt_a.get() : _cloud_rt_b.get());
            _cloud_history_handle = builder.Import(_is_cur_a ? _cloud_rt_b.get() : _cloud_rt_a.get());
            builder.Read(depth_handle);
            builder.Read(sky_view_lut_handle);
            if (can_reproject)
                builder.Read(_cloud_history_handle);
            _cloud_cur_handle = builder.Write(_cloud_cur_handle, EResourceUsage::kWriteUAV);
            }, [this, cur_offset, tile_render, can_reproject, depth_handle, sky_view_lut_handle]
               (RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                               const RenderPassContext &data)
        {
            const auto cloud_gen_snapshot = _cloud_gen.Get();
            auto *cur_rt = graph.Resolve<RenderTexture>(_cloud_cur_handle);
            auto *history_rt = graph.Resolve<RenderTexture>(_cloud_history_handle);
            auto *depth_tex = graph.Resolve<Texture>(depth_handle);
            auto *sky_view_lut = graph.Resolve<Texture>(sky_view_lut_handle);
            if (cur_rt == nullptr || history_rt == nullptr || depth_tex == nullptr || sky_view_lut == nullptr)
                return;

            auto rt_desc = data._view._camera_data._camera_color_target_desc;
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_ShapeNoise", _shape_noise.get());
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_NoiseTex", _blue_noise.get());
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_DetailNoise", _detail_noise.get());
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_WeatherMap", _weather_map.get());
            cloud_gen_snapshot->SetVector("_CloudTex_TexelSize", cur_rt->TexelSize());
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_CameraDepthTexture", depth_tex);
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_TexSkyViewLUT", sky_view_lut);
            const Vector2UInt offset = tile_render && can_reproject ? cur_offset : Vector2UInt(0u, 0u);
            cloud_gen_snapshot->SetVector("_pixel_offset", Vector4f((f32) offset.x, (f32) offset.y, 0.f, 0.f));
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_CloudTex", cur_rt);
            {
                const auto cloud_gen_snapshot = _cloud_gen.Get();
                // Ceil the 4x4 tile grid before the kernel's thread-group ceil division.
                // A floor shift drops the final tile for dimensions 32n+1..3.
                const bool use_tiles = tile_render && can_reproject;
                const u32 dispatch_width = use_tiles ? (rt_desc._width + 3u) / 4u : rt_desc._width;
                const u32 dispatch_height = use_tiles ? (rt_desc._height + 3u) / 4u : rt_desc._height;
                auto [x, y, z] = cloud_gen_snapshot->CalculateDispatchNum(
                    _cloud_main_kernel, dispatch_width, dispatch_height, 1);
                cmd->Dispatch(cloud_gen_snapshot.get(), _cloud_main_kernel, x, y, 1);
            }
            _history_write_executed = true;
        });
        if (tile_render && can_reproject)
        {
            graph.AddPass("VolumetricClouds_TileReproject", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
            {
                // Preserve the generated tile through the same UAV; reprojection does not sample this allocation as an SRV.
                builder.Read(_cloud_cur_handle, EResourceUsage::kWriteUAV);
                builder.Read(_cloud_history_handle);
                builder.Read(motion_handle);
                _cloud_cur_handle = builder.Write(_cloud_cur_handle, EResourceUsage::kWriteUAV);
            }, [this, previous_uv_jitter, current_uv_jitter, motion_handle](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                             const RenderPassContext &data)
            {
                const auto cloud_gen_snapshot = _cloud_gen.Get();
                auto rt_desc = data._view._camera_data._camera_color_target_desc;
                auto *cloud_rt = graph.Resolve<RenderTexture>(_cloud_cur_handle);
                auto *history_rt = graph.Resolve<RenderTexture>(_cloud_history_handle);
                auto *motion_texture = graph.Resolve<Texture>(motion_handle);
                if (!_history_write_executed || cloud_rt == nullptr || history_rt == nullptr || motion_texture == nullptr)
                    return;
                cloud_gen_snapshot->SetTexture(_cloud_reprojection_kernel, "_CloudTex", cloud_rt);
                cloud_gen_snapshot->SetTexture(_cloud_reprojection_kernel, "_CloudHistoryTex", history_rt);
                cloud_gen_snapshot->SetTexture(_cloud_reprojection_kernel, "_MotionVectorTexture", motion_texture);
                cloud_gen_snapshot->SetVector("_JitterPrev", Vector4f(previous_uv_jitter.x, previous_uv_jitter.y, 0.0f, 0.0f));
                cloud_gen_snapshot->SetVector("_JitterCur", Vector4f(current_uv_jitter.x, current_uv_jitter.y, 0.0f, 0.0f));
                auto [x, y, z] = cloud_gen_snapshot->CalculateDispatchNum(_cloud_reprojection_kernel, rt_desc._width, rt_desc._height, 1);
                cmd->Dispatch(cloud_gen_snapshot.get(), _cloud_reprojection_kernel, x, y, 1);
                _reprojection_executed = true;
            });
        }


        graph.AddPass("VolumetricClouds_Compose", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(_cloud_cur_handle);
            if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
            builder.Read(depth_handle, EResourceUsage::kReadSRV);
            builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
            rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
        }, [this, camera_hash, frame_index, current_uv_jitter, current_position, current_forward, current_up,
            current_height, current_thickness, current_density_multiplier, current_threshold, current_type_offset,
            current_speed, current_exposure, current_base_pos, current_absorption, current_scattering,
            current_high_quality, current_fov, current_aspect, current_near, current_far, current_projection_type,
            tile_render, can_reproject, depth_handle]
           (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            auto *cur_rt = graph.Resolve<RenderTexture>(_cloud_cur_handle);
            if (cur_rt == nullptr || !_history_write_executed ||
                (tile_render && can_reproject && !_reprojection_executed))
            {
                _history_valid = false;
                return;
            }

            cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(data._rg_handles._color_target);
            _global_cloud->SetTexture("_CloudTex", cur_rt);
            _global_cloud->SetTexture("_CameraDepthTexture", graph.Resolve<Texture>(depth_handle));
            cmd->DrawFullScreenQuad(_global_cloud.get(), 1);
            if (_history_write_executed && (!tile_render || !can_reproject || _reprojection_executed))
            {
                _is_cur_a = !_is_cur_a;
                _history_valid = true;
                _history_camera_hash = camera_hash;
                _last_render_frame = frame_index;
                _previous_uv_jitter = current_uv_jitter;
                _previous_position = current_position;
                _previous_forward = current_forward;
                _previous_up = current_up;
                _previous_height = current_height;
                _previous_thickness = current_thickness;
                _previous_density_multiplier = current_density_multiplier;
                _previous_threshold = current_threshold;
                _previous_type_offset = current_type_offset;
                _previous_speed = current_speed;
                _previous_exposure = current_exposure;
                _previous_base_pos = current_base_pos;
                _previous_absorption = current_absorption;
                _previous_scattering = current_scattering;
                _previous_tile_render = tile_render;
                _previous_high_quality = current_high_quality;
                _previous_fov = current_fov;
                _previous_aspect = current_aspect;
                _previous_near = current_near;
                _previous_far = current_far;
                _previous_projection_type = current_projection_type;
                _has_rendered = true;
            }
        });
    }
    void VolumetricCloudsPass::Setup(f32 speed)
    {
        //_cloud_mat->SetFloat("_Speed", speed);
    }
    void VolumetricCloudsPass::EnsureRenderTargets(const RenderPassContext &rendering_data)
    {
        if (_cloud_rt_a == nullptr || _cloud_rt_b == nullptr || rendering_data._view._is_res_changed)
        {
            _cloud_rt_a = RenderTexture::Create(rendering_data._view._width, rendering_data._view._height, "CloudTexA", ERenderTargetFormat::kRGBAHalf, false, false, true);
            _cloud_rt_b = RenderTexture::Create(rendering_data._view._width, rendering_data._view._height, "CloudTexB", ERenderTargetFormat::kRGBAHalf, false, false, true);
        }
    }
    void VolumetricCloudsPass::UpdateShaderParams()
    {
        const auto cloud_gen_snapshot = _cloud_gen.Get();
        // _global_cloud->SetVector("_Params", _params._params);
        // _global_cloud->SetVector("_Absorption", _params._absorption);
        // _global_cloud->SetVector("_Scattering", _params._scattering);
        // _global_cloud->SetFloat("_Exposure", _params._exposure);
        // _global_cloud->SetFloat("_DensityMultply", _params._density_multply);
        // _global_cloud->SetFloat("_Threshold", _params._threshold);
        if (_params._is_high_quailty)
            cloud_gen_snapshot->EnableKeyword("_QUALITY_HIGH");
        else
            cloud_gen_snapshot->EnableKeyword("_QUALITY_LOW");
        cloud_gen_snapshot->SetVector("_BaseWorldPos", _params._base_pos);
        cloud_gen_snapshot->SetVector("_Params", _params._params);
        cloud_gen_snapshot->SetVector("_Absorption", _params._absorption);
        cloud_gen_snapshot->SetVector("_Scattering", _params._scattering);
        cloud_gen_snapshot->SetFloat("_Exposure", _params._exposure);
        cloud_gen_snapshot->SetFloat("_DensityMultply", _params._density_multply);
        cloud_gen_snapshot->SetFloat("_Threshold", _params._threshold);
        cloud_gen_snapshot->SetFloat("_thickness", _params._thickness);
        cloud_gen_snapshot->SetFloat("_height", _params._height);
    }

#pragma endregion

#pragma region VolumetricClouds
    Ailu::Render::VolumetricClouds::VolumetricClouds() : RenderFeature("VolumetricClouds")
    {
    }

    Ailu::Render::VolumetricClouds::~VolumetricClouds()
    {
    }

    bool VolumetricClouds::SupportsView(const ResolvedRenderViewConfig &view_config) const
    {
        return view_config._purpose == ERenderPurpose::kCamera && view_config._is_perspective &&
               view_config._path == ERenderPath::kDeferred;
    }

    void Ailu::Render::VolumetricClouds::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                                         const ResolvedRenderViewConfig &view_config)
    {
        if (view_config._purpose != ERenderPurpose::kCamera || !view_config._is_perspective)
            return;
        const u64 frame_index = rendering_data._frame._frame_index;
        std::erase_if(_view_passes, [frame_index](const auto &entry)
        {
            return frame_index > entry.second._last_used_frame && frame_index - entry.second._last_used_frame > 120u;
        });
        auto &entry = _view_passes[rendering_data._view._view_id];
        entry._last_used_frame = frame_index;
        if (entry._pass == nullptr)
            entry._pass = MakeScope<VolumetricCloudsPass>(&_shared_resources);
        auto &pass = *entry._pass;
        static const int kGridSize = 1000;
        //snap to grid
        Vector3Int pos;
        pos.x = (i32) rendering_data._view._camera->Position().x;
        pos.y = (i32) rendering_data._view._camera->Position().y;
        pos.z = (i32) rendering_data._view._camera->Position().z;
        pos = (pos / kGridSize) * kGridSize + kGridSize / 2;
        pos.y = 0;
        Vector3f fpos = {(f32) pos.x, (f32) pos.y, (f32) pos.z};
        pass.Setup(_speed);
        pass._params._base_pos = fpos;
        pass._params._absorption = _absorbtion.xyz;
        pass._params._density_multply = _density_multiplier * _density_multiplier;
        pass._params._exposure = _exposure;
        pass._params._params.w = _type_offset;
        pass._params._params.z = _speed;
        pass._params._scattering = _scattering.xyz;
        pass._params._threshold = _threshold;
        pass._params._is_tile_render = _is_tile_render;
        pass._params._is_high_quailty = _is_high_quality;
        pass._params._height = _height;
        pass._params._thickness = _thickness;
        renderer.EnqueuePass(&pass);
    }
#pragma endregion
}// namespace Ailu
