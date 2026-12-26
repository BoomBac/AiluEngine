#include "Framework/Common/Log.h"
#include <algorithm>
#include "Render/RenderFrameContext.h"
#include "pch.h"
#include "Render/RenderingStates.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/RenderDefaults.h"
#include "Render/Renderer.h"
#include "Render/Environment.h"
#include "Render/Features/CommonPasses.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Render/Foliage/FoliageRenderer.h"
#include "Scene/Scene.h"
#include "SceneRenderPreparation.h"
#include "RenderGraph/RenderGraphTextureDebugger.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Material.h"
#include "Render/Shader.h"
#include "Framework/Common/Application.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/Features/PostprocessStack.h"
#include <stdexcept>
#include "Render/Features/SSAO.h"
#include "Render/Features/TemporalAA.h"
#include "Render/Features/RayTraceGI.h"
#include "Render/Features/RTXDI.h"
#include "Render/Features/VolumetricFog.h"
#include "Render/Features/VolumetricClouds.h"
#include "Render/Features/AtmosphereTransport.h"
#include <cstdlib>
#include <string_view>
#include "Render/Features/DDGI.h"
#include "Scene/Components/GIComponents.h"
#include "Render/Features/Surfel/SurfelGI.h"
#include "Render/2D/SpriteRenderFeature.h"
#include "Render/Vfx/VfxRenderFeature.h"
#include "Render/Water/WaterRenderFeature.h"
#include "Render/Features/StreamlineSrPass.h"
#include "Render/Features/SSR.h"
#include "Render/RenderPipeline.h"
#include "Render/RenderingData.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Animation/AnimationSystem.h"
#include "Framework/Common/JobSystem.h"

#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ShaderInterop.h"

#include <chrono>
#include <cmath>



namespace Ailu::Render
{
    namespace
    {
        void CullViewPrimitives(const SceneRenderData &scene_data, const ViewCullInput &input, CullResult &output,
                                bool sort_by_distance)
        {
            output.clear();
            if (scene_data._primitives == nullptr)
                return;
            const auto &vf = input._frustum;
            for (const ScenePrimitive &primitive : *scene_data._primitives)
            {
                if ((primitive._layer_mask & input._layer_mask) == 0u ||
                    (!input._is_custom_vp && !ViewFrustum::Conatin(vf, primitive._world_bounds)) ||
                    primitive._material == nullptr)
                    continue;
                const u32 queue_id = primitive._material->RenderQueue();
                output[queue_id].emplace_back(RenderableObjectData{
                    primitive._primitive_index, Distance(primitive._world_bounds.Center(), input._camera_position),
                    primitive._submesh_index, primitive._mesh, primitive._material, primitive._vertex_buffer,
                    primitive._index_buffer, primitive._geometry_id, primitive._flags, primitive._entity_id});
            }
            if (!sort_by_distance)
                return;
            for (auto &it : output)
            {
                auto &objs = it.second;
                const bool is_transparent = it.first >= Shader::kRenderQueueTransparent;
                std::sort(objs.begin(), objs.end(),
                          [is_transparent](const RenderableObjectData &a, const RenderableObjectData &b)
                          {
                              return is_transparent ? a._distance_to_cam > b._distance_to_cam
                                                    : a._distance_to_cam < b._distance_to_cam;
                          });
            }
        }
    }

    using SceneManagement::SceneMgr;
    Renderer::Renderer() : _cur_fs(nullptr), _texture_debugger(MakeScope<RenderGraphTextureDebugger>()),
                           _environment_system(MakeScope<EnvironmentSystem>())
    {
        auto feature_begin = std::chrono::steady_clock::now();
        auto log_feature = [&](const char *name)
        {
            const auto now = std::chrono::steady_clock::now();
            LOG_INFO("[StartupTiming] Renderer feature={} ms={}", name,
                     std::chrono::duration<double, std::milli>(now - feature_begin).count());
            feature_begin = now;
        };
        _p_context = g_pGfxContext;
        Profiler::Initialize();
        // RenderDefaults has published its initial shader variants and joined its
        // asset-load jobs. Drain at this Main-thread startup boundary before
        // renderer features enqueue another batch (the queue remains bounded).
        // Use the same submission-pause contract as the regular frame boundary.
        _p_context->ProcessPendingShaderUpdates();
        _rd_graph = nullptr;
        _rd_graph = AL_NEW(RDG::RenderGraph);
        _shadowcast_pass = MakeScope<ShadowCastPass>(&_shadow_system);
        log_feature("ShadowCastPass");
        _gbuffer_pass = MakeScope<DeferredGeometryPass>();
        log_feature("DeferredGeometryPass");
        _coptdepth_pass = MakeScope<CopyDepthPass>();
        log_feature("CopyDepthPass");
        _lighting_pass = MakeScope<DeferredLightingPass>();
        log_feature("DeferredLightingPass");
        _sky_pass = MakeScope<SkyPass>();
        log_feature("SkyPass");
        _motion_vector_pass = MakeScope<MotionVectorPass>();
        log_feature("MotionVectorPass");
        _forward_pass = MakeScope<ForwardPass>();
        log_feature("ForwardPass");
        _copycolor_pass = MakeScope<CopyColorPass>();
        log_feature("CopyColorPass");
        _postprocess_stack = MakeScope<PostprocessStack>();
        log_feature("PostprocessStack");
        _gizmo_pass = MakeScope<GizmoPass>();
        log_feature("GizmoPass");
        _wireframe_pass = MakeScope<WireFramePass>();
        log_feature("WireFramePass");
        _hzb_pass = MakeScope<HZBPass>();
        log_feature("HZBPass");
        _depth_only_pass = MakeScope<DepthOnlyPass>();
        log_feature("DepthOnlyPass");
        const auto register_builtin = [&](auto *feature, bool default_active = true)
        {
            std::unique_ptr<RenderFeature, RenderFeatureDeleter> owner(feature);
            if (!AddFeature(feature))
                throw std::runtime_error("Failed to register built-in render feature");
            _features.back()._owner = std::move(owner);
            _features.back()._default_active = default_active;
            log_feature(feature->Name().c_str());
            return feature;
        };
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, TemporalAA));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SSAO));
        _raytrace_gi = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, RayTraceGI));
        _rtxdi = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, RTXDI), false);
        auto *fog = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, VolumetricFog));
        // Explicit test profile; keep the default short-range fog unchanged.
        if (const char *setting = std::getenv("AILU_CLOUD_AIRLIGHT_TRIAL"))
        {
            const std::string_view mode(setting);
            const bool reference = mode == "reference" || mode == "reference_unshadowed";
            if (reference || mode == "on" || mode == "unshadowed")
            {
                fog->_fog_distance = reference ? 1200.0f : 7000.0f;
                fog->_fog_height = reference ? 0.0f : 150.0f;
                fog->_height_falloff = reference ? 0.0015f : 0.0017f;
                fog->_fog_density = reference ? 0.035f : 0.008f;
                fog->_g = reference ? .55f : .6f;
                fog->_intensity = reference ? 1.0f : 1.65f;
                fog->_ambient_intensity = reference ? 1.0f : .55f;
                fog->_temporal_reprojection = false;
                fog->_jitter_enabled = false;
            }
        }
        // Cloud textures and shaders are acquired lazily when a view actually needs them.
        auto *clouds = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, VolumetricClouds, true));
        if (const char *setting = std::getenv("AILU_CLOUD_FOG_TRIAL"))
        {
            const std::string_view weather(setting);
            const u8 preset = weather == "fair" ? 1u : weather == "broken" ? 2u : weather == "overcast" ? 3u :
                              weather == "congestus_reference" ? 4u : 0u;
            if (preset != 0u)
                clouds->EnableCloudFogTrial(preset);
        }
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, AtmosphereTransport));
        _ddgi = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, DDGIFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SurfelGIFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SpriteRenderFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, VfxRenderFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, WaterRenderFeature));
        _terrain_renderer = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, TerrainRenderer));
        _foliage_renderer = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, FoliageRenderer));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, StreamlineSrFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SSR), false);
    }

    void Renderer::RenderFeatureDeleter::operator()(RenderFeature *feature) const
    {
        AL_DELETE(feature);
    }

    Renderer::~Renderer()
    {
        _features.clear();
        AL_DELETE(_rd_graph);
        Profiler::Shutdown();
    }

    void Renderer::SetupFrameResource(FrameResource *prev_fr, const RenderFrameContext &frame)
    {
        _prev_fs = prev_fr;
        _frame_context = frame;
        _cur_fs = frame._frame_resource;
        _view_data.clear();
        _view_data.reserve(128u);
        const u64 frame_index = _frame_context._frame_index;
        for (auto it = _scene_preparations.begin(); it != _scene_preparations.end();)
        {
            if (frame_index > it->second._last_used_frame && frame_index - it->second._last_used_frame > 120u)
                it = _scene_preparations.erase(it);
            else
                ++it;
        }
        for (auto it = _view_sizes.begin(); it != _view_sizes.end();)
        {
            if (frame_index > it->second._last_used_frame && frame_index - it->second._last_used_frame > 120u)
            {
                _presentation_texture_cache.erase(it->first);
                _hzb_history.erase(it->first);
                it = _view_sizes.erase(it);
            }
            else
                ++it;
        }
        for (auto it = _hzb_history.begin(); it != _hzb_history.end();)
        {
            if (frame_index > it->second._last_frame && frame_index - it->second._last_frame > 120u)
                it = _hzb_history.erase(it);
            else
                ++it;
        }
        _cur_fs->BeginFrame(frame_index);
        FrameResource::SetActive(_cur_fs);
    }

    void Renderer::EnqueuePass(RenderPass *pass)
    {
        _render_passes.emplace_back(pass);
    }

    Vector<RenderFeature *> Renderer::GetFeatures() const
    {
        Vector<RenderFeature *> features;
        features.reserve(_features.size());
        for (const auto &entry: _features)
            features.emplace_back(entry._feature);
        return features;
    }

    RenderFeature *Renderer::FindFeature(const String &id) const
    {
        const auto entry = std::find_if(_features.begin(), _features.end(), [&id](const auto &item) { return item._id == id; });
        return entry != _features.end() ? entry->_feature : nullptr;
    }

    bool Renderer::AddFeature(RenderFeature *feature)
    {
        if (feature == nullptr || feature->Name().empty() || FindFeature(feature->Name()) != nullptr ||
            std::any_of(_features.begin(), _features.end(), [feature](const auto &entry) { return entry._feature == feature; }))
            return false;
        _features.emplace_back(RenderFeatureEntry{feature->Name(), feature, {}});
        return true;
    }

    bool Renderer::RemoveFeature(RenderFeature *feature)
    {
        const auto entry = std::find_if(_features.begin(), _features.end(), [feature](const auto &item)
        {
            return item._feature == feature && !item._owner;
        });
        if (entry == _features.end())
            return false;
        _features.erase(entry);
        return true;
    }

    bool Renderer::IsFeatureRequested(const RenderFeature &feature) const
    {
        const auto entry = std::find_if(_features.begin(), _features.end(), [&feature](const auto &item)
        {
            return item._feature == &feature;
        });
        if (entry == _features.end())
            return false;
        const bool default_active = entry->_feature == _raytrace_gi ? _is_use_raytracing.load() : entry->_default_active;
        return feature.IsActive(default_active);
    }

    bool Renderer::IsFeatureScheduled(const RenderFeature &feature) const
    {
        const auto entry = std::find_if(_features.begin(), _features.end(), [&feature](const auto &item)
        {
            return item._feature == &feature;
        });
        if (entry == _features.end())
            return false;
        const bool default_active = entry->_feature == _raytrace_gi ? _is_use_raytracing.load() : entry->_default_active;
        return feature.IsActive(default_active) && feature.SupportsView(_last_resolved_view_config);
    }

    Vector<TerrainRenderStatus> Renderer::GetTerrainRuntimeStatuses() const
    {
        return _terrain_renderer ? _terrain_renderer->Statuses() : Vector<TerrainRenderStatus>{};
    }

    void Renderer::BeginScene(const Camera &cam, const Scene &s, RenderPassContext &rendering_data)
    {
        const Vector2D<u32> render_size = cam.RenderSize();
        u32 pixel_width = render_size.x, pixel_height = render_size.y;
        PrepareViewTargets(cam, pixel_width, pixel_height, rendering_data);
        PrepareViewSettings(cam, s, rendering_data);
        const auto &view = PrepareViews(s, cam, rendering_data);
        PrepareCamera(cam, rendering_data, view);
        const auto previous_size = _view_sizes.find(rendering_data._view._view_id);
        rendering_data._view._is_res_changed = previous_size == _view_sizes.end() ||
            previous_size->second._size.x != pixel_width || previous_size->second._size.y != pixel_height;
        const u64 frame_index = _frame_context._frame_index;
        _view_sizes[rendering_data._view._view_id] = ViewSizeState{Vector2D<u32>{pixel_width, pixel_height}, frame_index};
        while (_view_sizes.size() > kMaxCachedViewSizes)
        {
            const auto oldest = std::min_element(_view_sizes.begin(), _view_sizes.end(), [](const auto &lhs, const auto &rhs)
            {
                return lhs.second._last_used_frame < rhs.second._last_used_frame;
            });
            if (oldest->second._last_used_frame == frame_index)
                break;
            _presentation_texture_cache.erase(oldest->first);
            _view_sizes.erase(oldest);
        }
        rendering_data._view._width = pixel_width;
        rendering_data._view._height = pixel_height;
        rendering_data._view._viewport = Rect{0, 0, (uint16_t) pixel_width, (uint16_t) pixel_height};
        rendering_data._view._scissor_rect = rendering_data._view._viewport;
        CollectViewPasses(cam, rendering_data);
        BindViewGlobals(cam, s, rendering_data);
        {
            PROFILE_BLOCK_CPU("WaitForSys")
            for (auto &sys: s.GetRegister().SystemView())
            {
                if (sys)
                    sys->WaitFor();
            }
        }
        RecordViewGraph(s, rendering_data);
    }

    void Renderer::PrepareViewTargets(const Camera &cam, u32 pixel_width, u32 pixel_height, RenderPassContext &rendering_data)
    {
        rendering_data._view._width = pixel_width;
        rendering_data._view._height = pixel_height;
        const Vector2D<u32> output_size = cam.OutputSize();
        auto &presentation_texture = _presentation_texture_cache[rendering_data._view._view_id];
        if (presentation_texture == nullptr || presentation_texture->Width() != output_size.x || presentation_texture->Height() != output_size.y)
            presentation_texture = RenderTexture::Create(output_size.x, output_size.y, "RendererPresentation", ERenderTargetFormat::kDefaultHDR);
        rendering_data._view._output_texture = presentation_texture;
        _presentation_texture = presentation_texture;
            rendering_data._rg_handles._gbuffers[0] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kRGHalf),RenderResourceName::kGBuffer0);
            rendering_data._rg_handles._gbuffers[1] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefault), RenderResourceName::kGBuffer1);
            rendering_data._rg_handles._gbuffers[2] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefault), RenderResourceName::kGBuffer2);
            rendering_data._rg_handles._gbuffers[3] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kRGBAHalf), RenderResourceName::kGBuffer3);
            auto cam_color_desc = rendering_data._view._camera_data._camera_color_target_desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefaultHDR);
            rendering_data._rg_handles._color_target = _rd_graph->CreateResource(cam_color_desc, RenderResourceName::kCameraColorA);
            auto cam_depth_desc = rendering_data._view._camera_data._camera_depth_target_desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDepth);
            cam_depth_desc._load = ELoadStoreAction::kNotCare;
            rendering_data._rg_handles._depth_target = _rd_graph->CreateResource(cam_depth_desc, RenderResourceName::kCameraDepth);
            TextureDesc desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefaultHDR);
            desc._load = ELoadStoreAction::kNotCare;
            rendering_data._rg_handles._color_tex = _rd_graph->CreateResource(desc, RenderResourceName::kCameraColorTex);
            desc._format = ConvertRenderTextureFormatToPixelFormat(ERenderTargetFormat::kRFloat);
            rendering_data._rg_handles._depth_tex = _rd_graph->CreateResource(desc, RenderResourceName::kCameraDepthTex);

            rendering_data._rg_handles._raster_area_lights =
                _rd_graph->Import(rendering_data._view._raster_area_light_buffer);
            if (rendering_data._view._shadow_set != nullptr)
            {
                const auto &shadows = *rendering_data._view._shadow_set;
                // Keep every concrete atlas version alive until this slot's terminal fence.
                _cur_fs->RetainAssetSnapshot(shadows._directional_map);
                _cur_fs->RetainAssetSnapshot(shadows._additional_map);
                _cur_fs->RetainAssetSnapshot(shadows._point_map);
                rendering_data._rg_handles._main_light_shadow_map =
                    _rd_graph->Import(shadows._directional_map.get());
                rendering_data._rg_handles._addi_shadow_maps =
                    _rd_graph->Import(shadows._additional_map.get());
                rendering_data._rg_handles._point_light_shadow_maps =
                    _rd_graph->Import(shadows._point_map.get());
            }
            else
            {
                rendering_data._rg_handles._main_light_shadow_map = {};
                rendering_data._rg_handles._addi_shadow_maps = {};
                rendering_data._rg_handles._point_light_shadow_maps = {};
            }

            auto mv_desc = TextureDesc(rendering_data._view._width, rendering_data._view._height, ERenderTargetFormat::kRGHalf);
            mv_desc._format = EALGFormat::kALGFormatR16G16B16A16_FLOAT;
            rendering_data._rg_handles._motion_vector_tex = _rd_graph->CreateResource(mv_desc, RenderResourceName::kMotionVectorTex);
            auto hzb_desc = TextureDesc((rendering_data._view._width + 1) >> 1, (rendering_data._view._height + 1) >> 1, ERenderTargetFormat::kRGFloat);
            hzb_desc._is_random_access = true;
            hzb_desc._mip_num = Texture::MaxMipmapCount(hzb_desc._width, hzb_desc._height);
            // Keep one persistent HZB texture per view: FoliageGBuffer reads the previous frame's HZB
            // (before HZBPass overwrites it for the current frame) while SSR consumes the current frame result.
            {
                auto &history = _hzb_history[rendering_data._view._view_id];
                const u64 frame_index = _frame_context._frame_index;
                const bool reuse = history._has_rendered && history._texture != nullptr &&
                    history._width == hzb_desc._width && history._height == hzb_desc._height &&
                    history._last_frame + 1u == frame_index;
                if (!reuse)
                {
                    history._texture = nullptr;
                    auto texture = Texture2D::Create(hzb_desc);
                    if (texture != nullptr)
                    {
                        texture->Name(std::format("RendererHZBHistory_{}", rendering_data._view._view_id));
                        texture->ApplySync();
                        history._texture = std::move(texture);
                        history._width = hzb_desc._width;
                        history._height = hzb_desc._height;
                    }
                }
                rendering_data._view._hzb_history_valid = reuse && history._texture != nullptr &&
                    _is_hiz_active && rendering_data._view._request._purpose == ERenderPurpose::kCamera &&
                    !rendering_data._scene_data._is_debug_voxel;
                history._last_frame = frame_index;
                history._has_rendered = history._texture != nullptr;
                if (history._texture != nullptr)
                    rendering_data._rg_handles._hzb = _rd_graph->Import(history._texture.get());
                else
                    rendering_data._rg_handles._hzb = _rd_graph->CreateResource(hzb_desc, RenderResourceName::kHZB);
            }
            rendering_data._rg_handles._ao_tex = RDG::RGHandle{0u, 0u};
            rendering_data._rg_handles._ssr_tex = {};
            rendering_data._rg_handles._ssr_active = false;
            // 由 PostprocessStack 在注册阶段填充；未启用后处理时 FinalBlit 回退到 _color_target。
    }

    void Renderer::PrepareViewSettings(const Camera &cam, const Scene &s, RenderPassContext &rendering_data)
    {
        rendering_data._scene_data._scene = &s;
        rendering_data._view._postprocess_settings = ResolvePostprocessSettings(s);
        if (rendering_data._view._request._override_exposure)
            rendering_data._view._postprocess_settings._tone_mapping._exposure = std::exp2(rendering_data._view._request._exposure_ev);
        rendering_data._view._pre_exposure = 1.0f;
        rendering_data._rg_handles._pre_exposure_ev = {};
        rendering_data._rg_handles._previous_pre_exposure_ev = {};
        if (rendering_data._view._request._purpose == ERenderPurpose::kCamera && cam._postprocess_enabled)
        {
            const PhysicalCameraSettings &physical_settings = cam.PhysicalSettings();
            switch (physical_settings._exposure_mode)
            {
            case EExposureMode::kManualPhysical:
                rendering_data._view._pre_exposure = cam.ComputeExposureMultiplier() *
                    ResolveSceneLuminanceToCdM2(rendering_data._view._postprocess_settings._auto_exposure);
                break;
            case EExposureMode::kAuto:
            case EExposureMode::kAperturePriority:
            case EExposureMode::kShutterPriority:
            case EExposureMode::kAutoISO:
            {
                RenderTexture *pre_exposure = _postprocess_stack->GetPreExposureTexture(cam, rendering_data._view._view_id, rendering_data._frame._frame_index);
                RenderTexture *previous_pre_exposure = _postprocess_stack->GetPreviousPreExposureTexture(
                    cam, rendering_data._view._view_id, rendering_data._frame._frame_index);
                if (pre_exposure != nullptr)
                    rendering_data._rg_handles._pre_exposure_ev = _rd_graph->Import(pre_exposure);
                if (previous_pre_exposure != nullptr)
                    rendering_data._rg_handles._previous_pre_exposure_ev = _rd_graph->Import(previous_pre_exposure);
                break;
            }
            case EExposureMode::kLegacyManual:
            default:
                break;
            }
        }
    }

    ResolvedRenderViewConfig Renderer::ResolveViewConfig(const Camera &cam, const RenderRequest &request, const RenderPassContext &rendering_data)
    {
        ResolvedRenderViewConfig view_config;
        view_config._purpose = request._purpose;
        view_config._is_perspective = cam.Type() == ECameraType::kPerspective;
        view_config._enable_shadows = request._enable_shadows;
        view_config._enable_postprocess = request._purpose == ERenderPurpose::kCamera && cam._postprocess_enabled;
        view_config._render_sky = cam._is_render_sky_box;
        view_config._is_scene_camera = cam._is_scene_camera;
        view_config._is_cubemap = rendering_data._view._is_cubemap;
        view_config._is_lit = (static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kLit)) != 0u;
        view_config._is_wireframe = (static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kWireframe)) != 0u;
        view_config._is_debug_voxel = rendering_data._scene_data._is_debug_voxel;

        const bool is_probe = request._purpose != ERenderPurpose::kCamera;
        if (request._force_deferred_lit)
        {
            view_config._is_lit = true;
            view_config._is_wireframe = false;
            view_config._is_debug_voxel = false;
        }
        view_config._enable_postprocess = view_config._enable_postprocess && view_config._is_lit;
        const bool path_tracing_requested = !request._force_deferred_lit && !is_probe && view_config._is_lit &&
                                            _is_use_raytracing.load() && _raytrace_gi->IsActive();
        const bool path_tracing_ready = path_tracing_requested && _raytrace_gi->PrepareForView(rendering_data._view._view_id, _frame_context._frame_index);
        view_config._path = ResolveRenderPath(request._purpose, path_tracing_requested, path_tracing_ready);
        if (!is_probe)
            _raytrace_gi->SetPipelineActive(view_config._path == ERenderPath::kPathTracing, rendering_data._view._view_id);
        return view_config;
    }

    void Renderer::BuildDeferredPasses(const Camera &cam, const ResolvedRenderViewConfig &view_config, const RenderPassContext &rendering_data)
    {
        if (view_config._is_lit)
        {
            _sky_pass->Setup(false);
            if (rendering_data._view._shadow_set != nullptr)
                _render_passes.emplace_back(_shadowcast_pass.get());
            if (!view_config._is_debug_voxel)
            {
                _render_passes.emplace_back(_gbuffer_pass.get());
                _render_passes.emplace_back(_lighting_pass.get());
                _render_passes.emplace_back(_motion_vector_pass.get());
                _render_passes.emplace_back(_forward_pass.get());
                _render_passes.emplace_back(_coptdepth_pass.get());
            }
            else
                _sky_pass->Setup(true);
        }
        if (_is_hiz_active && view_config._is_lit && !view_config._is_debug_voxel)
            _render_passes.emplace_back(_hzb_pass.get());
        if (view_config._is_wireframe)
        {
            _sky_pass->Setup(false);
            _render_passes.emplace_back(_wireframe_pass.get());
        }
        if (view_config._render_sky)
            _render_passes.emplace_back(_sky_pass.get());
        (void) cam;
    }

    void Renderer::BuildPathTracingPasses(const ResolvedRenderViewConfig &)
    {
        _render_passes.emplace_back(_gbuffer_pass.get());
        _render_passes.emplace_back(_motion_vector_pass.get());
        _render_passes.emplace_back(_coptdepth_pass.get());
    }

    void Renderer::BuildProbePasses(const Camera &cam, const ResolvedRenderViewConfig &view_config, const RenderPassContext &rendering_data)
    {
        if (view_config._is_lit)
        {
            _sky_pass->Setup(false);
            if (rendering_data._view._shadow_set != nullptr)
                _render_passes.emplace_back(_shadowcast_pass.get());
            _render_passes.emplace_back(_gbuffer_pass.get());
            _render_passes.emplace_back(_lighting_pass.get());
            _render_passes.emplace_back(_forward_pass.get());
        }
        if (view_config._render_sky)
            _render_passes.emplace_back(_sky_pass.get());
        (void) cam;
    }

    void Renderer::BuildOverlayPasses(const Camera &cam, const ResolvedRenderViewConfig &view_config)
    {
        if (view_config._is_scene_camera)
            _render_passes.emplace_back(_gizmo_pass.get());
        if (view_config._enable_postprocess)
        {
            _render_passes.emplace_back(_copycolor_pass.get());
            _render_passes.emplace_back(_postprocess_stack.get());
        }
        (void) cam;
    }

    void Renderer::CollectViewPasses(const Camera &cam, RenderPassContext &rendering_data)
    {
        _last_resolved_view_config = ResolveViewConfig(cam, rendering_data._view._request, rendering_data);
        rendering_data._view._config = _last_resolved_view_config;
        const auto &view_config = rendering_data._view._config;
        _lighting_pass->SetupSkyMask(view_config._purpose == ERenderPurpose::kCamera && view_config._render_sky &&
            view_config._is_lit && !view_config._is_wireframe && !view_config._is_debug_voxel &&
            !rendering_data._view._request._override_background && _sky_pass->IsActive() &&
            _sky_pass->CanRenderBackground(rendering_data));
        _terrain_renderer->PrepareView(rendering_data);
        _foliage_renderer->PrepareView(rendering_data);
        if (view_config._purpose != ERenderPurpose::kCamera)
            BuildProbePasses(cam, view_config, rendering_data);
        else if (view_config._path == ERenderPath::kPathTracing)
            BuildPathTracingPasses(view_config);
        else
            BuildDeferredPasses(cam, view_config, rendering_data);

        if (view_config._purpose == ERenderPurpose::kCamera)
            BuildOverlayPasses(cam, view_config);

        for (const auto &entry : _features)
        {
            auto *feature = entry._feature;
            if (view_config._is_lit && feature != nullptr && IsFeatureRequested(*feature) && feature->SupportsView(view_config))
                feature->AddRenderPasses(*this, rendering_data, view_config);
        }
        std::stable_sort(_render_passes.begin(), _render_passes.end(), [](RenderPass *a, RenderPass *b) -> bool
        {
            return *a < *b;
        });
    }

    void Renderer::SetMotionVectorDebugView(bool active)
    {
        _motion_vector_pass->SetDebugViewActive(active);
    }

    void Renderer::SetBillboardMaterials(BillboardMaterials materials)
    {
        _billboard_materials = std::move(materials);
        _gizmo_pass->SetBillboardMaterials(_billboard_materials);
    }

    void Renderer::BindViewGlobals(const Camera &cam, const Scene &s, const RenderPassContext &rendering_data)
    {
        PrepareSceneRenderData(s).BindGlobals(*_cur_fs);
        Shader::SetGlobalBuffer("_RasterAreaLights", rendering_data._view._raster_area_light_buffer);
        ComputeShader::SetGlobalBuffer("_RasterAreaLights", rendering_data._view._raster_area_light_buffer);
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerScene, rendering_data._view._p_per_scene_cbuf);
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, rendering_data._view._p_per_camera_cbuf);
        Shader::SetGlobalTexture("_LTC_Lut1", Application::Get().GetRenderDefaults()->LtcLut1().get());
        Shader::SetGlobalTexture("_LTC_Lut2", Application::Get().GetRenderDefaults()->LtcLut2().get());
        ComputeShader::SetGlobalBuffer(RenderConstants::kCBufNamePerScene, rendering_data._view._p_per_scene_cbuf);
        ComputeShader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, rendering_data._view._p_per_camera_cbuf);
    }

    void Renderer::RecordViewGraph(const Scene &s, RenderPassContext &rendering_data)
    {
        rendering_data._view._postprocess_input = nullptr;//taa关闭时，这个不赋值会导致bloom输入为空
        if (rendering_data._view._config._is_wireframe && !rendering_data._view._config._is_lit)
        {
            // Wireframe has no GBuffer/lighting producer, including when the camera disables its sky.
            _rd_graph->AddPass("WireframeClear", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
            {
                rendering_data._rg_handles._color_target = builder.Write(rendering_data._rg_handles._color_target, EResourceUsage::kWriteRTV);
                rendering_data._rg_handles._depth_target = builder.Write(rendering_data._rg_handles._depth_target, EResourceUsage::kDSV);
            }, [](RDG::RenderGraph &, CommandBuffer *cmd, const RenderPassContext &data)
            {
                cmd->SetRenderTargetLoadAction(data._rg_handles._color_target, ELoadStoreAction::kClear);
                cmd->SetRenderTargetLoadAction(data._rg_handles._depth_target, ELoadStoreAction::kClear);
                cmd->SetRenderTarget(data._rg_handles._color_target, data._rg_handles._depth_target);
                cmd->ClearRenderTarget(Colors::kBlack);
                cmd->ClearRenderTarget(kZFar, 0u);
            });
        }
        _environment_system->RecordRenderGraph(*_rd_graph, rendering_data);
        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>();
            animation_system != nullptr)
            animation_system->RecordSkinningRenderGraph(*_rd_graph, rendering_data);
        {
            for (auto *pass: _render_passes)
            {
                if (pass->IsActive())
                {
                    PROFILE_BLOCK_CPU(std::format("Record {}", pass->Name()).c_str())
                    pass->OnRecordRenderGraph(*_rd_graph, rendering_data);
                }
            }
        }
        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>();
            animation_system != nullptr)
            _rd_graph->AddVertexBufferReads(animation_system->GetSkinningOutputHandles());
    }

    void Renderer::EndScene()
    {
        _render_passes.clear();
        _rd_graph->EndFrame();
        Gizmo::EndFrame();
    }
    void Renderer::FrameCleanup()
    {
    }

    bool Renderer::RequiresSoftwareRayTracing(const Scene &s) const
    {
        const bool path_tracing_enabled = _is_use_raytracing.load() && _raytrace_gi != nullptr &&
                                          _raytrace_gi->IsActive() && IsFeatureRequested(*_raytrace_gi);
        if (path_tracing_enabled &&
            (_raytrace_gi->UsesSoftwareRayTracing() ||
             (_rtxdi != nullptr && _rtxdi->IsActive() && IsFeatureRequested(*_rtxdi))))
        {
            return true;
        }
        if (_ddgi != nullptr && _ddgi->IsActive() && IsFeatureRequested(*_ddgi) &&
            !_ddgi->UsesInlineRayTracing() && !s.GetRegister().View<ECS::DDGIVolumeComponent>().empty())
        {
            return true;
        }
        return false;
    }

    SceneRenderPreparation &Renderer::PrepareSceneRenderData(const Scene &s)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.Scene")
        auto &entry = _scene_preparations[s.ID()];
        if (entry._preparation == nullptr)
            entry._preparation = MakeScope<SceneRenderPreparation>();
        const u64 frame_index = _frame_context._frame_index;
        entry._last_used_frame = frame_index;
        const bool should_prepare = !entry._preparation->IsPrepared(s, frame_index);
        const bool multiple_scenes_this_frame = !should_prepare && std::any_of(
            _scene_preparations.begin(), _scene_preparations.end(),
            [scene_id = s.ID(), frame_index](const auto &kv)
            {
                return kv.first != scene_id && kv.second._last_used_frame == frame_index;
            });
        if (should_prepare || multiple_scenes_this_frame)
            _environment_system->Update(s, frame_index);
        if (should_prepare)
        {
            if (RequiresSoftwareRayTracing(s))
                const_cast<Scene &>(s).EnsureSoftwareRayTracingData();
            entry._preparation->Prepare(s, *_cur_fs, _environment_system->Runtime(), entry._last_used_frame);
            _terrain_renderer->PrepareResources(entry._preparation->Data(), frame_index);
            _foliage_renderer->PrepareResources(entry._preparation->Data(), frame_index);
        }
        if (_frame_scene_preparation_stats_enabled)
        {
            auto &stats = _frame_scene_preparation_stats[s.ID()];
            if (stats._frame_index != frame_index)
                stats = FrameScenePreparationStats{frame_index, 0u, 0u, false};
            if (should_prepare)
                ++stats._prepare_count;
            const auto &primitives = entry._preparation->Data()._primitives;
            stats._primitive_count = primitives != nullptr ? static_cast<u32>(primitives->size()) : 0u;
            stats._available = entry._preparation->IsPrepared(s, frame_index);
        }
        return *entry._preparation;
    }

    Renderer::FrameScenePreparationStats Renderer::GetFrameScenePreparationStats(const Scene &scene, u64 frame_index) const
    {
        if (!_frame_scene_preparation_stats_enabled)
            return {};
        const auto entry = _frame_scene_preparation_stats.find(scene.ID());
        if (entry == _frame_scene_preparation_stats.end() || entry->second._frame_index != frame_index)
            return {};
        return entry->second;
    }

    ViewRenderData &Renderer::PrepareViews(const Scene &s, const Camera &cam, const RenderPassContext &rendering_data)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.BuildViews")
        const u64 frame_index = _frame_context._frame_index;
        const auto fill_view = [&](ViewRenderData &view)
        {
            view._camera_runtime_id = cam.RuntimeId();
            view._scene_id = s.ID();
            view._view_id = rendering_data._view._view_id;
            view._view_projection = cam.GetViewProjNoJitter();
            view._view_type = cam._is_scene_camera ? ERenderViewType::kCamera : ERenderViewType::kPreview;
            view._frame_index = frame_index;
            view._input._frustum = cam.GetViewFrustum();
            view._input._camera_position = cam.Position();
            view._input._layer_mask = cam._layer_mask;
            view._input._is_custom_vp = cam.IsCustomVP();
            view._visible_skinned_primitives.clear();
        };
        for (u32 index = 0u; index < _view_data.size(); ++index)
        {
            auto &view = _view_data[index];
            if (view._view_id != rendering_data._view._view_id || view._scene_id != s.ID())
                continue;
            if (view._frame_index != frame_index || view._view_projection != cam.GetViewProjNoJitter() ||
                view._input._layer_mask != cam._layer_mask || view._input._is_custom_vp != cam.IsCustomVP())
            {
                fill_view(view);
                DispatchViewCulls(s, index, PrepareSceneRenderData(s));
            }
            return view;
        }
        const u32 first_view_index = static_cast<u32>(_view_data.size());
        fill_view(_view_data.emplace_back());
        DispatchViewCulls(s, first_view_index, PrepareSceneRenderData(s));
        return _view_data.back();
    }

    void Renderer::PrepareFrameViews(const Scene &s, const Vector<Camera *> &cameras)
    {
        SubmissionTraceScope prepare_trace(GraphicsContext::Get().GetProducingFrameId(), ESubmissionTracePhase::kPrepareViews);
        auto &preparation = PrepareSceneRenderData(s);
        const u32 first_view_index = static_cast<u32>(_view_data.size());
        for (const auto *camera : cameras)
        {
            if (camera == nullptr)
                continue;
            const u64 view_id = MakeRenderViewId(s.ID(), camera->RuntimeId(), ERenderPurpose::kCamera);
            if (std::any_of(_view_data.begin(), _view_data.end(), [view_id](const auto &view) { return view._view_id == view_id; }))
                continue;
            ViewRenderData view{};
            view._camera_runtime_id = camera->RuntimeId();
            view._scene_id = s.ID();
            view._view_id = view_id;
            view._view_projection = camera->GetViewProjNoJitter();
            view._view_type = camera->_is_scene_camera ? ERenderViewType::kCamera : ERenderViewType::kPreview;
            view._frame_index = _frame_context._frame_index;
            view._input._frustum = camera->GetViewFrustum();
            view._input._camera_position = camera->Position();
            view._input._layer_mask = camera->_layer_mask;
            view._input._is_custom_vp = camera->IsCustomVP();
            _view_data.emplace_back(std::move(view));
        }
        DispatchViewCulls(s, first_view_index, preparation);
    }

    void Renderer::DispatchViewCulls(const Scene &s, u32 first_view_index, SceneRenderPreparation &preparation)
    {
        JobGroup cull_group;
        PROFILE_BLOCK_CPU("RenderPrepare.Cull")
        for (u32 view_index = first_view_index; view_index < _view_data.size(); ++view_index)
        {
            if (_view_data[view_index]._scene_id != s.ID())
                continue;
            JobSystem::Get().Dispatch(cull_group, [this, &preparation, view_index]()
            {
                auto &view = _view_data[view_index];
                Cull(preparation.Data(), view._input, view._cull_result);
                view._visible_skinned_primitives.clear();
                for (const auto &[queue, objects] : view._cull_result)
                    for (const auto &object : objects)
                        if ((object._flags & kPrimitiveSkinned) != 0u)
                            view._visible_skinned_primitives.emplace_back(object._primitive_index);
            });
        }
        JobSystem::Get().Wait(cull_group);
        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>(); animation_system != nullptr)
            for (auto &view : _view_data)
                if (view._scene_id == s.ID())
                    animation_system->PrepareVisibleSkinning(view._cull_result);
        preparation.RefreshScenePrimitiveVertexBuffers(_view_data);
    }

    void Renderer::PrepareCamera(const Camera &cam, RenderPassContext &rendering_data, const ViewRenderData &view)
    {
        if (cam.ConsumeTemporalDebugFrame())
        {
              const Vector4f jitter = (cam._anti_aliasing == EAntiAliasing::kTAA &&
                                       cam.ResolvedTemporalMode() == EResolvedTemporalMode::kTAA) ||
                                              cam.IsTemporalUpscalingActive()
                                        ? cam.GetJitter() : Vector4f::kZero;
            const Matrix4x4f &jittered_vp = cam.GetViewProjJittered();
            const Matrix4x4f &no_jitter_vp = cam.GetViewProjNoJitter();
            const Vector3f probe_point = cam.Position() + cam.Forward() * std::max(cam.Near() * 2.0f, 1.0f);
            const Vector4f no_jitter_clip = TransformVector(no_jitter_vp, Vector4f(probe_point, 1.0f));
            const Vector4f jittered_clip = TransformVector(jittered_vp, Vector4f(probe_point, 1.0f));
            const Vector2f uv_delta(
                jittered_clip.x / jittered_clip.w * 0.5f - no_jitter_clip.x / no_jitter_clip.w * 0.5f,
                no_jitter_clip.y / no_jitter_clip.w * 0.5f - jittered_clip.y / jittered_clip.w * 0.5f);
            LOG_INFO("Camera temporal debug frame={} hash={} aa={} matrix_jitter=({}, {}) uv_jitter=({}, {}) "
                     "projected_uv_delta=({}, {}) vp_offset=({}, {}) vp_no_jitter_offset=({}, {})",
                     _frame_context._frame_index, cam.ID(), static_cast<i32>(cam._anti_aliasing), jitter.x,
                     jitter.y, jitter.z, jitter.w, uv_delta.x, uv_delta.y, jittered_vp[2][0], jittered_vp[2][1],
                     no_jitter_vp[2][0], no_jitter_vp[2][1]);
        }
        auto cam_cb_data = ConstantBuffer::As<CBufferPerCameraData>(_cur_fs->GetCameraCB(rendering_data._view._view_id));
        *cam_cb_data = {};
        f32 f = cam.Far(), n = cam.Near();
        const Vector2D<u32> render_size = cam.RenderSize();
        u32 pixel_width = render_size.x, pixel_height = render_size.y;
        cam_cb_data->_ScreenParams = Vector4f(1.0f / (f32) pixel_width,1.0f / (f32) pixel_height,(f32)pixel_width,(f32)pixel_height);
        Camera::CalculateZBUfferAndProjParams(cam,cam_cb_data->_ZBufferParams,cam_cb_data->_ProjectionParams);
        cam_cb_data->_CameraPos = cam.Position();
        cam_cb_data->_MatrixV = cam.GetView();
        cam_cb_data->_MatrixP = cam.GetProj();
        cam_cb_data->_MatrixVP = cam.GetViewProjJittered();
        cam_cb_data->_MatrixVP_NoJitter = cam.GetViewProjNoJitter();
        cam_cb_data->_MatrixIVP = MatrixInverse(cam_cb_data->_MatrixVP);
        cam_cb_data->_MatrixVP_Pre = cam.GetPrevViewProj();
        auto& jitter = cam.GetJitter();
        cam_cb_data->_matrix_jitter_x = jitter.x;
        cam_cb_data->_matrix_jitter_y = jitter.y;
        cam_cb_data->_uv_jitter_x = jitter.z;
        cam_cb_data->_uv_jitter_y = jitter.w;
        cam.GetCornerInWorld(cam_cb_data->_LT, cam_cb_data->_LB, cam_cb_data->_RT, cam_cb_data->_RB);
        cam_cb_data->_TextureManualMipBias = GetTextureMipBias();
        cam_cb_data->_TextureMipBias = std::clamp(cam_cb_data->_TextureManualMipBias +
            (rendering_data._view._request._purpose != ERenderPurpose::kCamera ? 0.0f : cam.GetAutoTextureMipBias()), -16.0f, 15.99f);
        cam_cb_data->_pre_exposure = std::isfinite(rendering_data._view._pre_exposure) &&
                                     rendering_data._view._pre_exposure > 0.0f
            ? rendering_data._view._pre_exposure : 1.0f;
        cam_cb_data->_pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
        if (rendering_data._rg_handles._pre_exposure_ev.IsValid())
        {
            RenderTexture *pre_exposure = _postprocess_stack->GetPreExposureTexture(cam, rendering_data._view._view_id, rendering_data._frame._frame_index);
            if (pre_exposure != nullptr)
            {
                const i32 texture_index = pre_exposure->GetBindlessSRVIndex();
                if (texture_index >= 0)
                    cam_cb_data->_pre_exposure_ev_texture_index = static_cast<u32>(texture_index);
            }
        }
        cam_cb_data->_RenderFeatureFlags = rendering_data._view._request._feature_flags;
        ApplyShadowSetToCameraData(*cam_cb_data, rendering_data._view._shadow_set);
        rendering_data._view._cull_results = &view._cull_result;
        rendering_data._view._camera = &cam;
        rendering_data._view._p_per_camera_cbuf = _cur_fs->GetCameraCB(rendering_data._view._view_id);
    }

    void Renderer::ApplyShadowSetToCameraData(CBufferPerCameraData &camera_data, const ShadowSet *shadow_set)
    {
        if (shadow_set == nullptr || !shadow_set->_valid || shadow_set->_directional._view_count == 0u)
            return;
        const u16 cascade_count = std::min<u16>(shadow_set->_directional._view_count,
                                                RenderConstants::kMaxCascadeShadowMapSplitNum);
        const u16 view_begin = shadow_set->_directional._view_begin;
        for (u16 cascade_index = 0u; cascade_index < cascade_count; ++cascade_index)
        {
            const u32 view_index = static_cast<u32>(view_begin) + cascade_index;
            if (view_index >= shadow_set->_views.size())
                break;
            const ShadowView &view = shadow_set->_views[view_index];
            camera_data._DirectionalShadowMatrix[cascade_index] = view._shadow_matrix;
            camera_data._DirectionalShadowSplit[cascade_index] = shadow_set->_directional._splits[cascade_index];
        }
        const f32 shadow_distance = std::max(shadow_set->_directional._shadow_distance, 0.1f);
        camera_data._DirectionalShadowParams = Vector4f(static_cast<f32>(cascade_count),
                                                        1.0f / QuailtySetting::s_shadow_fade_out_factor,
                                                        1.0f / shadow_distance, 1.0f);
        const u32 shadow_resolution = shadow_set->_directional._mode == EDirectionalShadowMode::kSingleOrthographic
            ? QuailtySetting::s_probe_directional_shadow_map_resolution
            : QuailtySetting::s_cascade_shaodw_map_resolution;
        const f32 texel_size = 1.0f / static_cast<f32>(std::max(shadow_resolution, 1u));
        camera_data._DirectionalShadowMapParams = Vector4f(texel_size, texel_size, 1.25f, 0.0f);
    }

    void Renderer::SetTextureMipBias(f32 bias)
    {
        if (std::isfinite(bias)) _texture_mip_bias.store(std::clamp(bias, -16.0f, 15.99f), std::memory_order_relaxed);
    }

    void Renderer::SetRenderGraphDebugEnabled(bool enabled)
    {
        _rd_graph->_is_debug = enabled;
        _rd_graph->SetDebugEnabled(enabled);
    }

    void Renderer::SetRenderGraphLifetimeDebugEnabled(bool enabled)
    {
        _rd_graph->SetLifetimeDebugEnabled(enabled);
    }

    RDG::RenderGraphCompileStats Renderer::GetRenderGraphCompileStats() const
    {
        return _rd_graph->GetCompileStats();
    }

    Vector<RDG::RenderGraphDebugSnapshot> Renderer::GetRenderGraphDebugSnapshots() const
    {
        return _rd_graph->GetDebugSnapshots();
    }

    void Renderer::SetDebugTexturePreviewRequest(u64 view_id, String resource_name,
                                                 u32 pass_record_index, String pass_name, u32 pass_ordinal,
                                                 u32 access_index, bool is_output, u32 mip_level, u32 array_slice,
                                                 u32 display_mode, u32 exposure_index, u32 color_space_mode)
    {
        _texture_debugger->SetDebugTexturePreviewRequest(view_id, std::move(resource_name),
            pass_record_index, std::move(pass_name), pass_ordinal, access_index, is_output, mip_level, array_slice,
            display_mode, exposure_index, color_space_mode);
    }

    Ref<RenderTexture> Renderer::GetDebugTexturePreview() const
    {
        return _texture_debugger->GetDebugTexturePreview();
    }

    void Renderer::SetDebugTextureVolumeView(const DebugTextureVolumeView &view) { _texture_debugger->SetDebugTextureVolumeView(view); }
    String Renderer::GetDebugTexturePreviewStatus() const { return _texture_debugger->GetDebugTexturePreviewStatus(); }
    u64 Renderer::GetDebugTexturePreviewSourceFrame() const { return _texture_debugger->GetDebugTexturePreviewSourceFrame(); }

    void Renderer::SetDebugTexturePreviewFrozen(bool frozen)
    {
        _texture_debugger->SetDebugTexturePreviewFrozen(frozen);
    }

    bool Renderer::IsDebugTexturePreviewFrozen() const
    {
        return _texture_debugger->IsDebugTexturePreviewFrozen();
    }

    void Renderer::SetDebugTextureThumbnailRequests(u64 view_id,
                                                     Vector<DebugTexturePreviewSelection> selections,
                                                     bool capture_all, bool realtime)
    {
        _texture_debugger->SetDebugTextureThumbnailRequests(view_id, std::move(selections), capture_all, realtime);
    }

    Vector<DebugTexturePreviewResult> Renderer::GetDebugTextureThumbnailResults() const
    {
        return _texture_debugger->GetDebugTextureThumbnailResults();
    }

    String Renderer::GetDebugTextureThumbnailStatus() const
    {
        return _texture_debugger->GetDebugTextureThumbnailStatus();
    }

    RenderTexture *Renderer::GetSunVisibilityTexture(const Camera &camera) const
    {
        return _postprocess_stack != nullptr ? _postprocess_stack->GetSunVisibilityTexture(camera) : nullptr;
    }

    void Renderer::PrepareShadowSet(const Camera &camera, const Scene &scene, const RenderRequest &request, ShadowSet &shadow_set)
    {
        auto &preparation = PrepareSceneRenderData(scene);
        _shadow_system.Prepare(camera, scene, request, shadow_set);
        CullShadowSet(scene, shadow_set, preparation);
    }

    RenderTexture *Renderer::RenderView(const RenderViewRequest &view_request, const Scene &s, const ShadowSet *shared_shadows,
                                        bool render_shadow_maps, const CaptureGraphCompletion &completion)
    {
        if (_cur_fs == nullptr || view_request._camera == nullptr || view_request._scene_identity != s.ID())
            return nullptr;
        const Camera &cam = *view_request._camera;
        const RenderRequest &request = view_request._settings;
        RenderTexture *output_target = view_request._output.get();
        const i32 output_view_index = view_request._is_cubemap && output_target != nullptr
            ? output_target->CalculateViewIndex(Texture::ETextureViewType::kRTV,
                                               static_cast<ECubemapFace>(view_request._array_slice + 1u), 0u, 0u) : -1;
        RenderPassContext rendering_data{};
        rendering_data._frame = _frame_context;
        auto &preparation = PrepareSceneRenderData(s);
        rendering_data._scene_data = preparation.Data();
        ShadowSet local_shadows;
        const ShadowSet *shadow_set = shared_shadows;
        if (request._enable_shadows && shadow_set == nullptr)
        {
            PrepareShadowSet(cam, s, request, local_shadows);
            shadow_set = &local_shadows;
        }
        rendering_data._view = {};
        rendering_data._rg_handles = {};
        rendering_data._view._request = request;
        rendering_data._view._is_cubemap = output_view_index >= 0;
        rendering_data._view._view_id = view_request._view_id;
        rendering_data._view._source_camera_id = view_request._source_camera_id;
        rendering_data._view._request_sequence = view_request._sequence;
        rendering_data._view._scene_identity = view_request._scene_identity;
        rendering_data._view._array_slice = view_request._array_slice;
        rendering_data._view._p_per_scene_cbuf = _cur_fs->GetViewSceneCB(s.ID(), rendering_data._view._view_id);
        rendering_data._view._raster_area_light_buffer = preparation.PrepareViewLights(
            s.ID(), rendering_data._view._view_id, shadow_set, *_cur_fs, *rendering_data._view._p_per_scene_cbuf);
        rendering_data._view._shadow_set = shadow_set;
        rendering_data._view._render_shadow_maps = render_shadow_maps;
        {
            PROFILE_BLOCK_CPU("BeginScene")
            BeginScene(cam, s, rendering_data);
        }
        RenderTexture *final_target = output_target != nullptr ? output_target : rendering_data._view._output_texture.get();
        if (final_target != nullptr)
        {
            const RDG::RGHandle source_handle = rendering_data.FinalColorHandle();
            const RDG::RGHandle target_handle = _rd_graph->Import(final_target);
            RDG::RGHandle output_handle;
            const String final_blit_name = output_view_index >= 0
                ? std::format("CubemapFinalBlit_Face{}", view_request._array_slice + 1u)
                : "FinalBlit";
            _rd_graph->AddPass(final_blit_name, RDG::PassDesc(), [source_handle, target_handle, &output_handle, &view_request](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(source_handle);
                output_handle = view_request._is_cubemap
                    ? builder.WriteRange(target_handle, EResourceUsage::kWriteRTV, 0u, 1u, view_request._array_slice, 1u)
                    : builder.Write(target_handle);
            }, [source_handle, target_handle, output_view_index,
             point_sampling = cam.UpsamplingFilter() == EUpsamplingFilter::kPoint](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                                   const RenderPassContext &)
            {
                auto *src = graph.Resolve<Texture>(source_handle);
                auto *dst = graph.Resolve<RenderTexture>(target_handle);
                if (src == nullptr || dst == nullptr)
                    return;
                auto blit_material = Application::Get().GetRenderDefaults()->BlitMaterial().get();
                const u16 pass_index = point_sampling ? 1u : 0u;
                if (output_view_index >= 0)
                    cmd->Blit(src, dst, 0, static_cast<u16>(output_view_index), blit_material, pass_index);
                else
                    cmd->Blit(src, dst, blit_material, pass_index);
            });
            if (completion)
                completion(*_rd_graph, output_handle, rendering_data);
            const RDG::RGHandle presentation_read_handle = _rd_graph->Import(final_target);
            _rd_graph->AddPass("PreparePresentation", RDG::PassDesc(), [presentation_read_handle, array_slice = view_request._array_slice](RDG::RenderGraphBuilder &builder)
            {
                builder.ReadRange(presentation_read_handle, EResourceUsage::kReadSRV, 0u, 1u, array_slice, 1u);
            }, [](RDG::RenderGraph &, CommandBuffer *, const RenderPassContext &) {});
        }
        _texture_debugger->Record(cam, rendering_data._view._view_id, *_rd_graph, *_p_context, rendering_data._frame._frame_index);
        const bool recorded = _rd_graph->Execute(*_p_context, rendering_data);
        EndScene();
        rendering_data._rg_handles = {};
        return recorded ? final_target : nullptr;
    }

    void Renderer::CullShadowSet(const Scene &s, ShadowSet &shadow_set, SceneRenderPreparation &preparation)
    {
        JobGroup cull_group;
        for (u32 view_index = 0u; view_index < shadow_set._views.size(); ++view_index)
        {
            JobSystem::Get().Dispatch(cull_group, [this, &preparation, &shadow_set, view_index]()
            {
                ShadowView &view = shadow_set._views[view_index];
                ViewCullInput input;
                input._frustum = view._camera.GetViewFrustum();
                input._camera_position = view._camera.Position();
                input._layer_mask = view._camera._layer_mask;
                input._is_custom_vp = view._camera.IsCustomVP();
                CullViewPrimitives(preparation.Data(), input, view._cull_result, false);
            });
        }
        JobSystem::Get().Wait(cull_group);
        preparation.RefreshScenePrimitiveVertexBuffers(_view_data);
        (void)s;
    }

    void Renderer::Cull(const SceneRenderData &scene_data, const ViewCullInput &input, CullResult &output)
    {
        CullViewPrimitives(scene_data, input, output, true);
    }
}// namespace Ailu
