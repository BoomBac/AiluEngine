#include "Scene/Scene.h"
#include "Render/RenderingData.h"
#include "Render/SphericalHarmonicsProjector.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Render/Texture.h"
#include "Render/Features/VolumetricClouds.h"
#include "Render/Features/AtmosphereTransport.h"
#include "Render/M4AtmosphereSettings.h"
#include "Inc/Framework/Common/Application.h"
#include "Render/GraphicsContext.h"
#include "RHI/Device.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Render/ShaderInterop.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cstdint>
#include <vector>
#include "Render/Buffer.h"
#include <cmath>
#include <cstdlib>
#include <string_view>
#include "Inc/Framework/Common/JobSystem.h"
#include "Inc/Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Interface/ImportSettings.h"
#include "Inc/Framework/Math/Random.hpp"
#include "Inc/Render/Gizmo.h"
#include "Render/Camera.h"
#include "Inc/Render/Renderer.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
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

    // Owned by this view's VolumetricCloudsPass; original sampled phases are never fed back from the reconstructed base.
    struct VolumetricCloudsPass::TileHistoryState
    {
        struct Phase
        {
            Vector3f position=Vector3f::kZero,right=Vector3f::kZero,up=Vector3f::kZero,forward=Vector3f::kZero,wind=Vector3f::kZero;
            f32 fx=1.f,fy=1.f,ox=0.f,oy=0.f;
            u32 stamp=0u;
        };
        std::array<Ref<RenderTexture>,4> color,distance;
        std::array<Phase,4> meta;
        Ref<RenderTexture> stamp;
        bool valid=false, atmosphere=false, air_shadow=false;
        u32 width=0u,height=0u;
        u64 scene_revision=0u,structure_revision=0u,environment_revision=0u,last_frame=0u,camera_reset_revision=0u;
        const SceneManagement::Scene *scene=nullptr;
        const void *high_order_field=nullptr;
        std::array<u64,6> texture_revisions{};
        u32 structure_mask=0u,structure_slices=0u;
        AtmosphereMediumSettings medium{};
        Matrix4x4f projection{};
        Vector3f position=Vector3f::kZero,forward=Vector3f::kZero,up=Vector3f::kZero,wind=Vector3f::kZero;
        Vector3f light_dir=Vector3f::kZero, light_color=Vector3f::kZero;
    };
    // The affine rows map world-space meters to the unit cube. Derive a conservative
    // world-space cloud base for ground/fog receivers, even when the volume is rotated.
    static bool ResolveHeroCloud(const EnvironmentRuntimeData *env, f32 &voxel_m, f32 &base_m)
    {
        if (!env || !env->_hero_cloud_density || !env->_hero_cloud_density->IsReady() ||
            !std::isfinite(env->_hero_cloud_strength) || env->_hero_cloud_strength <= 0.0f)
            return false;
        const auto &rows = env->_hero_cloud_world_to_uvw;
        for (const auto &r : rows)
            if (!std::isfinite(r.x) || !std::isfinite(r.y) || !std::isfinite(r.z) || !std::isfinite(r.w))
                return false;
        const Vector3f a = rows[0].xyz, b = rows[1].xyz, c = rows[2].xyz;
        const auto cross = [](Vector3f x, Vector3f y)
        { return Vector3f(x.y*y.z-x.z*y.y, x.z*y.x-x.x*y.z, x.x*y.y-x.y*y.x); };
        const auto bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
        const auto la = std::sqrt(Math::DotProduct(a, a)), lb = std::sqrt(Math::DotProduct(b, b)), lc = std::sqrt(Math::DotProduct(c, c));
        const f32 det = Math::DotProduct(a, bc);
        if (!std::isfinite(det) || std::abs(det) <= 1.0e-5f * la * lb * lc || det == 0.0f)
            return false;
        const f32 inv_det = 1.0f / det;
        const f32 ay = bc.y * inv_det, by = ca.y * inv_det, cy = ab.y * inv_det;
        base_m = -ay * rows[0].w - by * rows[1].w - cy * rows[2].w +
                 std::min(0.0f, ay) + std::min(0.0f, by) + std::min(0.0f, cy);
        const auto &density = *env->_hero_cloud_density;
        voxel_m = 1.0f / std::max({la * density.Width(), lb * density.Height(), lc * density.Depth()});
        return std::isfinite(base_m) && std::isfinite(voxel_m) && voxel_m > 0.0f;
    }

    struct VolumetricCloudsPass::AngularProbeState {
        Ref<RenderTexture> cube;
        SphericalHarmonicsProjector sh{true};
    };

    // Authored weather maps are 128x128. A 256x128 map includes a
    // right-hand local displacement tile. Metadata is in unused G texels.
    static bool CloudShapeAtlas(const CloudsShaderParams &p)
    {
        return p._region_count>0u && p._coverage && p._coverage->Width()==256u && p._coverage->Height()==128u;
    }
    static u8 CloudShapeMetadata(const CloudsShaderParams &p,size_t byte)
    {
        if(p._region_count==0u||!p._coverage)return 0u;
        const auto bytes=p._coverage->TryGetCpuMipData(0);
        return byte<bytes.size()?bytes[byte]:0u;
    }
    static bool CloudShapeDynamicFlow(const CloudsShaderParams &p)
    {return CloudShapeAtlas(p)&&CloudShapeMetadata(p,5u)>0u;}

#include "CloudHighOrderTransport.inl"

    VolumetricCloudsPass::VolumetricCloudsPass(const VolumetricCloudsPass *shared_resources) : RenderPass("VolumetricCloudsPass")
    {
        _high_order = shared_resources ? shared_resources->_high_order : MakeRef<HighOrderState>();
        if (shared_resources != nullptr)
        {
            // Static noise/shaders are shared; every View owns its output textures and temporal state.
            _event = shared_resources->_event;
            _global_cloud = shared_resources->_global_cloud;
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
        _blue_noise = AssetSystem::Get().LoadSnapshot<Texture2D>(EnginePath::kEngineTexturePath + "blue_noise.alasset");
    }

    bool VolumetricCloudsPass::EnsureNoiseReady(bool authored)
    {
        auto &shape_noise = authored ? _authored_shape_noise : _shape_noise;
        auto &shape_enqueued = authored ? _authored_shape_enqueued : _legacy_shape_enqueued;
        if (shape_enqueued)
            return true;
        const auto noise_gen_snapshot = _noise_gen.Get();
        const auto mip_shader = GraphicsContext::Get().MipmapShaderReference().Get();
        if (!noise_gen_snapshot || !mip_shader)
            return false;

        const auto shape_kernel = noise_gen_snapshot->FindKernel(authored ? "ShapeNoisePackedMain" : "ShapeNoiseMain");
        const auto detail_kernel = noise_gen_snapshot->FindKernel("DetailNoiseMain");
        const auto curl_kernel = noise_gen_snapshot->FindKernel("CurlNoiseMain");
        const auto mip_kernel = mip_shader->FindKernel("MipmapGen3D");
        const auto is_ready = [](const ComputeShader &shader, ComputeShaderKernelId kernel)
        {
            if (!shader.IsKernelValid(kernel))
                return false;
            const auto variant = shader.ActiveVariant(kernel);
            return shader.GetKernelVariantState(kernel, variant) == EShaderVariantState::kReady &&
                   shader.GetKernelVariantCompilationState(kernel, variant) == EShaderVariantState::kReady;
        };
        if (!is_ready(*noise_gen_snapshot, shape_kernel) || !is_ready(*mip_shader, mip_kernel) ||
            (!_shared_noise_enqueued && (!is_ready(*noise_gen_snapshot, detail_kernel) || !is_ready(*noise_gen_snapshot, curl_kernel))))
            return false;

        // Producers and mip generation submit on the direct queue before the view/atlas graph reads.
        // ApplySync prepares texture objects; it does not guarantee their producer shaders are ready.
        constexpr u16 kShapeSize = 128u, kDetailSize = 32u, kCurlSize = 128u;
        if (!shape_noise)
        {
            TextureDesc desc;
            desc._width = desc._height = desc._depth = kShapeSize;
            desc._mip_num = Texture::MaxMipmapCount(kShapeSize, kShapeSize, kShapeSize);
            desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBA32);
            desc._is_readable = false;
            desc._is_random_access = true;
            desc._dimension = ETextureDimension::kTex3D;
            if (authored)
            {
                RHI::FormatCapabilities caps;
                if (GraphicsContext::Get().Device().QueryFormat(RHI::EPixelFormat::kRG8Unorm, RHI::ETextureDimension::k3D,
                                                               RHI::EFormatAspect::kColor, caps) == RHI::EFormatStatus::kSuccess &&
                    caps._shader_load && caps._filterable && caps._storage_write)
                    desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRG8UNorm);
            }
            // Authored consumers always read R/G. Unsupported devices generate the same
            // packed channels into RGBA8; the unmodified reference path keeps its own layout.
            shape_noise = Texture3D::Create(desc);
            shape_noise->Name(authored ? "VolumetricCloudsAuthoredShapeNoise" : "VolumetricCloudsShapeNoise");
            shape_noise->ApplySync();
        }
        if (!_detail_noise)
        {
            TextureDesc desc;
            desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBA32);
            desc._is_readable = false;
            desc._is_random_access = true;
            desc._dimension = ETextureDimension::kTex3D;
            desc._width = desc._height = desc._depth = kDetailSize;
            desc._mip_num = Texture::MaxMipmapCount(kDetailSize, kDetailSize, kDetailSize);
            _detail_noise = Texture3D::Create(desc);
            _detail_noise->Name("VolumetricCloudsDetailNoise");
            _detail_noise->ApplySync();

            TextureDesc curl_desc;
            curl_desc._width = curl_desc._height = kCurlSize;
            curl_desc._mip_num = 1;
            curl_desc._format = ConvertTextureFormatToPixelFormat(ETextureFormat::kRGBA32);
            curl_desc._is_readable = false;
            curl_desc._is_random_access = true;
            _curl_noise = Texture2D::Create(curl_desc);
            _curl_noise->ApplySync();
            _curl_noise->Name("CurlNoise");
        }

        auto cmd = CommandBufferPool::Get("CloudNoiseGen");
        const auto record_producer = [&](ComputeShaderKernelId kernel, const String &binding, Texture &texture, u16 size, bool volume)
        {
            u16 tx = 0u, ty = 0u, tz = 0u;
            noise_gen_snapshot->GetThreadNum(kernel, tx, ty, tz);
            if (!tx || !ty || !tz || size % tx || size % ty || (volume && size % tz))
                return;
            const f32 n = static_cast<f32>(size);
            noise_gen_snapshot->SetVector("_Size", volume ? Vector4f(n, n, n, 0.f) : Vector4f(n, n, 1.0f / n, 1.0f / n));
            noise_gen_snapshot->SetTexture(kernel, binding, &texture);
            cmd->Dispatch(noise_gen_snapshot.get(), kernel, size / tx, size / ty, volume ? size / tz : 1u);
        };
        record_producer(shape_kernel, "_OutNoise3D", *shape_noise, kShapeSize, true);
        cmd->UavBarrier(shape_noise.get());
        static_cast<Texture &>(*shape_noise).GenerateMipmap(cmd.get());
        if (!_shared_noise_enqueued)
        {
            record_producer(detail_kernel, "_OutNoise3D", *_detail_noise, kDetailSize, true);
            record_producer(curl_kernel, "_CurlOut", *_curl_noise, kCurlSize, false);
            cmd->UavBarrier(_detail_noise.get());
            static_cast<Texture &>(*_detail_noise).GenerateMipmap(cmd.get());
        }

        // The readiness pre-check is advisory: shader publication can occur between
        // it and recording. Review exact packets and submit all producers/mips or none.
        u32 dispatch_count = 0u;
        bool every_dispatch_ready = true;
        for (const auto *packet : cmd->GetCommands())
        {
            if (packet->GetCmdType() != EGpuCommandType::kDispatch)
                continue;
            ++dispatch_count;
            const auto *dispatch = static_cast<const CommandDispatch *>(packet);
            const auto &shader = dispatch->_kernel == mip_kernel ? mip_shader : noise_gen_snapshot;
            every_dispatch_ready &= dispatch->_bindings._is_ready && shader &&
                shader->Handle() == GpuResourceHandle{dispatch->_cs._index, dispatch->_cs._generation} &&
                shader->GetKernelVariantCompilationState(dispatch->_kernel, dispatch->_bindings._variant_hash) ==
                    EShaderVariantState::kReady;
        }
        // A shape producer and two mip reductions; the first batch also produces Detail and Curl.
        const u32 expected_dispatches = _shared_noise_enqueued ? 3u : 7u;
        if (!every_dispatch_ready || dispatch_count != expected_dispatches)
        {
            cmd->Clear();
            CommandBufferPool::Release(cmd);
            return false;
        }

        g_pGfxContext->ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
        shape_enqueued = true;
        _shared_noise_enqueued = true;
        return true;
    }
    VolumetricCloudsPass::~VolumetricCloudsPass()
    {
    }
    void VolumetricCloudsPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
    {
        if (rendering_data._view._camera == nullptr)
            return;

        const auto *camera_cb = ConstantBuffer::As<CBufferPerCameraData>(rendering_data._view._p_per_camera_cbuf);
        const bool atmosphere = camera_cb && camera_cb->_atmosphere_transport_enabled > .5f;
        const auto depth_handle = rendering_data._rg_handles._depth_tex;
        const auto sky_view_lut_handle = rendering_data._rg_handles._sky_view_lut;
        const auto *solar_environment = rendering_data._scene_data._environment;
        const bool authored_lut = ((_params._region_count > 0u && _params._cloud_underside_fill > 0.0f) ||
            _params._unified_cloud_sun_scattering) &&
            solar_environment && !solar_environment->_is_texture_source;
        const auto solar_lut_handle = (_params._params.x > 3.5f || authored_lut)
            ? rendering_data._rg_handles._environment_transmittance_lut : RDG::RGHandle{};
        const auto motion_handle = rendering_data._rg_handles._motion_vector_tex;
        Texture *weather = _params._region_count > 0u ? _params._coverage.get() : _weather_map.get();
        if (_params._hero_cloud_density && _params._region_count == 0u)
            weather = Texture::s_p_default_white;
        auto *coverage_paint = _params._coverage_advected ? _params._coverage_paint.get() : nullptr;
        if (!depth_handle.IsValid() || !sky_view_lut_handle.IsValid() ||
            !weather || !weather->IsReady() ||
            (_params._coverage_advected && (!coverage_paint || !coverage_paint->IsReady())) ||
            !_shape_noise || !_detail_noise ||
            !_shape_noise->IsReady() || !_detail_noise->IsReady())
        {
            _history_valid = false;
            if (_tile_history) _tile_history->valid=false;
            return;
        }
        const auto weather_handle = graph.Import(weather);
        const auto paint_handle = coverage_paint ? graph.Import(coverage_paint) : RDG::RGHandle{};
        const auto shape_handle = graph.Import(_shape_noise.get());
        const auto detail_handle = graph.Import(_detail_noise.get());
        const auto structure_handle = _params._structure ? graph.Import(_params._structure.get()) : shape_handle;
        const auto hero_handle = _params._hero_cloud_density ? graph.Import(_params._hero_cloud_density.get()) : shape_handle;
        if (!weather_handle.IsValid() || !shape_handle.IsValid() || !detail_handle.IsValid() || !structure_handle.IsValid() || !hero_handle.IsValid() ||
            (coverage_paint && !paint_handle.IsValid()))
        {
            _history_valid = false;
            if (_tile_history) _tile_history->valid=false;
            return;
        }

        const auto ho_field = _high_order->Record(*this,graph,rendering_data,shape_handle,detail_handle,structure_handle,hero_handle,weather_handle,paint_handle);
        std::array<RDG::RGHandle,4> ho_handles{};
        if(ho_field) for(u32 i=0;i<4;++i)ho_handles[i]=graph.Import(ho_field->fields[i].get());
        EnsureRenderTargets(rendering_data);


        bool tile_enabled = solar_environment && solar_environment->_clouds._cloud_tile_reprojection &&
            !CloudShapeDynamicFlow(_params) &&
            rendering_data._view._camera->Type() == ECameraType::kPerspective && !rendering_data._view._is_cubemap &&
            _cloud_rt_a->Width() >= 2u && _cloud_rt_a->Height() >= 2u;
        if (!tile_enabled)
            _tile_history.reset();
        if (tile_enabled && !_tile_history)
            _tile_history = MakeRef<TileHistoryState>();
        const auto tile = _tile_history;
        if (tile_enabled)
        {
            const u32 w=_cloud_rt_a->Width(),h=_cloud_rt_a->Height();
            if (!tile->stamp || tile->width!=w || tile->height!=h || rendering_data._view._is_res_changed)
            {
                tile->valid=false; tile->width=w; tile->height=h;
                tile->stamp=RenderTexture::Create(w,h,"CloudPhaseStamp",ERenderTargetFormat::kRUint,false,false,true);
                for (u32 i=0;i<4;++i)
                {
                    tile->color[i]=RenderTexture::Create((w+1u)/2u,(h+1u)/2u,"CloudPhaseColor",ERenderTargetFormat::kRGBAHalf,false,false,true);
                    tile->distance[i]=RenderTexture::Create((w+1u)/2u,(h+1u)/2u,"CloudPhaseDistance",ERenderTargetFormat::kRFloat,false,false,true);
                    tile->meta[i].stamp=0u;
                }
            }
            if (!tile->stamp || std::any_of(tile->color.begin(),tile->color.end(),[](const auto &t){return !t;}) ||
                std::any_of(tile->distance.begin(),tile->distance.end(),[](const auto &t){return !t;}))
            {tile_enabled=false;_tile_history.reset();}
        }
        const Camera &camera = *rendering_data._view._camera;
        const u64 camera_hash = rendering_data._view._view_id;
        const u64 frame_index = rendering_data._frame._frame_index;
        const Vector3f camera_position = camera.Position();
        const Vector3f camera_forward = camera.Forward();
        const Vector3f camera_up = camera.Up();
        const Vector4f camera_jitter = camera.GetJitter();
        const Vector2f current_uv_jitter(camera_jitter.z, camera_jitter.w);
        const bool changed_camera = _has_rendered && _history_camera_hash != camera_hash;
        const bool changed_dimensions = _history_width != _cloud_rt_a->Width() ||
                                        _history_height != _cloud_rt_a->Height();
        const bool skipped_frame = _has_rendered && frame_index != _last_render_frame + 1u;
        const bool camera_cut = _has_rendered &&
            (Math::Magnitude(camera_position - _previous_position) > 1.0f ||
             Math::DotProduct(camera_forward, _previous_forward) < 0.5f ||
             Math::DotProduct(camera_up, _previous_up) < 0.5f ||
             static_cast<u8>(camera.Type()) != _previous_projection_type ||
             std::abs(camera.VerticalFov() - _previous_fov) > 1.0f ||
             std::abs(camera.Aspect() - _previous_aspect) > 1.0e-3f ||
             std::abs(camera.Near() - _previous_near) > std::max(_previous_near, 1.0e-3f) * 0.1f ||
             std::abs(camera.Far() - _previous_far) > std::max(_previous_far, 1.0e-3f) * 0.1f);
        const bool cloud_settings_changed = _has_rendered &&
            (_params._height != _previous_height || _params._thickness != _previous_thickness ||
             _params._density_multply != _previous_density_multiplier || _params._threshold != _previous_threshold ||
             _params._params.w != _previous_type_offset || _params._params.z != _previous_speed ||
             _params._exposure != _previous_exposure || (!tile_enabled && (_params._base_pos.x != _previous_base_pos.x ||
             _params._base_pos.y != _previous_base_pos.y || _params._base_pos.z != _previous_base_pos.z)) ||
             _params._absorption.x != _previous_absorption.x || _params._absorption.y != _previous_absorption.y ||
             _params._absorption.z != _previous_absorption.z || _params._scattering.x != _previous_scattering.x ||
             _params._scattering.y != _previous_scattering.y || _params._scattering.z != _previous_scattering.z ||
             tile_enabled != _previous_tile_render ||
             _params._is_high_quailty != _previous_high_quality ||
             _params._economy_quality != _previous_economy_quality ||
             _params._cloud_underside_fill != _previous_cloud_underside_fill ||
             _params._unified_cloud_sun_scattering != _previous_unified_cloud_sun_scattering ||
             _params._low_sun_cloud_self_shadow != _previous_low_sun_cloud_self_shadow);
        const bool coverage_changed = _params._coverage != _history_coverage ||
            _params._coverage_paint != _history_coverage_paint ||
            _params._structure != _history_structure ||
            _params._coverage_advected != _history_coverage_advected ||
            _params._coverage_world.x != _history_coverage_world.x || _params._coverage_world.y != _history_coverage_world.y ||
            _params._coverage_world.z != _history_coverage_world.z || _params._coverage_world.w != _history_coverage_world.w;
        const auto identical = [](const Vector4f &a, const Vector4f &b)
        {
            return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w;
        };
        const bool hero_changed = _params._hero_cloud_density != _history_hero_density ||
            _params._hero_cloud_strength != _history_hero_strength ||
            !std::equal(_params._hero_cloud_world_to_uvw.begin(), _params._hero_cloud_world_to_uvw.end(),
                        _history_hero_world_to_uvw.begin(), identical);
        const bool medium_layout_changed = _params._params.x != _history_weather_mode ||
            _params._region_count != _history_region_count ||
            !identical(_params._region_densities, _history_region_densities) ||
            !std::equal(_params._region_bounds.begin(), _params._region_bounds.begin() + _params._region_count,
                        _history_region_bounds.begin(), identical) ||
            !std::equal(_params._region_shape.begin(), _params._region_shape.begin() + _params._region_count,
                        _history_region_shape.begin(), identical);
        _history_weather_mode = _params._params.x;
        _history_region_count = _params._region_count;
        _history_region_bounds = _params._region_bounds;
        _history_region_shape = _params._region_shape;
        _history_region_densities = _params._region_densities;
        if (changed_camera || changed_dimensions || skipped_frame || camera_cut || cloud_settings_changed ||
            medium_layout_changed || coverage_changed || hero_changed || rendering_data._view._is_res_changed)
            _history_valid = false;
        _history_coverage = _params._coverage;
        _history_coverage_paint = _params._coverage_paint;
        _history_structure = _params._structure;
        _history_hero_density = _params._hero_cloud_density;
        _history_hero_world_to_uvw = _params._hero_cloud_world_to_uvw;
        _history_hero_strength = _params._hero_cloud_strength;
        _history_coverage_advected = _params._coverage_advected;
        _history_coverage_world = _params._coverage_world;

        _history_width = _cloud_rt_a->Width();
        _history_height = _cloud_rt_a->Height();
        _history_write_executed = false;
        _reprojection_executed = false;
        const bool can_reproject = _history_valid;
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
        const bool current_economy_quality = _params._economy_quality;
        const f32 current_underside_fill = _params._cloud_underside_fill;
        const bool current_unified_sun = _params._unified_cloud_sun_scattering;
        const bool current_low_sun_shadow = _params._low_sun_cloud_self_shadow;
        const f32 current_fov = camera.VerticalFov();
        const f32 current_aspect = camera.Aspect();
        const f32 current_near = camera.Near();
        const f32 current_far = camera.Far();
        const u8 current_projection_type = static_cast<u8>(camera.Type());

        const auto params = _params;
        const auto *tile_scene=rendering_data._scene_data._scene;
        const auto *tile_env=solar_environment;
        const auto *tile_lights=ConstantBuffer::As<CBufferPerSceneData>(rendering_data._view._p_per_scene_cbuf);
        const Vector3f tile_light_dir=tile_lights?tile_lights->_MainlightWorldPosition:Vector3f::kZero;
        const Vector3f tile_light_color=tile_lights?tile_lights->_MainlightColor:Vector3f::kZero;
        const u64 tile_scene_revision=tile_scene?tile_scene->EditRevision():0u;
        const u64 structure_revision=tile_scene?tile_scene->StructureRevision():0u;
        const u64 tile_env_revision=tile_env?tile_env->_source_revision:0u;
        const auto same3=[](const Vector3f &a,const Vector3f &b){return Math::Magnitude(a-b)<1e-5f;};
        const u32 phase=static_cast<u32>(frame_index&3u);
        const Vector2UInt phase_offset(phase&1u,(phase>>1u)&1u);
        // Float shader stamps remain exact throughout the cycle. Reset at wrap.
        const u32 stamp=static_cast<u32>(frame_index & 0xfffffu)+1u;
        const auto wind=params._cloud_wind_advection;
        const bool pose_changed=tile_enabled && (!same3(tile->position,camera_position)||!same3(tile->forward,camera_forward)||!same3(tile->up,camera_up));
        const Vector3f wind_delta=tile_enabled?Vector3f(wind.x-tile->wind.x,0.0f,wind.z-tile->wind.z):Vector3f::kZero;
        const bool windy=tile_enabled && Math::Magnitude(wind_delta)>1e-5f;
        const auto projection=camera.GetProjNoJitter();
        const auto medium=tile_env?ResolveAtmosphereMedium(tile_env->_clouds,!tile_env->_is_texture_source):AtmosphereMediumSettings{};
        const bool air_shadow=tile_env&&tile_env->_clouds._m4_air_shadow;
        const u64 camera_reset_revision=camera.GetTemporalHistoryResetRevision();
        const bool projection_changed=tile_enabled&&!(tile->projection==projection);
        // Preserve per-phase historical projection through continuous focal-length edits, not explicit cuts.
        bool focal_scales_only=projection_changed;
        if(focal_scales_only)
            for(u32 i=0;i<4;++i)for(u32 j=0;j<4;++j)
                if(!((i==0u&&j==0u)||(i==1u&&j==1u))&&tile->projection[i][j]!=projection[i][j])focal_scales_only=false;
        const bool smooth_projection=tile_enabled&&tile->valid&&focal_scales_only&&
            std::abs(current_fov-_previous_fov)<=1.0f&&current_fov!=_previous_fov&&
            current_aspect==_previous_aspect&&current_near==_previous_near&&current_far==_previous_far&&
            current_projection_type==_previous_projection_type&&camera_reset_revision==tile->camera_reset_revision+1u;
        const auto revision=[](const GpuResource *resource){return resource?resource->UploadRevision():0u;};
        const std::array<u64,6> texture_revisions={revision(params._coverage.get()),revision(params._coverage_paint.get()),
            revision(params._structure.get()),revision(params._hero_cloud_density.get()),revision(_shape_noise.get()),revision(_detail_noise.get())};
        const bool teleport=tile_enabled && (Math::Magnitude(camera_position-tile->position)>std::max(1.0f,0.25f*std::abs(params._thickness)) ||
            Math::DotProduct(camera_forward,tile->forward)<0.8660254f || Math::DotProduct(camera_up,tile->up)<0.8660254f ||
            Math::Magnitude(wind_delta)>std::max(1.0f,0.25f*std::abs(params._thickness)));
        // A single editor camera transform or continuous focal-scale edit may advance the scene edit revision. Larger/other edits are invalidated;
        // independent medium, structure, light and current surface-depth tests still apply on camera motion.
        const bool edited=tile_enabled&&tile->scene_revision!=tile_scene_revision&&
            (!(pose_changed||smooth_projection)||tile_scene_revision!=tile->scene_revision+1u);
        const bool tile_reset=tile_enabled&&(!tile->valid||tile->scene!=tile_scene||tile->structure_revision!=structure_revision||
            edited||tile->environment_revision!=tile_env_revision||(!smooth_projection&&tile->camera_reset_revision!=camera_reset_revision)||
            tile->last_frame+1u!=frame_index||stamp==1u||!same3(tile->light_dir,tile_light_dir)||!same3(tile->light_color,tile_light_color)||
            changed_camera||changed_dimensions||(projection_changed&&!smooth_projection)||tile->atmosphere!=atmosphere||
            tile->air_shadow!=air_shadow||tile->medium!=medium||tile->high_order_field!=ho_field.get()||
            tile->texture_revisions!=texture_revisions||tile->structure_mask!=params._structure_mask||tile->structure_slices!=params._structure_slices||
            teleport||(CloudShapeAtlas(params)&&windy)||cloud_settings_changed||medium_layout_changed||coverage_changed||hero_changed||rendering_data._view._is_res_changed);
        const bool tile_reproject=tile_enabled&&!tile_reset&&(pose_changed||windy||smooth_projection);
        if (tile_reset)
            for (auto &meta:tile->meta) meta.stamp=0u;
        TileHistoryState::Phase current_meta;
        current_meta.position=camera_position;current_meta.right=camera.Right();current_meta.up=camera_up;current_meta.forward=camera_forward;current_meta.wind=wind;
        const auto &proj=camera.GetProj();
        current_meta.fx=proj[0][0];current_meta.fy=proj[1][1];current_meta.ox=proj[2][0];current_meta.oy=proj[2][1];current_meta.stamp=stamp;
        const auto original_handles=std::make_shared<std::array<RDG::RGHandle,8>>();
        const auto phase_handles=std::make_shared<std::array<RDG::RGHandle,2>>();
        const auto stamp_handle=std::make_shared<RDG::RGHandle>();

        graph.AddPass("VolumetricClouds_Compute", RDG::PassDesc{RDG::EPassType::kCompute}, [&, this](RDG::RenderGraphBuilder &builder)
        {
            _cloud_cur_handle = builder.Import(tile_enabled ? tile->color[phase].get() : (_is_cur_a ? _cloud_rt_a.get() : _cloud_rt_b.get()));
            _cloud_history_handle = tile_enabled ? RDG::RGHandle{} : builder.Import(_is_cur_a ? _cloud_rt_b.get() : _cloud_rt_a.get());
            builder.Read(depth_handle);
            builder.Read(sky_view_lut_handle);
            builder.Read(shape_handle, EResourceUsage::kReadSRV);
            if (structure_handle != shape_handle)
                builder.Read(structure_handle, EResourceUsage::kReadSRV);
            if (hero_handle != shape_handle && hero_handle != structure_handle)
                builder.Read(hero_handle, EResourceUsage::kReadSRV);
            builder.Read(detail_handle, EResourceUsage::kReadSRV);
            builder.Read(weather_handle, EResourceUsage::kReadSRV);
            if (paint_handle.IsValid())
                builder.Read(paint_handle, EResourceUsage::kReadSRV);
            if (solar_lut_handle.IsValid())
                builder.Read(solar_lut_handle, EResourceUsage::kReadSRV);
            for(auto h:ho_handles)if(h.IsValid())builder.Read(h,EResourceUsage::kReadSRV);
            if (can_reproject && !tile_enabled)
                builder.Read(_cloud_history_handle);
            _cloud_cur_handle = builder.Write(_cloud_cur_handle, EResourceUsage::kWriteUAV);
            _cloud_distance_handle = builder.Import(tile_enabled ? tile->distance[phase].get() : _cloud_opacity_distance.get());
            _cloud_distance_handle = builder.Write(_cloud_distance_handle, EResourceUsage::kWriteUAV);
            (*phase_handles)[0]=_cloud_cur_handle;(*phase_handles)[1]=_cloud_distance_handle;
            }, [this, params, can_reproject, depth_handle, sky_view_lut_handle, solar_lut_handle, weather_handle, shape_handle, detail_handle, paint_handle, structure_handle, hero_handle, ho_field, ho_handles, tile_enabled, tile, phase_offset, phase_handles]
               (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &context)
        {
            const auto cloud_gen_snapshot = _cloud_gen.Get();
            if (!cloud_gen_snapshot) return;
            auto *cur_rt = graph.Resolve<RenderTexture>((*phase_handles)[0]);
            auto *history_rt = tile_enabled ? nullptr : graph.Resolve<RenderTexture>(_cloud_history_handle);
            auto *cloud_distance = graph.Resolve<RenderTexture>((*phase_handles)[1]);
            auto *depth_tex = graph.Resolve<Texture>(depth_handle);
            auto *sky_view_lut = graph.Resolve<Texture>(sky_view_lut_handle);
            if (cur_rt == nullptr || (!tile_enabled && history_rt == nullptr) || cloud_distance == nullptr || depth_tex == nullptr || sky_view_lut == nullptr)
                return;

            auto *shape = graph.Resolve<Texture3D>(shape_handle);
            auto *detail = graph.Resolve<Texture3D>(detail_handle);
            if (!cloud_gen_snapshot || !shape || !detail)
                return;
            auto *structure = graph.Resolve<Texture3D>(structure_handle);
            auto *hero = graph.Resolve<Texture3D>(hero_handle);
            if (!structure || !hero)
                return;
            UpdateShaderParams(params, *cloud_gen_snapshot);
            cloud_gen_snapshot->SetTexture3DFullMipChain(_cloud_main_kernel, "_HeroCloudDensity", hero);
            cloud_gen_snapshot->SetTexture3DFullMipChain(_cloud_main_kernel, "_CloudStructure", structure);
            if (tile_enabled)
                cloud_gen_snapshot->EnableKeyword("_TILE_RENDER");
            else
                cloud_gen_snapshot->DisableKeyword("_TILE_RENDER");
            cloud_gen_snapshot->SetTexture3DFullMipChain(_cloud_main_kernel, "_ShapeNoise", shape);
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_NoiseTex", _blue_noise.get());
            cloud_gen_snapshot->SetTexture3DFullMipChain(_cloud_main_kernel, "_DetailNoise", detail);
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_WeatherMap", graph.Resolve<Texture>(weather_handle));
            auto *coverage_paint_texture = paint_handle.IsValid() ? graph.Resolve<Texture>(paint_handle) : nullptr;
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_CloudCoveragePaint",
                                           coverage_paint_texture ? coverage_paint_texture : Texture::s_p_default_white);
            cloud_gen_snapshot->SetVector("_CloudTex_TexelSize", tile_enabled ? _cloud_rt_a->TexelSize() : cur_rt->TexelSize());
            cloud_gen_snapshot->SetVector("_TilePhaseParams", Vector4f((f32)phase_offset.x,(f32)phase_offset.y,0,0));
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_CameraDepthTexture", depth_tex);
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_TexSkyViewLUT", sky_view_lut);
            auto *solar_lut = solar_lut_handle.IsValid() ? graph.Resolve<Texture>(solar_lut_handle) : nullptr;
            const auto *environment = context._scene_data._environment;
            const float albedo = environment ? ResolveAtmosphereMedium(environment->_clouds,!environment->_is_texture_source)._ozone.w : .3f;
            cloud_gen_snapshot->SetFloat("_CloudGroundAlbedo",albedo);
            if (params._unified_cloud_sun_scattering && solar_lut && solar_lut->IsReady())
                cloud_gen_snapshot->EnableKeyword("_UNIFIED_CLOUD_SUN_SCATTERING");
            else
                cloud_gen_snapshot->DisableKeyword("_UNIFIED_CLOUD_SUN_SCATTERING");
            if (params._low_sun_cloud_self_shadow)
                cloud_gen_snapshot->EnableKeyword("_LOW_SUN_CLOUD_SELF_SHADOW");
            else
                cloud_gen_snapshot->DisableKeyword("_LOW_SUN_CLOUD_SELF_SHADOW");
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_TexTransmittanceLUT",
                                           solar_lut ? solar_lut : Texture::s_p_default_white);
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, "_CloudTex", cur_rt);
            static const String kOutputDistance = "_CloudOpacityRayDistance";
            cloud_gen_snapshot->SetTexture(_cloud_main_kernel, kOutputDistance, cloud_distance);
            bool use_ho = ho_field && std::all_of(ho_handles.begin(),ho_handles.end(),[](auto h){return h.IsValid();});
            if(use_ho)
            {
                cloud_gen_snapshot->EnableKeyword("_CLOUD_HIGH_ORDER_TRANSPORT");
                const auto variant=cloud_gen_snapshot->ActiveVariant(_cloud_main_kernel);
                if(!HOReady(cloud_gen_snapshot,_cloud_main_kernel))
                    cloud_gen_snapshot->CompileKernelVariant(_cloud_main_kernel,variant);
                use_ho=HOReady(cloud_gen_snapshot,_cloud_main_kernel);
            }
            if(use_ho)
            {
                const char* slots[]={"_HOFieldA","_HOFieldB","_HOFieldC","_HOFieldD"};
                for(u32 i=0;i<4;++i)cloud_gen_snapshot->SetTexture(_cloud_main_kernel,slots[i],graph.Resolve<Texture>(ho_handles[i]));
                cloud_gen_snapshot->SetVector("_HOFieldLo",Vector4f(ho_field->lo,0));
                cloud_gen_snapshot->SetVector("_HOFieldExtent",Vector4f(ho_field->extent,0));
                const auto shift=params._cloud_wind_advection-ho_field->wind;
                cloud_gen_snapshot->SetVector("_HOFieldShift",Vector4f(shift.x,0,shift.z,0));
            }
            else cloud_gen_snapshot->DisableKeyword("_CLOUD_HIGH_ORDER_TRANSPORT");
            {
                const auto cloud_gen_snapshot = _cloud_gen.Get();
                const u32 work_width=cur_rt->Width(),work_height=cur_rt->Height();
                auto [x, y, z] = cloud_gen_snapshot->CalculateDispatchNum(_cloud_main_kernel, work_width, work_height, 1);
                cmd->Dispatch(cloud_gen_snapshot.get(), _cloud_main_kernel, x, y, 1);
            }
            _history_write_executed = true;
        });

        if (tile_enabled)
        {
            graph.AddPass(tile_reset?"VolumetricClouds_TileWarmupFill":tile_reproject?"VolumetricClouds_TileReprojectV2":"VolumetricClouds_TileScatter",
                RDG::PassDesc{RDG::EPassType::kCompute},[&,this](RDG::RenderGraphBuilder &b)
            {
                b.Read((*phase_handles)[0]);b.Read((*phase_handles)[1]);
                auto color=b.Import(_cloud_rt_a.get());
                auto distance=b.Import(_cloud_opacity_distance.get());
                auto mask=b.Import(tile->stamp.get());
                if (tile_reproject)
                {
                    for (u32 i=0;i<4;++i)
                    {
                        (*original_handles)[2u*i]=(i==phase)?(*phase_handles)[0]:b.Import(tile->color[i].get());
                        (*original_handles)[2u*i+1u]=(i==phase)?(*phase_handles)[1]:b.Import(tile->distance[i].get());
                        if (i!=phase){b.Read((*original_handles)[2u*i]);b.Read((*original_handles)[2u*i+1u]);}
                    }
                    b.Read(depth_handle);
                }
                else if (!tile_reset)
                {
                    b.Read(color,EResourceUsage::kWriteUAV);
                    b.Read(distance,EResourceUsage::kWriteUAV);
                    b.Read(mask,EResourceUsage::kWriteUAV);
                }
                _cloud_cur_handle=b.Write(color,EResourceUsage::kWriteUAV);
                _cloud_distance_handle=b.Write(distance,EResourceUsage::kWriteUAV);
                *stamp_handle=b.Write(mask,EResourceUsage::kWriteUAV);
            },[=,this](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
            {
                const auto shader=_cloud_gen.Get();
                auto *phase_color=g.Resolve<Texture>((*phase_handles)[0]);auto *phase_distance=g.Resolve<Texture>((*phase_handles)[1]);
                auto *base_color=g.Resolve<RenderTexture>(_cloud_cur_handle);auto *base_distance=g.Resolve<RenderTexture>(_cloud_distance_handle);
                auto *mask=g.Resolve<Texture>(*stamp_handle);
                if(!_history_write_executed||!shader||!phase_color||!phase_distance||!base_color||!base_distance||!mask)
                {tile->valid=false;_history_write_executed=false;return;}
                shader->DisableKeyword("_TILE_RENDER");
                const auto kernel=shader->FindKernel(tile_reset?"CloudTileWarmupFill":tile_reproject?"CloudTileReprojectV2":"CloudTileScatter");
                if(kernel==kInvalidComputeShaderKernelId){tile->valid=false;_history_write_executed=false;return;}
                shader->SetVector("_CloudTex_TexelSize",base_color->TexelSize());
                shader->SetVector("_TilePhaseParams",Vector4f((f32)phase_offset.x,(f32)phase_offset.y,(f32)stamp,0.f));
                shader->SetTexture(kernel,"_TilePhaseColor",phase_color);shader->SetTexture(kernel,"_TilePhaseDistance",phase_distance);
                shader->SetTexture(kernel,"_CloudTex",base_color);shader->SetTexture(kernel,"_CloudOpacityRayDistance",base_distance);
                shader->SetTexture(kernel,"_TileOutputStamp",mask);
                if(tile_reproject)
                {
                    const char *cs[4]={"_V2Color0","_V2Color1","_V2Color2","_V2Color3"},*ds[4]={"_V2Distance0","_V2Distance1","_V2Distance2","_V2Distance3"};
                    const char *camera_names[4]={"_V2CameraStamp0","_V2CameraStamp1","_V2CameraStamp2","_V2CameraStamp3"};
                    const char *right_names[4]={"_V2RightFx0","_V2RightFx1","_V2RightFx2","_V2RightFx3"};
                    const char *up_names[4]={"_V2UpFy0","_V2UpFy1","_V2UpFy2","_V2UpFy3"};
                    const char *forward_names[4]={"_V2ForwardOx0","_V2ForwardOx1","_V2ForwardOx2","_V2ForwardOx3"};
                    const char *misc_names[4]={"_V2Misc0","_V2Misc1","_V2Misc2","_V2Misc3"};
                    for (u32 i=0;i<4;++i)
                    {
                        const auto &m=tile->meta[i];const u32 old=(i==phase)?0u:m.stamp;
                        shader->SetVector(camera_names[i],Vector4f(m.position,(f32)old));
                        shader->SetVector(right_names[i],Vector4f(m.right,m.fx));shader->SetVector(up_names[i],Vector4f(m.up,m.fy));
                        shader->SetVector(forward_names[i],Vector4f(m.forward,m.ox));
                        shader->SetVector(misc_names[i],Vector4f(m.oy,wind.x-m.wind.x,wind.z-m.wind.z,0.f));
                        shader->SetTexture(kernel,cs[i],g.Resolve<Texture>((*original_handles)[2u*i]));
                        shader->SetTexture(kernel,ds[i],g.Resolve<Texture>((*original_handles)[2u*i+1u]));
                    }
                    shader->SetTexture(kernel,"_CameraDepthTexture",g.Resolve<Texture>(depth_handle));
                }
                auto [x,y,z]=shader->CalculateDispatchNum(kernel,(tile_reset||tile_reproject)?base_color->Width():tile->color[phase]->Width(),
                    (tile_reset||tile_reproject)?base_color->Height():tile->color[phase]->Height(),1);
                cmd->Dispatch(shader.get(),kernel,x,y,1);
                tile->meta[phase]=current_meta;tile->valid=true;tile->scene=tile_scene;tile->scene_revision=tile_scene_revision;
                tile->environment_revision=tile_env_revision;tile->structure_revision=structure_revision;tile->camera_reset_revision=camera_reset_revision;
                tile->projection=projection;tile->medium=medium;tile->atmosphere=atmosphere;tile->air_shadow=air_shadow;
                tile->high_order_field=ho_field.get();tile->texture_revisions=texture_revisions;
                tile->structure_mask=params._structure_mask;tile->structure_slices=params._structure_slices;
                tile->wind=wind;tile->last_frame=frame_index;
                tile->position=camera_position;tile->forward=camera_forward;tile->up=camera_up;tile->light_dir=tile_light_dir;tile->light_color=tile_light_color;
                _history_camera_hash=camera_hash;_last_render_frame=frame_index;_previous_uv_jitter=current_uv_jitter;
                _previous_position=current_position;_previous_forward=current_forward;_previous_up=current_up;
                _previous_height=current_height;_previous_thickness=current_thickness;_previous_density_multiplier=current_density_multiplier;
                _previous_threshold=current_threshold;_previous_type_offset=current_type_offset;_previous_speed=current_speed;_previous_exposure=current_exposure;
                _previous_base_pos=current_base_pos;_previous_absorption=current_absorption;_previous_scattering=current_scattering;
                _previous_tile_render=true;_previous_high_quality=current_high_quality;_previous_economy_quality=current_economy_quality;
                _previous_cloud_underside_fill=current_underside_fill;_previous_unified_cloud_sun_scattering=current_unified_sun;_previous_low_sun_cloud_self_shadow=current_low_sun_shadow;
                _previous_fov=current_fov;_previous_aspect=current_aspect;_previous_near=current_near;_previous_far=current_far;_previous_projection_type=current_projection_type;_has_rendered=true;
            });
        }

        // Publish the reconstructed cloud layer for optional downstream motion; M4 still owns its ready flag.
        rendering_data._rg_handles._cloud_layer_color = _cloud_cur_handle;
        rendering_data._rg_handles._cloud_layer_distance = _cloud_distance_handle;
        bool phase_history_compatible=tile_enabled&&!tile_reset;
        if(phase_history_compatible)
            for(u32 i=0;i<4u;++i)
                if(i!=phase && (tile->meta[i].stamp==0u || tile->meta[i].stamp>stamp || stamp-tile->meta[i].stamp>3u))
                    phase_history_compatible=false;
        rendering_data._rg_handles._cloud_tile_history_compatible=phase_history_compatible;
        if (atmosphere)
        {
            rendering_data._rg_handles._cloud_layer_ready = &_history_write_executed;
            _history_valid = false; // Atmosphere transport consumes the reconstructed base; tile state is independent.
            return;
        }

        // M2b test: per-view residual AP begins behind the local fog, not at the camera when fog owns that range.
        const auto foreground_fog = rendering_data._rg_handles._volumetric_fog_accum;
        RDG::RGHandle aerial_l, aerial_t;
        const auto aerial_sun = rendering_data._rg_handles._environment_transmittance_lut;
        const auto aerial_ms = rendering_data._rg_handles._environment_mult_scatter_lut;
        const auto shader = _cloud_gen.Get();
        const auto *environment = rendering_data._scene_data._environment;
        const auto aerial_kernel = shader ? shader->FindKernel("CloudAerialPrefix") : kInvalidComputeShaderKernelId;
        _aerial_prefix_written = false;
        // Procedural atmosphere is not the medium represented by an HDRI sky.
        const bool aerial = camera.Type() == ECameraType::kPerspective && environment &&
                            !environment->_is_texture_source && aerial_sun.IsValid() && aerial_ms.IsValid() &&
                            aerial_kernel != kInvalidComputeShaderKernelId;
        if (aerial)
        {
            if (!_cloud_aerial_l || !_cloud_aerial_t)
            {
                TextureDesc desc{};
                desc._width = 96;
                desc._height = 54;
                desc._depth = 64;
                desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
                desc._is_random_access = true;
                desc._mip_num = 0;
                auto make = [&](const char *name)
                {
                    auto tex = Texture3D::Create(desc);
                    if (!tex)
                        return tex;
                    tex->Name(name);
                    tex->Apply();
                    return tex;
                };
                _cloud_aerial_l = make("CloudAerialL");
                _cloud_aerial_t = make("CloudAerialT");
            }
        }
        const bool schedule_aerial = aerial && _cloud_aerial_l && _cloud_aerial_t;
        if (schedule_aerial)
        {
            const auto schedule = [&, this](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(aerial_sun, EResourceUsage::kReadSRV);
                builder.Read(aerial_ms, EResourceUsage::kReadSRV);
                aerial_l = builder.Write(builder.Import(_cloud_aerial_l.get()), EResourceUsage::kWriteUAV);
                aerial_t = builder.Write(builder.Import(_cloud_aerial_t.get()), EResourceUsage::kWriteUAV);
            };
            graph.AddPass("VolumetricClouds_AerialPrefix", RDG::PassDesc{RDG::EPassType::kCompute}, schedule,
                [this, aerial_sun, aerial_ms, aerial_kernel, foreground_fog](RDG::RenderGraph &g, CommandBuffer *cmd, const RenderPassContext &context)
            {
                const auto compute = _cloud_gen.Get();
                auto *sun_lut = g.Resolve<Texture>(aerial_sun);
                auto *ms_lut = g.Resolve<Texture>(aerial_ms);
                if (!compute || !sun_lut || !ms_lut || !sun_lut->IsReady() || !ms_lut->IsReady() ||
                    !_cloud_aerial_l->IsReady() || !_cloud_aerial_t->IsReady())
                    return;
                const auto medium = ResolveAtmosphereMedium(context._scene_data._environment->_clouds, true);
                compute->SetVector("_M4AtmosphereMie",medium._mie);
                compute->SetVector("_AtmosphereDensity",medium._density);
                compute->SetVector("_AtmosphereOzone",medium._ozone);
                compute->SetFloat("_CloudAerialHasFog", foreground_fog.IsValid() ? 1.0f : 0.0f);
                compute->SetTexture(aerial_kernel, "_TexTransmittanceLUT", sun_lut);
                compute->SetTexture(aerial_kernel, "_TexMultScatterLUT", ms_lut);
                compute->SetTexture(aerial_kernel, "_CloudAerialLOut", _cloud_aerial_l.get());
                compute->SetTexture(aerial_kernel, "_CloudAerialTOut", _cloud_aerial_t.get());
                const auto [x, y, z] = compute->CalculateDispatchNum(aerial_kernel, 96, 54, 1);
                cmd->Dispatch(compute.get(), aerial_kernel, x, y, z);
                _aerial_prefix_written = true;
            });
        }
        graph.AddPass("VolumetricClouds_Compose", RDG::PassDesc(), [&, this](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(_cloud_cur_handle);
            if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
                builder.Read(rendering_data._rg_handles._pre_exposure_ev, EResourceUsage::kReadSRV);
            if (foreground_fog.IsValid())
            {
                builder.Read(foreground_fog, EResourceUsage::kReadSRV);
                if (aerial_sun.IsValid())
                    builder.Read(aerial_sun, EResourceUsage::kReadSRV);
            }
            if (schedule_aerial || foreground_fog.IsValid())
                builder.Read(_cloud_distance_handle, EResourceUsage::kReadSRV);
            if (schedule_aerial)
            {
                builder.Read(aerial_l, EResourceUsage::kReadSRV);
                builder.Read(aerial_t, EResourceUsage::kReadSRV);
            }
            builder.Read(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
            rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target);
        }, [this, camera_hash, frame_index, current_uv_jitter, current_position, current_forward, current_up,
            current_height, current_thickness, current_density_multiplier, current_threshold, current_type_offset,
            current_speed, current_exposure, current_base_pos, current_absorption, current_scattering,
            current_high_quality, current_economy_quality, current_underside_fill, current_unified_sun, current_low_sun_shadow, current_fov, current_aspect, current_near, current_far, current_projection_type,
            tile_enabled, foreground_fog, schedule_aerial, aerial_l, aerial_t]
           (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &data)
        {
            auto *cur_rt = graph.Resolve<RenderTexture>(_cloud_cur_handle);
            if (cur_rt == nullptr || !_history_write_executed)
            {
                _history_valid = false;
                return;
            }

            cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kLoad);
            cmd->SetRenderTarget(data._rg_handles._color_target);
            _global_cloud->SetTexture("_CloudTex", cur_rt);
            auto *fog_texture = foreground_fog.IsValid() ? graph.Resolve<Texture>(foreground_fog) : nullptr;
            const bool aerial_ready = schedule_aerial && _aerial_prefix_written;
            auto *cloud_distance = (fog_texture || aerial_ready) ? graph.Resolve<Texture>(_cloud_distance_handle) : nullptr;
            const bool compose_fog = fog_texture && cloud_distance;
            if (compose_fog)
            {
                static const String kInputDistance = "_CloudOpacityRayDistance";
                _global_cloud->SetTexture("_VolumetricFogAccum", fog_texture);
                _global_cloud->SetTexture(kInputDistance, cloud_distance);
            }
            if (aerial_ready && cloud_distance)
            {
                _global_cloud->SetTexture("_CloudOpacityRayDistance", cloud_distance);
                _global_cloud->SetTexture("_CloudAerialL", graph.Resolve<Texture>(aerial_l));
                _global_cloud->SetTexture("_CloudAerialT", graph.Resolve<Texture>(aerial_t));
            }
            cmd->DrawFullScreenQuad(_global_cloud.get(), aerial_ready && cloud_distance ? (compose_fog ? 4 : 3) : (compose_fog ? 2 : 1));
            if (_history_write_executed && !tile_enabled)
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
                _previous_tile_render = false;
                _previous_high_quality = current_high_quality;
                _previous_economy_quality = current_economy_quality;
                _previous_cloud_underside_fill = current_underside_fill;
                _previous_unified_cloud_sun_scattering = current_unified_sun;
                _previous_low_sun_cloud_self_shadow = current_low_sun_shadow;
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
        const auto *environment = rendering_data._scene_data._environment;
        const u32 divisor = environment ? environment->_clouds.CloudResolutionDivisor() : 1u;
        const u32 width = std::max(1u, (rendering_data._view._width + divisor - 1u) / divisor);
        const u32 height = std::max(1u, (rendering_data._view._height + divisor - 1u) / divisor);
        if (_cloud_rt_a == nullptr || _cloud_rt_b == nullptr || _cloud_opacity_distance == nullptr ||
            _cloud_rt_a->Width() != width || _cloud_rt_a->Height() != height || rendering_data._view._is_res_changed)
        {
            _history_valid = false;
            _cloud_rt_a = RenderTexture::Create(width, height, "CloudTexA", ERenderTargetFormat::kRGBAHalf, false, false, true);
            _cloud_rt_b = RenderTexture::Create(width, height, "CloudTexB", ERenderTargetFormat::kRGBAHalf, false, false, true);
            // Metres in float32: authored regions can exceed the 65.5 km range of raw half-float depths.
            _cloud_opacity_distance = RenderTexture::Create(width, height,
                "CloudOpacityRayDistance", ERenderTargetFormat::kRFloat, false, false, true);
        }
    }
    void VolumetricCloudsPass::UpdateShaderParams(const CloudsShaderParams &params, ComputeShader &shader)
    {
        // The shared shader is configured immediately before this view's dispatch.
        // Keep mutually exclusive quality keywords explicit across views.
        shader.DisableKeyword("_QUALITY_LOW");
        shader.DisableKeyword("_QUALITY_HIGH");
        shader.DisableKeyword("_QUALITY_ECONOMY");
        shader.EnableKeyword(params._economy_quality ? "_QUALITY_ECONOMY" :
                             params._is_high_quailty ? "_QUALITY_HIGH" : "_QUALITY_LOW");
        shader.SetVector("_BaseWorldPos", params._base_pos);
        shader.SetVector("_Params", params._params);
        shader.SetVector("_Absorption", params._absorption);
        shader.SetVector("_Scattering", params._scattering);
        shader.SetFloat("_Exposure", params._exposure);
        shader.SetFloat("_DensityMultply", params._density_multply);
        shader.SetFloat("_Threshold", params._threshold);
        shader.SetFloat("_thickness", params._thickness);
        shader.SetFloat("_height", params._height);
        static const String kRegionCount = "_CloudRegionCount";
        shader.SetFloat(kRegionCount, static_cast<f32>(params._region_count));
        shader.SetFloat("_CloudUndersideFill", params._cloud_underside_fill);
        static const String kCoverageWorld = "_CloudCoverageWorld";
        if (params._region_count > 0u)
            shader.SetVector(kCoverageWorld, params._coverage_world);
        shader.SetFloat("_CloudCoverageAdvected", params._coverage_advected ? 1.0f : 0.0f);
        const float erosion_code=static_cast<float>(CloudShapeMetadata(params,1u));
        const float shape_options=CloudShapeAtlas(params)?-(1.f+erosion_code):erosion_code;
        shader.SetVector("_CloudWindAdvection", Vector4f(params._cloud_wind_advection, shape_options));
        shader.SetFloat("_CloudStructureMask", static_cast<f32>(params._structure ? params._structure_mask : 0u));
        shader.SetFloat("_CloudStructureSliceCount", static_cast<f32>(params._structure_slices));
        shader.SetVector("_HeroCloudOptions", Vector4f(params._hero_cloud_strength, params._hero_cloud_voxel_m, 0.0f, 0.0f));
        if (params._hero_cloud_density)
        {
            shader.SetVector("_HeroCloudRow0", params._hero_cloud_world_to_uvw[0]);
            shader.SetVector("_HeroCloudRow1", params._hero_cloud_world_to_uvw[1]);
            shader.SetVector("_HeroCloudRow2", params._hero_cloud_world_to_uvw[2]);
        }
        if (params._region_count > 0u)
        {
            static const String kBounds[] = {"_CloudRegionBounds0", "_CloudRegionBounds1", "_CloudRegionBounds2", "_CloudRegionBounds3"};
            static const String kShape[] = {"_CloudRegionShape0", "_CloudRegionShape1", "_CloudRegionShape2", "_CloudRegionShape3"};
            static const String kDensity = "_CloudRegionDensity";
            static_assert(std::size(kBounds) == ECS::EnvironmentCloudSettings::kMaxRegions);
            for (u32 i = 0u; i < params._region_count; ++i)
            {
                shader.SetVector(kBounds[i], params._region_bounds[i]);
                shader.SetVector(kShape[i], params._region_shape[i]);
            }
            shader.SetVector(kDensity, params._region_densities);
        }
    }


    // Prototype-only launch option. Keep the mainline default and component schema intact.
    static int M4CloudTransportTrialMode()
    {
        static const int mode = [] {
            const char *value=std::getenv("AILU_M4_CLOUD_TRANSPORT_TRIAL");
            const std::string_view v(value?value:"");
            return v=="add" ? 1 : v=="occluded" ? 2 : v=="approx" ? 3 : 0;
        }();
        return mode;
    }


    struct M4ApproxLayout
    {
        Vector4f footprint = Vector4f::kZero;
        f32 base = 0.f, thickness = 0.f;
    };
    static M4ApproxLayout ResolveM4ApproxLayout(const ECS::EnvironmentCloudSettings &clouds)
    {
        const auto bounded=[](f32 v,f32 fallback,f32 lo,f32 hi){return std::isfinite(v)?std::clamp(v,lo,hi):fallback;};
        f32 minx=1e20f,minz=1e20f,maxx=-1e20f,maxz=-1e20f,minbase=12000.f,maxtop=0.f;
        const u32 count=std::min(clouds._region_count,ECS::EnvironmentCloudSettings::kMaxRegions);
        for(u32 i=0;i<count;i++){
            const auto &r=clouds.Region(i);
            const f32 x=bounded(r._center_xz.x,0.f,-100000.f,100000.f),z=bounded(r._center_xz.y,0.f,-100000.f,100000.f);
            const f32 ex=bounded(r._half_extent_xz.x,3500.f,200.f,25000.f),ez=bounded(r._half_extent_xz.y,3500.f,200.f,25000.f);
            const f32 base=bounded(r._base,1600.f,100.f,12000.f),height=bounded(r._thickness,1800.f,100.f,8000.f);
            minx=std::min(minx,x-ex);minz=std::min(minz,z-ez);maxx=std::max(maxx,x+ex);maxz=std::max(maxz,z+ez);
            minbase=std::min(minbase,base);maxtop=std::max(maxtop,base+height);
        }
        return count?M4ApproxLayout{Vector4f(minx,minz,maxx-minx,maxz-minz),minbase,maxtop-minbase}:M4ApproxLayout{};
    }

    // Opt-in, per-view owned, fixed WORLD anchor; full simultaneous 6-face update, no mixed weather epochs.
    // Low-frequency ambient only. Neither cloud shading nor direct sun reads this probe.
    void VolumetricCloudsPass::RecordCloudAngularProbe(RDG::RenderGraph &g,RenderPassContext &data)
    {
        const auto *env=data._scene_data._environment;
        if(!env || !env->_clouds._cloud_aware_diffuse_sh || env->_is_texture_source || !env->_enable_ibl || std::abs(env->_intensity-1.f)>1e-4f || std::abs(env->_rotation)>1e-4f) return;
        auto shader=_cloud_gen.Get(); if(!shader) return;
        auto k=shader->FindKernel("CloudAngularProbe"); if(k==kInvalidComputeShaderKernelId) return;
        auto params=_params;auto &r=data._rg_handles;
        auto select_probe=[params](ComputeShader &s) {
            s.DisableKeyword("_QUALITY_LOW"); s.DisableKeyword("_QUALITY_HIGH"); s.DisableKeyword("_QUALITY_ECONOMY");
            s.EnableKeyword(params._economy_quality?"_QUALITY_ECONOMY":params._is_high_quailty?"_QUALITY_HIGH":"_QUALITY_LOW");
            if(params._unified_cloud_sun_scattering)s.EnableKeyword("_UNIFIED_CLOUD_SUN_SCATTERING");else s.DisableKeyword("_UNIFIED_CLOUD_SUN_SCATTERING");
            if(params._low_sun_cloud_self_shadow)s.EnableKeyword("_LOW_SUN_CLOUD_SELF_SHADOW");else s.DisableKeyword("_LOW_SUN_CLOUD_SELF_SHADOW");
            s.EnableKeyword("_CLOUD_DIFFUSE_SH");
        };
        select_probe(*shader);
        const auto probe_variant=shader->ActiveVariant(k);
        const bool probe_ready=shader->GetKernelVariantState(k,probe_variant)==EShaderVariantState::kReady &&
                               shader->GetKernelVariantCompilationState(k,probe_variant)==EShaderVariantState::kReady &&
            shader->TrySetKernelFloat4(k,"_CloudProbeAnchor",Vector4f::kZero) &&
            shader->TrySetKernelFloat4(k,"_CloudProbeControls",Vector4f::kZero) &&
            shader->TrySetKernelFloat4(k,"_CloudProbeSkyTint",Vector4f::kZero) &&
            shader->TrySetKernelFloat4(k,"_CloudProbeGroundTint",Vector4f::kZero);
        shader->DisableKeyword("_CLOUD_DIFFUSE_SH");
        if(!probe_ready)return;
        const auto sky=r._sky_view_lut, sun=r._environment_transmittance_lut, ms=r._environment_mult_scatter_lut;
        if(!sky.IsValid()||!sun.IsValid()||!ms.IsValid()) return;
        auto shape=_shape_noise,detail=_detail_noise;
        auto structure=params._structure?params._structure:shape;
        auto hero=params._hero_cloud_density?params._hero_cloud_density:shape;
        Texture *weather=params._region_count?params._coverage.get():_weather_map.get();
        if(params._hero_cloud_density && !params._region_count) weather=Texture::s_p_default_white;
        Texture *paint=params._coverage_advected?params._coverage_paint.get():Texture::s_p_default_white;
        if(!shape||!detail||!structure||!hero||!weather||!paint||!shape->IsReady()||!detail->IsReady()||
           !structure->IsReady()||!hero->IsReady()||!weather->IsReady()||!paint->IsReady())return;
        // Scene-global reference receiver, metres. The local specular probe system is not replaced.
        const Vector3f anchor{0.f,200.f,0.f};
        constexpr u16 size=16u;
        if(!_angular_probe){
            auto p=MakeScope<AngularProbeState>();
            p->cube=RenderTexture::Create(size,"CloudDiffuseSH Sky And Cloud",ERenderTargetFormat::kRGBAHalf,false,true,true);
            if(!p->cube)return;
            _angular_probe=std::move(p);
        }
        auto &p=*_angular_probe;
        if(!p.sh.IsProjectionReady()||!p.cube->IsReady())return;
        const auto ch=g.Import(p.cube.get());
        auto sh=g.Import(shape.get()),dh=g.Import(detail.get()),st=g.Import(structure.get()),hh=g.Import(hero.get()),
             wh=g.Import(weather),ph=g.Import(paint);
        if(!ch.IsValid()||!sh.IsValid()||!dh.IsValid()||!st.IsValid()||
           !hh.IsValid()||!wh.IsValid()||!ph.IsValid()) return;
        const auto medium=ResolveAtmosphereMedium(env->_clouds,true);
        const auto skyColor=env->_sky_color,groundColor=env->_ground_color;
        const bool airShadows=env->_clouds._m4_air_shadow;
        const auto outputs=std::make_shared<RDG::RGHandle>();
        g.AddPass("CloudDiffuseSH_Probe16", RDG::PassDesc{RDG::EPassType::kCompute},
          [=](RDG::RenderGraphBuilder &b){
              b.Read(sky);b.Read(sun);b.Read(ms);b.Read(sh);b.Read(dh);if(st!=sh)b.Read(st);
              if(hh!=sh&&hh!=st)b.Read(hh);b.Read(wh);if(ph!=wh)b.Read(ph);
              *outputs=b.WriteRange(ch,EResourceUsage::kWriteUAV,0u,1u,0u,6u);
          },[=,this](RDG::RenderGraph &graph,CommandBuffer *cmd,const RenderPassContext &ctx){
              UpdateShaderParams(params,*shader);
              select_probe(*shader);
              shader->SetTexture3DFullMipChain(k,"_ShapeNoise",graph.Resolve<Texture3D>(sh));
              shader->SetTexture3DFullMipChain(k,"_DetailNoise",graph.Resolve<Texture3D>(dh));
              shader->SetTexture3DFullMipChain(k,"_CloudStructure",graph.Resolve<Texture3D>(st));
              shader->SetTexture3DFullMipChain(k,"_HeroCloudDensity",graph.Resolve<Texture3D>(hh));
              shader->SetTexture(k,"_WeatherMap",graph.Resolve<Texture>(wh));shader->SetTexture(k,"_CloudCoveragePaint",graph.Resolve<Texture>(ph));
              shader->SetTexture(k,"_TexSkyViewLUT",graph.Resolve<Texture>(sky));shader->SetTexture(k,"_TexTransmittanceLUT",graph.Resolve<Texture>(sun));
              shader->SetTexture(k,"_TexMultScatterLUT",graph.Resolve<Texture>(ms));
              shader->SetFloat("_CloudGroundAlbedo",medium._ozone.w);
              shader->SetVector("_M4AtmosphereMie",medium._mie);shader->SetVector("_AtmosphereDensity",medium._density);shader->SetVector("_AtmosphereOzone",medium._ozone);
              shader->TrySetKernelFloat4(k,"_CloudProbeControls",Vector4f(1.f,airShadows?1.f:0.f,0.f,0.f));
              shader->TrySetKernelFloat4(k,"_CloudProbeSkyTint",skyColor);shader->TrySetKernelFloat4(k,"_CloudProbeGroundTint",groundColor);
              const auto [x,y,z]=shader->CalculateDispatchNum(k,size,size,1u);
              for(u16 face=0;face<6;++face){
                  auto f=static_cast<ECubemapFace>(face+1u);
                  shader->TrySetKernelFloat4(k,"_CloudProbeAnchor",Vector4f(anchor,static_cast<float>(face)));
                  shader->SetTexture(k,"_CloudProbeComposed",graph.Resolve<Texture>(*outputs),f,0u);
                  cmd->Dispatch(shader.get(),k,x,y,z);
              }
              shader->DisableKeyword("_CLOUD_DIFFUSE_SH");
          });
        const auto coeffs=p.sh.RecordRenderGraph(g,*outputs);
        if(coeffs.IsValid()) r._environment_sh=coeffs; // surface and fog ambient only
    }

    void VolumetricCloudsPass::RecordSolarAtlas(RDG::RenderGraph &graph, RenderPassContext &data)
    {
        const auto params = _params;
        const auto shader = _cloud_gen.Get();
        Texture *weather = params._region_count > 0u ? params._coverage.get() : _weather_map.get();
        if (params._hero_cloud_density && params._region_count == 0u)
            weather = Texture::s_p_default_white;
        auto *weather_paint = params._coverage_advected ? params._coverage_paint.get() : nullptr;
        const auto *scene = ConstantBuffer::As<CBufferPerSceneData>(data._view._p_per_scene_cbuf);
        const auto *camera = data._view._camera;
        if ((params._params.x < 0.5f && params._region_count == 0u && !params._hero_cloud_density) || !shader || !scene || !camera || scene->_ActiveLightCount.x < 1.0f ||
            !data._rg_handles._sky_view_lut.IsValid() || !data._rg_handles._depth_tex.IsValid() ||
            !_shape_noise || !_detail_noise || !weather ||
            !_shape_noise->IsReady() || !_detail_noise->IsReady() || !weather->IsReady() ||
            (params._coverage_advected && (!weather_paint || !weather_paint->IsReady())))
            return;
        const auto kernel = shader->FindKernel("CloudSolarAtlasBake");
        if (kernel == kInvalidComputeShaderKernelId)
            return;

        const auto sun = -scene->_MainlightWorldPosition;
        const f32 len2 = sun.x * sun.x + sun.y * sun.y + sun.z * sun.z;
        if (!std::isfinite(len2) || len2 < 1.0e-8f || sun.y <= 0.05f * std::sqrt(len2))
            return;
        static const bool reference_airlight = []
        {
            const char *setting = std::getenv("AILU_CLOUD_AIRLIGHT_TRIAL");
            const std::string_view mode(setting ? setting : "");
            return mode == "reference" || mode == "reference_unshadowed";
        }();
        const bool match_reference = reference_airlight && params._params.x > 3.5f;
        // Opt-in diagnostic override; default/reference budgets remain unchanged.
        static const u16 test_resolution = [] () -> u16
        {
            const char *raw = std::getenv("AILU_M4_TEST_ATLAS_RESOLUTION");
            const std::string_view value(raw ? raw : "");
            if (value == "128") return 128u;
            if (value == "256") return 256u;
            if (value == "512") return 512u;
            return 0u;
        }();
        const u16 resolution = test_resolution ? test_resolution : (match_reference ? 256u : 128u);
        const f32 extent = match_reference ? 28000.0f : 32768.0f;
        const f32 step = extent / resolution;
        const auto eye = camera->Position();
        const auto planet = scene->_AtmospherePlanet;
        const f32 receiver_y = planet.y;
        const f32 ox = std::floor(eye.x / step) * step - extent * .5f;
        const f32 oz = std::floor(eye.z / step) * step - extent * .5f;
        const f32 slope_x = sun.x / sun.y;
        const f32 slope_z = sun.z / sun.y;
        if (!std::isfinite(ox) || !std::isfinite(oz) || std::abs(ox-planet.x) > 100000.0f || std::abs(oz-planet.z) > 100000.0f)
            return;
        TextureDesc desc(resolution, resolution, ERenderTargetFormat::kRGBAHalf);
        desc._is_random_access = true;
        desc._mip_num = 1u;
        desc._load = ELoadStoreAction::kNotCare;
        const auto atlas = graph.CreateResource(desc, params._region_count > 0u ? "EnvironmentCloudSolarAtlas" : "CloudFogTrialSolarAtlas");
        const auto shape_handle = graph.Import(_shape_noise.get());
        const auto detail_handle = graph.Import(_detail_noise.get());
        const auto structure_handle = params._structure ? graph.Import(params._structure.get()) : shape_handle;
        const auto hero_handle = params._hero_cloud_density ? graph.Import(params._hero_cloud_density.get()) : shape_handle;
        const auto weather_handle = graph.Import(weather);
        const auto paint_handle = weather_paint ? graph.Import(weather_paint) : RDG::RGHandle{};
        if (!atlas.IsValid() || !shape_handle.IsValid() || !detail_handle.IsValid() || !weather_handle.IsValid() || !structure_handle.IsValid() || !hero_handle.IsValid() ||
            (weather_paint && !paint_handle.IsValid()))
            return;
        const Vector4f footprint(ox, oz, extent, extent);
        auto version = std::make_shared<RDG::RGHandle>();
        graph.AddPass(params._region_count > 0u ? "EnvironmentClouds_SolarAtlas" : "CloudFogTrial_SolarAtlas",
            RDG::PassDesc(RDG::EPassType::kCompute),
            [atlas, version, shape_handle, detail_handle, weather_handle, paint_handle, structure_handle, hero_handle](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(shape_handle, EResourceUsage::kReadSRV);
            if (structure_handle != shape_handle)
                builder.Read(structure_handle, EResourceUsage::kReadSRV);
            if (hero_handle != shape_handle && hero_handle != structure_handle)
                builder.Read(hero_handle, EResourceUsage::kReadSRV);
                builder.Read(detail_handle, EResourceUsage::kReadSRV);
                builder.Read(weather_handle, EResourceUsage::kReadSRV);
                if (paint_handle.IsValid())
                    builder.Read(paint_handle, EResourceUsage::kReadSRV);
                *version = builder.Write(atlas, EResourceUsage::kWriteUAV);
            },
            [this, version, params, shader, kernel, footprint, shape_handle, detail_handle, weather_handle, paint_handle, structure_handle, hero_handle, match_reference, receiver_y]
            (RDG::RenderGraph &rdg, CommandBuffer *cmd, const RenderPassContext &)
            {
                auto *texture = rdg.Resolve<Texture>(*version);
                auto *shape = rdg.Resolve<Texture3D>(shape_handle);
                auto *detail = rdg.Resolve<Texture3D>(detail_handle);
                auto *weather = rdg.Resolve<Texture>(weather_handle);
                auto *paint = paint_handle.IsValid() ? rdg.Resolve<Texture>(paint_handle) : nullptr;
                auto *structure = rdg.Resolve<Texture3D>(structure_handle);
                auto *hero = rdg.Resolve<Texture3D>(hero_handle);
                if (!texture || !shape || !detail || !weather || !structure || !hero || !texture->IsReady())
                    return;
                UpdateShaderParams(params, *shader);
                shader->SetTexture3DFullMipChain(kernel, "_CloudStructure", structure);
                shader->SetTexture3DFullMipChain(kernel, "_HeroCloudDensity", hero);
                shader->SetVector("_CloudSolarFootprint", footprint);
                shader->SetVector("_CloudSolarBakeOptions", Vector4f(receiver_y, 0.07f / (6000.0f / 128.0f), 64.0f, match_reference || params._region_count > 0u ? 64.0f : 0.0f));
                shader->SetTexture3DFullMipChain(kernel, "_ShapeNoise", shape);
                shader->SetTexture3DFullMipChain(kernel, "_DetailNoise", detail);
                shader->SetTexture(kernel, "_WeatherMap", weather);
                shader->SetTexture(kernel, "_CloudCoveragePaint", paint ? paint : Texture::s_p_default_white);
                shader->SetTexture(kernel, "_CloudSolarBakeOutput", texture);
                const auto [x, y, z] = shader->CalculateDispatchNum(kernel, texture->Width(), texture->Height(), 1u);
                cmd->Dispatch(shader.get(), kernel, x, y, z);
            });
        auto &published = data._rg_handles._fog_cloud_solar_atlas;
        published._texture = *version;
        published._world_to_u = Vector4f(1.0f / extent, -slope_x / extent, 0.0f, (slope_x*receiver_y-ox) / extent);
        published._world_to_v = Vector4f(0.0f, -slope_z / extent, 1.0f / extent, (slope_z*receiver_y-oz) / extent);
        published._receiver_top = params._hero_cloud_density
            ? (params._region_count ? std::min(params._height, params._hero_cloud_base_m-receiver_y) : params._hero_cloud_base_m-receiver_y)

            : params._height;
        // Full current-frame cache first: this opt-in variant measures actual scene
        // density and composition before introducing persistent per-view epochs.
        const auto *env = data._scene_data._environment;
        const auto sun_lut = data._rg_handles._environment_transmittance_lut;
        const int mode=M4CloudTransportTrialMode();
        if (!mode || !env || !env->_clouds._m4_airlight ||
            !env->_clouds._m4_air_shadow || !sun_lut.IsValid() ||
            params._region_count == 0u || params._hero_cloud_density || published._receiver_top <= 0)
            return;
        const auto medium=ResolveAtmosphereMedium(env->_clouds,true);
        const auto solar_atlas=published;
        const auto approx_layout=ResolveM4ApproxLayout(env->_clouds);
        const char *approx_names[]={"M4ApproxDensityBake","M4ApproxSolarSweep","M4ApproxCoarseBake","M4ApproxClearBake","M4ApproxAmbientBake","M4ApproxIncidentBake","M4ApproxConvolve"};
        const char *kernel_names[]={"M4TransportDensityBake","M4TransportSolarBake","M4TransportGroundSourceBake",
            "M4TransportGroundCloudBake","M4TransportIncidentBake","M4TransportWeightsBake","M4TransportConvolve"};
        std::array<ComputeShaderKernelId,7> kernels{};
        for (size_t i=0;i<kernels.size();++i)
        {
            kernels[i]=shader->FindKernel(mode==3?approx_names[i]:kernel_names[i]);
            if (!shader->IsKernelValid(kernels[i]) ||
                shader->GetKernelVariantState(kernels[i],shader->ActiveVariant(kernels[i]))!=EShaderVariantState::kReady)
                return;
        }
        const auto make=[&](const char *name,u16 w,u16 h,u16 d,ERenderTargetFormat format=ERenderTargetFormat::kRGBAHalf)
        {
            TextureDesc tex(w,h,format,d>1?ETextureDimension::kTex3D:ETextureDimension::kTex2D);
            tex._depth=d; tex._is_color_target=false; tex._is_random_access=true; tex._mip_num=1;
            tex._load=ELoadStoreAction::kNotCare;
            return graph.CreateResource(tex,name);
        };
        using Bind=std::pair<const char*,RDG::RGHandle>;
        const auto schedule=[&,this](const char *pass,ComputeShaderKernelId k,RDG::RGHandle output,const char *out_name,
            u16 w,u16 h,u16 d,std::vector<Bind> sources,bool original_density=false)
        {
            auto out=std::make_shared<RDG::RGHandle>();
            graph.AddPass(pass,RDG::PassDesc{RDG::EPassType::kCompute},
                [output,sources,out,original_density,shape_handle,detail_handle,structure_handle,hero_handle,weather_handle,paint_handle](RDG::RenderGraphBuilder &b)
                {
                    std::vector<RDG::RGHandle> seen;
                    const auto read=[&](RDG::RGHandle x){if(x.IsValid()&&std::find(seen.begin(),seen.end(),x)==seen.end()){b.Read(x);seen.push_back(x);}};
                    for(const auto &v:sources)read(v.second);
                    if(original_density){read(shape_handle);read(detail_handle);read(structure_handle);read(hero_handle);read(weather_handle);read(paint_handle);}
                    *out=b.Write(output,EResourceUsage::kWriteUAV);
                },
                [this,params,shader,solar_atlas,medium,k,out,out_name,w,h,d,sources,original_density,shape_handle,detail_handle,structure_handle,hero_handle,weather_handle,paint_handle,mode,approx_layout]
                (RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
                {
                    auto *target=g.Resolve<Texture>(*out);
                    if(!target||!target->IsReady())return;
                    UpdateShaderParams(params,*shader);
                    if(mode==3)shader->SetVector("_CloudSolarFootprint",approx_layout.footprint);
                    shader->SetVector("_M4AtmosphereMie",medium._mie);
                    shader->SetVector("_AtmosphereDensity",medium._density);
                    shader->SetVector("_AtmosphereOzone",medium._ozone);
                    shader->SetVector("_M4SolarU",solar_atlas._world_to_u);
                    shader->SetVector("_M4SolarV",solar_atlas._world_to_v);
                    shader->SetVector("_M4SolarBounds",Vector4f(1,solar_atlas._receiver_top,0,0));
                    for(const auto &v:sources)
                    {
                        auto *tex=g.Resolve<Texture>(v.second);
                        if(!tex||!tex->IsReady())return;
                        shader->SetTexture(k,v.first,tex);
                    }
                    if(original_density)
                    {
                        auto *shape=g.Resolve<Texture3D>(shape_handle),*detail=g.Resolve<Texture3D>(detail_handle);
                        auto *structure=g.Resolve<Texture3D>(structure_handle),*hero=g.Resolve<Texture3D>(hero_handle);
                        auto *weather=g.Resolve<Texture>(weather_handle);
                        auto *paint=paint_handle.IsValid()?g.Resolve<Texture>(paint_handle):nullptr;
                        if(!shape||!detail||!structure||!hero||!weather)return;
                        shader->SetTexture3DFullMipChain(k,"_ShapeNoise",shape);
                        shader->SetTexture3DFullMipChain(k,"_DetailNoise",detail);
                        shader->SetTexture3DFullMipChain(k,"_CloudStructure",structure);
                        shader->SetTexture3DFullMipChain(k,"_HeroCloudDensity",hero);
                        shader->SetTexture(k,"_WeatherMap",weather);
                        shader->SetTexture(k,"_CloudCoveragePaint",paint?paint:Texture::s_p_default_white);
                    }
                    shader->SetTexture(k,out_name,target);
                    auto [x,y,z]=shader->CalculateDispatchNum(k,w,h,d);
                    cmd->Dispatch(shader.get(),k,x,y,z);
                });
            return *out;
        };

        if(mode==3)
        {
            const auto sky=data._rg_handles._sky_view_lut,ms=data._rg_handles._environment_mult_scatter_lut;
            if(!sky.IsValid()||!ms.IsValid())return;
            // All resources local to this render graph/view. Publish the final field only via the graph dependency.
            const auto density=make("M4ApproxDensity",64,32,64);
            const auto solar=make("M4ApproxSolar",64,64,64,ERenderTargetFormat::kRGBAFloat);
            const auto coarse=make("M4ApproxCoarse",20,12,20);
            const auto clear=make("M4ApproxClear",88,16,1);
            const auto ambient=make("M4ApproxAmbient",20,12,60);
            const auto incident=make("M4ApproxIncident",9,9,128);
            const auto field=make("M4CloudTransportField",9,9,80);
            const auto d=schedule("AtmosphereTransport_ApproxDensity",kernels[0],density,"_M4ApproxDensityOut",64,32,64,{},true);
            const auto t=schedule("AtmosphereTransport_ApproxSolar",kernels[1],solar,"_M4ApproxSolarOut",64,64,1,{{"_M4ApproxDensity",d}});
            const auto q=schedule("AtmosphereTransport_ApproxCoarse",kernels[2],coarse,"_M4ApproxCoarseOut",20,12,20,{{"_M4ApproxDensity",d}});
            const auto c=schedule("AtmosphereTransport_ApproxClear",kernels[3],clear,"_M4ApproxClearOut",88,16,1,
                {{"_TexTransmittanceLUT",sun_lut},{"_TexMultScatterLUT",ms},{"_TexSkyViewLUT",sky}});
            const auto a=schedule("AtmosphereTransport_ApproxAmbient",kernels[4],ambient,"_M4ApproxAmbientOut",20,12,20,
                {{"_M4ApproxCoarse",q},{"_M4ApproxClear",c},{"_M4SolarAtlas",solar_atlas._texture},{"_TexTransmittanceLUT",sun_lut}});
            const auto i=schedule("AtmosphereTransport_ApproxIncident",kernels[5],incident,"_M4ApproxIncidentOut",9,9,128,
                {{"_M4ApproxDensity",d},{"_M4ApproxSolar",t},{"_M4ApproxAmbient",a},{"_M4ApproxClear",c},{"_TexTransmittanceLUT",sun_lut}});
            schedule("AtmosphereTransport_ApproxConvolve",kernels[6],field,"_M4ApproxFieldOut",9,9,80,{{"_M4ApproxIncident",i}});
            return;
        }

        const auto density=make("M4TransportDensity",64,32,64);
        const auto solar=make("M4TransportSolar",64,32,64);
        const auto gsource=make("M4TransportGroundSource",20,20,60);
        const auto gcloud=make("M4TransportGroundCloud",48,48,1);
        const auto incident=make("M4TransportIncident",32,32,192);
        const auto weights=make("M4TransportWeights",48,64,1);
        const auto field=make("M4CloudTransportField",32,32,260);
        const auto d=schedule("AtmosphereTransport_CloudDensity",kernels[0],density,"_M4TransportDensityOut",64,32,64,{},true);
        const auto t=schedule("AtmosphereTransport_CloudSolar",kernels[1],solar,"_M4TransportSolarOut",64,32,64,{{"_M4TransportDensity",d}});
        const auto g=schedule("AtmosphereTransport_CloudGroundSource",kernels[2],gsource,"_M4TransportGroundSourceOut",20,20,20,
            {{"_M4TransportDensity",d},{"_M4SolarAtlas",solar_atlas._texture},{"_TexTransmittanceLUT",sun_lut}});
        const auto a=schedule("AtmosphereTransport_CloudGroundIrradiance",kernels[3],gcloud,"_M4TransportGroundCloudOut",48,48,1,
            {{"_M4TransportDensity",d},{"_M4TransportSolar",t},{"_M4TransportGroundSource",g},{"_TexTransmittanceLUT",sun_lut}});
        const auto i=schedule("AtmosphereTransport_CloudIncident",kernels[4],incident,"_M4TransportIncidentOut",32,32,192,
            {{"_M4TransportDensity",d},{"_M4TransportSolar",t},{"_M4TransportGroundSource",g},{"_M4TransportGroundCloud",a},{"_TexTransmittanceLUT",sun_lut}});
        const auto weight=schedule("AtmosphereTransport_CloudPhaseWeights",kernels[5],weights,"_M4TransportWeightsOut",48,64,1,{});
        schedule("AtmosphereTransport_CloudConvolve",kernels[6],field,"_M4CloudTransportFieldOut",32,32,260,
            {{"_M4TransportIncident",i},{"_M4TransportWeights",weight}});
    }

#pragma endregion

    AtmosphereTransportPass::AtmosphereTransportPass() : RenderPass("AtmosphereTransport")
    {
        // After CloudMain (455, registered earlier); before water/transparent/TAA snapshot.
        _event = ERenderPassEvent::kAfterMotionVector;
        _compute = AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/volumetric_cloud.alasset");
        auto shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/global_volumetric_cloud.alasset");
        _compose = MakeRef<Material>(shader.get(), "Runtime/AtmosphereTransport");
    }

    bool AtmosphereTransportPass::Prepare()
    {
        const auto shader = _compute.Get();
        if (!shader || !_compose) return false;
        const auto kernel = shader->FindKernel("M4UnifiedAirPrefix");
        if (!shader->IsKernelValid(kernel) ||
            shader->GetKernelVariantState(kernel, shader->ActiveVariant(kernel)) != EShaderVariantState::kReady ||
            !_compose->IsReadyForDraw(5) || !_compose->IsReadyForDraw(6))
            return false;
        auto make = [](u16 w, u16 h, u16 d, const char *name)
        {
            TextureDesc desc{};
            desc._width = w; desc._height = h; desc._depth = d;
            desc._format = EALGFormat::kALGFormatR32G32B32A32_FLOAT;
            desc._is_random_access = true; desc._mip_num = 0;
            auto tex = Texture3D::Create(desc);
            if (tex) { tex->Name(name); tex->Apply(); }
            return tex;
        };
        // Resolution is fixed for each process so the per-view lifetime remains unchanged.
        static const bool high_resolution = []
        {
            const char *raw = std::getenv("AILU_M4_TEST_PREFIX_RESOLUTION");
            return raw && std::string_view(raw) == "192x108";
        }();
        const u16 width = high_resolution ? 192u : 96u;
        const u16 height = high_resolution ? 108u : 54u;
        if (!_l) _l = make(width,height,64,"AtmosphereL");
        if (!_t) _t = make(width,height,64,"AtmosphereT");
        if (!_empty_fog) _empty_fog = make(1,1,1,"AtmosphereUnusedFog");
        return _l && _t && _empty_fog && _l->IsReady() && _t->IsReady() && _empty_fog->IsReady();
    }

    bool AtmosphereTransport::SupportsView(const ResolvedRenderViewConfig &view) const
    {
        return view._purpose == ERenderPurpose::kCamera && view._is_perspective &&
               view._path == ERenderPath::kDeferred && view._render_sky;
    }

    void AtmosphereTransport::AddRenderPasses(Renderer &renderer, const RenderPassContext &data,
                                               const ResolvedRenderViewConfig &)
    {
        const auto *env = data._scene_data._environment;
        if (!env || !env->_clouds._m4_airlight || env->_is_texture_source ||
            !env->_render_sky || env->_background_latlong || data._view._request._override_background ||
            !data._view._p_per_camera_cbuf || !env->_transmittance_lut || !env->_mult_scatter_lut ||
            !env->_transmittance_lut->IsReady() || !env->_mult_scatter_lut->IsReady()) return;
        const auto frame = data._frame._frame_index;
        std::erase_if(_views, [frame](const auto &v){ return frame > v.second._frame && frame-v.second._frame>120u; });
        auto &entry = _views[data._view._view_id];
        entry._frame = frame;
        if (!entry._pass) entry._pass = MakeScope<AtmosphereTransportPass>();
        if (!entry._pass->Prepare()) return;
        auto *cb = ConstantBuffer::As<CBufferPerCameraData>(data._view._p_per_camera_cbuf);
        cb->_atmosphere_transport_enabled = 1.0f;
        renderer.EnqueuePass(entry._pass.get());
    }

    void AtmosphereTransportPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data)
    {
        auto &r = data._rg_handles;
        const auto sun = r._environment_transmittance_lut, ms = r._environment_mult_scatter_lut;
        const auto fog = r._local_fog_source, depth = r._depth_tex, background = r._color_target;
        const auto cloud = r._cloud_layer_color, cloud_distance = r._cloud_layer_distance;
        const auto *cloud_ready = r._cloud_layer_ready;
        const auto *env = data._scene_data._environment;
        const auto medium = ResolveAtmosphereMedium(env->_clouds,true);
        const auto atlas = env->_clouds._m4_air_shadow ? r._fog_cloud_solar_atlas : FogCloudSolarAtlas{};
        const auto kernel = _compute.Get()->FindKernel("M4UnifiedAirPrefix");
        const auto transport_field=M4CloudTransportTrialMode() && atlas._texture.IsValid()
            ? graph.GetTexture("M4CloudTransportField") : RDG::RGHandle{};
        const int cloud_mode=M4CloudTransportTrialMode();
        const auto approx_layout=ResolveM4ApproxLayout(env->_clouds);
        RDG::RGHandle ground_visibility{};
        const auto ground_kernel = _compute.Get()->FindKernel("M4GroundIndirectBake");
        // Default M4 shadows direct atmospheric sunlight only. Ground-MS occlusion remains an explicit legacy transport experiment.
        const bool legacy_indirect_trial = (cloud_mode==1 || cloud_mode==2) && transport_field.IsValid();
        if (legacy_indirect_trial && atlas._texture.IsValid() && atlas._receiver_top > 0.0f && ground_kernel != kInvalidComputeShaderKernelId)
        {
            // 64² x three 12-direction hemispheres, amortized over all air steps.
            // Four receiver heights packed into RGBA; no per-view persistent state.
            TextureDesc ground_desc(64u, 64u, ERenderTargetFormat::kRGBAHalf);
            ground_desc._is_random_access = true;
            ground_desc._mip_num = 1u;
            ground_desc._load = ELoadStoreAction::kNotCare;
            const auto ground = graph.CreateResource(ground_desc, "M4GroundIndirectVisibility");
            if (ground.IsValid())
            {
                auto version = std::make_shared<RDG::RGHandle>();
                graph.AddPass("AtmosphereTransport_GroundVisibility", RDG::PassDesc{RDG::EPassType::kCompute},
                    [atlas,ground,version](RDG::RenderGraphBuilder &b)
                    {
                        b.Read(atlas._texture);
                        *version=b.Write(ground,EResourceUsage::kWriteUAV);
                    }, [this,atlas,medium,ground_kernel,version](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
                    {
                        const auto cs=_compute.Get();
                        auto *solar=g.Resolve<Texture>(atlas._texture);
                        auto *target=g.Resolve<Texture>(*version);
                        const bool ready=solar && solar->IsReady();
                        cs->SetVector("_M4AtmosphereMie",medium._mie);
                        cs->SetVector("_AtmosphereDensity",medium._density);
                        cs->SetVector("_AtmosphereOzone",medium._ozone);
                        cs->SetVector("_M4SolarU",atlas._world_to_u);
                        cs->SetVector("_M4SolarV",atlas._world_to_v);
                        cs->SetVector("_M4SolarBounds",Vector4f(ready?1.0f:0.0f,atlas._receiver_top,0,0));
                        cs->SetTexture(ground_kernel,"_M4SolarAtlas",ready?solar:Texture::s_p_default_white);
                        cs->SetTexture(ground_kernel,"_M4GroundVisibilityOutput",target);
                        const auto [x,y,z]=cs->CalculateDispatchNum(ground_kernel,target->Width(),target->Height(),1u);
                        cmd->Dispatch(cs.get(),ground_kernel,x,y,z);
                    });
                ground_visibility=*version;
            }
        }
        TextureDesc sky_delta_desc(_l->Width(),_l->Height(),ERenderTargetFormat::kRGBAFloat);
        sky_delta_desc._is_random_access=true; sky_delta_desc._mip_num=1u;
        sky_delta_desc._load=ELoadStoreAction::kNotCare;
        const auto sky_delta_l=graph.CreateResource(sky_delta_desc,"AtmosphereSkyDeltaL");
        const auto sky_delta_t=graph.CreateResource(sky_delta_desc,"AtmosphereSkyDeltaT");
        auto delta_l=std::make_shared<RDG::RGHandle>(),delta_t=std::make_shared<RDG::RGHandle>();
        _written = false;
        graph.AddPass("AtmosphereTransport_Integrate", RDG::PassDesc{RDG::EPassType::kCompute},
            [&](RDG::RenderGraphBuilder &b)
            {
                b.Read(sun); b.Read(ms);
                if (fog.IsValid()) b.Read(fog);
                if (atlas._texture.IsValid()) b.Read(atlas._texture);
                if (ground_visibility.IsValid()) b.Read(ground_visibility);
                if (transport_field.IsValid()) b.Read(transport_field);
                r._atmosphere_l = b.Write(b.Import(_l.get()), EResourceUsage::kWriteUAV);
                r._atmosphere_t = b.Write(b.Import(_t.get()), EResourceUsage::kWriteUAV);
                *delta_l=b.Write(sky_delta_l,EResourceUsage::kWriteUAV);
                *delta_t=b.Write(sky_delta_t,EResourceUsage::kWriteUAV);
            }, [this,sun,ms,fog,atlas,medium,kernel,ground_visibility,transport_field,cloud_mode,approx_layout,delta_l,delta_t](RDG::RenderGraph &g, CommandBuffer *cmd,const RenderPassContext &)
            {
                const auto cs = _compute.Get();
                auto *solar = atlas._texture.IsValid() ? g.Resolve<Texture>(atlas._texture) : nullptr;
                auto *local = fog.IsValid() ? g.Resolve<Texture>(fog) : nullptr;
                const bool valid_atlas = solar && solar->IsReady();
                auto *ground = ground_visibility.IsValid() ? g.Resolve<Texture>(ground_visibility) : nullptr;
                const bool valid_ground=valid_atlas && ground && ground->IsReady();
                cs->SetVector("_M4AtmosphereMie",medium._mie);
                cs->SetVector("_AtmosphereDensity",medium._density);
                cs->SetVector("_AtmosphereOzone",medium._ozone);
                cs->SetVector("_M4SolarU",atlas._world_to_u);
                cs->SetVector("_M4SolarV",atlas._world_to_v);
                cs->SetVector("_M4SolarBounds",Vector4f(valid_atlas?1.0f:0.0f,atlas._receiver_top,valid_ground?1.0f:0.0f,0));
                cs->SetFloat("_CloudAerialHasFog",local?1.0f:0.0f);
                cs->SetTexture(kernel,"_TexTransmittanceLUT",g.Resolve<Texture>(sun));
                cs->SetTexture(kernel,"_TexMultScatterLUT",g.Resolve<Texture>(ms));
                cs->SetTexture(kernel,"_M4SolarAtlas",valid_atlas?solar:Texture::s_p_default_white);
                cs->SetTexture(kernel,"_M4GroundVisibility",valid_ground?ground:Texture::s_p_default_white);
                auto *transport=transport_field.IsValid()?g.Resolve<Texture>(transport_field):nullptr;
                const bool valid_transport=valid_atlas && transport && transport->IsReady();
                cs->SetFloat("_M4TransportMode",valid_transport?static_cast<f32>(cloud_mode):0.0f);
                if(valid_transport&&cloud_mode==3){ cs->SetVector("_CloudSolarFootprint",approx_layout.footprint); cs->SetFloat("_height",approx_layout.base); cs->SetFloat("_thickness",approx_layout.thickness); }
                cs->SetTexture(kernel,"_M4CloudTransportField",valid_transport?transport:_empty_fog.get());
                cs->SetTexture(kernel,"_M4LocalFog",local?local:_empty_fog.get());
                cs->SetTexture(kernel,"_CloudAerialLOut",_l.get());
                cs->SetTexture(kernel,"_CloudAerialTOut",_t.get());
                cs->SetTexture(kernel,"_M4SkyDeltaLOut",g.Resolve<Texture>(*delta_l));
                cs->SetTexture(kernel,"_M4SkyDeltaTOut",g.Resolve<Texture>(*delta_t));
                const auto [x,y,z] = cs->CalculateDispatchNum(kernel,_l->Width(),_l->Height(),1);
                cmd->Dispatch(cs.get(),kernel,x,y,z);
                _written = true;
            });
        const auto l = r._atmosphere_l, t = r._atmosphere_t;
        TextureDesc desc = data._view._camera_data._camera_color_target_desc;
        desc._width = static_cast<u16>(data._view._width); desc._height = static_cast<u16>(data._view._height);
        const auto target = graph.CreateResource(desc,"AtmosphereHDR");
        auto out = std::make_shared<RDG::RGHandle>();
        graph.AddPass("AtmosphereTransport_Compose",{},[&,out](RDG::RenderGraphBuilder &b)
        {
            b.Read(background); b.Read(depth); b.Read(l); b.Read(t); b.Read(sun); b.Read(ms);
            b.Read(*delta_l); b.Read(*delta_t);
            if (cloud.IsValid()) b.Read(cloud);
            if (cloud_distance.IsValid()) b.Read(cloud_distance);
            if (r._pre_exposure_ev.IsValid()) b.Read(r._pre_exposure_ev);
            *out=b.Write(target,EResourceUsage::kWriteRTV);
        },[this,background,depth,l,t,cloud,cloud_distance,cloud_ready,out,delta_l,delta_t,sun,ms](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &context)
        {
            _compose->SetTexture("_TexTransmittanceLUT",g.Resolve<Texture>(sun));
            _compose->SetTexture("_TexMultScatterLUT",g.Resolve<Texture>(ms));
            _compose->SetTexture("_M4SurfaceBackground",g.Resolve<Texture>(background));
            _compose->SetTexture("_M4SurfaceDepth",g.Resolve<Texture>(depth));
            _compose->SetTexture("_AtmosphereL",g.Resolve<Texture>(l));
            _compose->SetTexture("_AtmosphereT",g.Resolve<Texture>(t));
            _compose->SetTexture("_M4SkyDeltaL",g.Resolve<Texture>(*delta_l));
            _compose->SetTexture("_M4SkyDeltaT",g.Resolve<Texture>(*delta_t));
            _compose->SetTexture("_CloudTex",cloud.IsValid()?g.Resolve<Texture>(cloud):Texture::s_p_default_white);
            _compose->SetTexture("_CloudOpacityRayDistance",cloud_distance.IsValid()?g.Resolve<Texture>(cloud_distance):Texture::s_p_default_white);
            _compose->SetFloat("_M4CloudReady",cloud_ready&&*cloud_ready?1.0f:0.0f);
            _compose->SetFloat("_M4UnifiedReady",_written?1.0f:0.0f);
            _compose->SetVector("_M4SkyColor",context._scene_data._environment->_sky_color);
            _compose->SetVector("_M4GroundColor",context._scene_data._environment->_ground_color);
            cmd->SetRenderTarget(*out);
            cmd->DrawFullScreenQuad(_compose.get(),5);
            // Global bindings are consumed by downstream transparent draws, declared as graph reads.
            cmd->SetGlobalTexture("_AtmosphereL",g.Resolve<Texture>(l));
            cmd->SetGlobalTexture("_AtmosphereT",g.Resolve<Texture>(t));
        });
        auto published=std::make_shared<RDG::RGHandle>();
        graph.AddPass("AtmosphereTransport_Publish",{},[&,published,out](RDG::RenderGraphBuilder &b)
        {
            b.Read(*out); *published=b.WriteAfter(background,EResourceUsage::kWriteRTV);
        },[this,out,published](RDG::RenderGraph &g,CommandBuffer *cmd,const RenderPassContext &)
        {
            _compose->SetTexture("_M4UnifiedResult",g.Resolve<Texture>(*out));
            cmd->SetRenderTarget(*published);
            cmd->DrawFullScreenQuad(_compose.get(),6);
        });
        r._color_target=*published;
    }

#pragma region VolumetricClouds
    VolumetricClouds::VolumetricClouds(bool environment_only)
        : RenderFeature(environment_only ? "EnvironmentClouds" : "VolumetricClouds"), _environment_only(environment_only)
    {
    }

    Ailu::Render::VolumetricClouds::~VolumetricClouds()
    {
    }

    void VolumetricCloudsPass::UseCongestusReferenceWeatherMap()
    {
        _weather_map = AssetSystem::Get().LoadSnapshot<Texture2D>(
            EnginePath::kEngineTexturePath + "cloud_congestus_reference_weather.alasset");
    }

    void VolumetricClouds::EnableCloudFogTrial(u8 preset)
    {
        _trial_weather = preset;
        if (_trial_weather == 4u && _shared_resources != nullptr)
            _shared_resources->UseCongestusReferenceWeatherMap();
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
        const auto *environment = rendering_data._scene_data._environment;
        const auto *clouds = _trial_weather == 0u && environment != nullptr ? &environment->_clouds : nullptr;
        u32 region_count = clouds != nullptr ? std::min(clouds->_region_count, ECS::EnvironmentCloudSettings::kMaxRegions) : 0u;
        f32 hero_voxel_m = 1.0f, hero_base_m = 0.0f;
        const bool hero = clouds && ResolveHeroCloud(environment, hero_voxel_m, hero_base_m);
        if (hero && (!environment->_cloud_coverage || !environment->_cloud_coverage->IsReady() ||
            (clouds->_cloud_coverage_wind_advection && (!environment->_cloud_coverage_paint || !environment->_cloud_coverage_paint->IsReady()))))
            region_count = 0u;
        const bool has_cloud_source = hero || _trial_weather != 0u || (region_count > 0u && environment->_cloud_coverage);
        if (_shared_resources && (!has_cloud_source || !clouds || !clouds->_cloud_high_order_transport))
        {
            auto &ho=*_shared_resources->_high_order;
            if(ho.scene==rendering_data._scene_data._scene){ho.active.reset();ho.pending.reset();ho.shader_ref.Reset();ho.scene=nullptr;}
        }
        if (!has_cloud_source)
            return;
        if (_shared_resources == nullptr)
        {
            _shared_resources = MakeScope<VolumetricCloudsPass>();
            if (_trial_weather == 4u)
                _shared_resources->UseCongestusReferenceWeatherMap();
        }
        const bool authored = region_count > 0u;
        if (!_shared_resources->EnsureNoiseReady(authored))
            return;
        const u64 frame_index = rendering_data._frame._frame_index;
        std::erase_if(_view_passes, [frame_index](const auto &entry)
        {
            return frame_index > entry.second._last_used_frame && frame_index - entry.second._last_used_frame > 120u;
        });
        auto &entry = _view_passes[rendering_data._view._view_id];
        entry._last_used_frame = frame_index;
        if (entry._pass == nullptr)
            entry._pass = MakeScope<VolumetricCloudsPass>(_shared_resources.get());
        auto &pass = *entry._pass;
        pass._shape_noise = authored ? _shared_resources->_authored_shape_noise : _shared_resources->_shape_noise;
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
        pass._params._params.x = static_cast<f32>(_trial_weather);
        pass._params._params.y = _trial_weather == 0u ? 0.0f : 0.5f;
        pass._params._params.w = _type_offset;
        pass._params._params.z = _speed;
        pass._params._scattering = _scattering.xyz;
        pass._params._threshold = _threshold;
        // The Environment option selects only native original-phase V2, never the obsolete geometry-MV path.
        pass._params._is_tile_render = clouds && clouds->_cloud_tile_reprojection;
        pass._params._is_high_quailty = _is_high_quality || (clouds && clouds->_cloud_high_quality);
        pass._params._economy_quality = (region_count > 0u || hero) && clouds && !clouds->_cloud_high_quality;
        pass._params._height = _height;
        pass._params._thickness = _thickness;
        pass._params._region_count = region_count;
        pass._params._cloud_wind_advection = rendering_data._scene_data._wind_field._cloud_advection;
        pass._params._hero_cloud_density = hero ? environment->_hero_cloud_density : nullptr;
        pass._params._hero_cloud_world_to_uvw = hero ? environment->_hero_cloud_world_to_uvw : std::array<Vector4f, 3>{};
        pass._params._hero_cloud_strength = hero ? std::clamp(environment->_hero_cloud_strength, 0.0f, 16.0f) : 0.0f;
        pass._params._hero_cloud_voxel_m = hero_voxel_m;
        pass._params._hero_cloud_base_m = hero_base_m;
        if (hero)
            pass._params._params.y = 0.70f;
        const f32 underside_fill = clouds ? clouds->_cloud_underside_fill : 0.0f;
        pass._params._cloud_underside_fill = std::isfinite(underside_fill)
            ? std::clamp(underside_fill, 0.0f, 1.0f) : 0.0f;
        pass._params._unified_cloud_sun_scattering = clouds &&
            clouds->_unified_cloud_sun_scattering && !environment->_is_texture_source;
        pass._params._low_sun_cloud_self_shadow = !hero && region_count == 1u && clouds &&
            clouds->_low_sun_cloud_self_shadow;
        pass._params._coverage = region_count > 0u ? environment->_cloud_coverage : nullptr;
        pass._params._coverage_paint = region_count > 0u ? environment->_cloud_coverage_paint : nullptr;
        pass._params._structure = region_count > 0u ? environment->_cloud_structure : nullptr;
        pass._params._structure_mask = region_count > 0u ? environment->_cloud_structure_mask : 0u;
        pass._params._structure_slices = region_count > 0u ? environment->_cloud_structure_slices : 1u;
        pass._params._coverage_advected = region_count > 0u && clouds &&
            clouds->_cloud_coverage_wind_advection;
        pass._params._coverage_world = region_count > 0u ? environment->_cloud_coverage_world : Vector4f::kZero;
        if (region_count > 0u)
        {
            const auto bounded = [](f32 value, f32 fallback, f32 lo, f32 hi) -> f32
            {
                return std::isfinite(value) ? std::clamp(value, lo, hi) : fallback;
            };
            f32 min_base = 12000.0f;
            f32 max_top = 0.0f;
            for (u32 i = 0u; i < region_count; ++i)
            {
                const auto &region = clouds->Region(i);
                const f32 base = bounded(region._base, 1600.0f, 100.0f, 12000.0f);
                const f32 thickness = bounded(region._thickness, 1800.0f, 100.0f, 8000.0f);
                pass._params._region_bounds[i] = Vector4f(
                    bounded(region._center_xz.x, 0.0f, -100000.0f, 100000.0f),
                    bounded(region._center_xz.y, 0.0f, -100000.0f, 100000.0f),
                    bounded(region._half_extent_xz.x, 3500.0f, 200.0f, 25000.0f),
                    bounded(region._half_extent_xz.y, 3500.0f, 200.0f, 25000.0f));
                pass._params._region_shape[i] = Vector4f(base, thickness, bounded(region._coverage, 0.65f, 0.0f, 1.0f),
                                                        bounded(region._type, 0.5f, 0.0f, 1.0f));
                pass._params._region_densities[i] = bounded(region._density, 0.025f, 0.0f, 1.0f);
                min_base = std::min(min_base, base);
                max_top = std::max(max_top, base + thickness);
            }
            pass._params._height = min_base;
            pass._params._thickness = max_top - min_base;
            pass._params._params.y = 0.70f;
        }
        if (_trial_weather != 0u)
        {
            pass._params._params.z = 0.0f;
            const bool reference_congestus = _trial_weather == 4u;
            pass._params._height = reference_congestus ? 1500.0f : 2300.0f;
            pass._params._thickness = reference_congestus ? 6500.0f : 1300.0f;
            if (reference_congestus)
            {
                pass._params._params.y = 0.75f;
                pass._params._params.w = 0.0f;
                pass._params._threshold = 0.0f;
            }
            pass._params._density_multply = 0.12f;
        }
        if(environment && environment->_clouds._cloud_aware_diffuse_sh)
            renderer.EnqueuePass(&pass._angular_probe_pass);
        renderer.EnqueuePass(&pass._solar_atlas_pass);
        renderer.EnqueuePass(&pass);
    }
#pragma endregion
}// namespace Ailu
