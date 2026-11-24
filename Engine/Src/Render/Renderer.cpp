#include "Render/Renderer.h"
#include "SceneRenderPreparation.h"
#include "RenderGraph/RenderGraphTextureDebugger.h"
#include "Render/GraphicsContext.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ResourceMgr.h"
#include "Render/Material.h"
#include "Framework/Common/Application.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/Features/PostprocessStack.h"
#include "Render/Features/SSAO.h"
#include "Render/Features/TemporalAA.h"
#include "Render/Features/RayTraceGI.h"
#include "Render/Features/RTXDI.h"
#include "Render/Features/VolumetricFog.h"
#include "Render/Features/DDGI.h"
#include "Render/Features/SurfelGI.h"
#include "Render/2D/SpriteRenderFeature.h"
#include "Render/Features/StreamlineSrPass.h"
#include "Render/RenderPipeline.h"
#include "Render/RenderingData.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Animation/AnimationSystem.h"
#include "Framework/Common/JobSystem.h"

#include "Render/RenderGraph/RenderGraph.h"
#include "Render/ShaderInterop.h"

#include "pch.h"
#include <chrono>
#include <cmath>



namespace Ailu::Render
{
    using SceneManagement::SceneMgr;
    Renderer::Renderer() : _cur_fs(nullptr), _texture_debugger(MakeScope<RenderGraphTextureDebugger>())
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
        _target_tex = nullptr;
        _b_init = true;
        Profiler::Initialize();
        _rd_graph = nullptr;
        _rd_graph = AL_NEW(RDG::RenderGraph);
        _rendering_data._gbuffers.resize(4);
        _rendering_data._rg_handles._gbuffers.resize(4);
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
        _gui_pass = MakeScope<GUIPass>();
        log_feature("GUIPass");
        _hzb_pass = MakeScope<HZBPass>();
        log_feature("HZBPass");
        _depth_only_pass = MakeScope<DepthOnlyPass>();
        log_feature("DepthOnlyPass");
        const auto register_builtin = [&](auto *feature, EFeatureViewPolicy policy = EFeatureViewPolicy::kAnyView)
        {
            std::unique_ptr<RenderFeature, RenderFeatureDeleter> owner(feature);
            if (!AddFeature(feature))
                throw std::runtime_error("Failed to register built-in render feature");
            _features.back()._policy = policy;
            _features.back()._owner = std::move(owner);
            log_feature(feature->Name().c_str());
            return feature;
        };
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, TemporalAA));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SSAO), EFeatureViewPolicy::kRaster);
        _raytrace_gi = register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, RayTraceGI), EFeatureViewPolicy::kPathTracing);
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, RTXDI), EFeatureViewPolicy::kOptionalPathTracing);
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, VolumetricFog), EFeatureViewPolicy::kPerspectiveRaster);
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, DDGIFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SurfelGIFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, SpriteRenderFeature));
        register_builtin(AL_NEW_TAG(EMemoryTag::kRenderer, StreamlineSrFeature));
        _scene_preparation = MakeScope<SceneRenderPreparation>();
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

    void Renderer::SetupFrameResource(FrameResource *prev_fr, FrameResource *cur_fr)
    {
        _prev_fs = prev_fr;
        _cur_fs = cur_fr;
        _scene_preparation->ResetFrame();
        _view_data.clear();
        _view_data.reserve(128u);
        _active_view_data = nullptr;
        FrameResource::SetActive(cur_fr);
    }

    void Renderer::Render(const Camera &cam, const Scene &s)
    {
        Render(cam, s, MakeCameraRenderRequest());
    }

    void Renderer::Render(const Camera &cam, const Scene &s, const RenderRequest &request)
    {
        if (_cur_fs == nullptr)
            return;
        _render_request = request;
        if (!_scene_preparation->IsPrepared())
            PrepareSceneRenderData(s);

        ShadowSet shadow_set;
        const ShadowSet *shadow_set_ptr = nullptr;
        if (request._enable_shadows)
        {
            _shadow_system.Prepare(cam, s, request, shadow_set);
            CullShadowSet(s, shadow_set);
            shadow_set_ptr = &shadow_set;
        }
        _rendering_data._raster_area_light_buffer =
            _scene_preparation->PrepareViewLights(s.HashCode(), cam.RuntimeId(), shadow_set_ptr, *_cur_fs);
        bool is_output_to_camera_tex = cam.TargetTexture() != nullptr;
        for (auto &e: _events_before_tick)
        {
            e();
        }
        if (is_output_to_camera_tex)
        {
            if (cam.TargetTexture()->Dimension() == ETextureDimension::kTex2D)
            {
                DoRender(cam, s, request, shadow_set_ptr, request._enable_shadows, cam.TargetTexture());
            }
            else if (cam.TargetTexture()->Dimension() == ETextureDimension::kCube)
            {
                for (u16 i = 1; i <= 6; i++)
                {
                    _is_rendering_cubemap = true;
                    auto face = (ECubemapFace) i;
                    Camera &tmp_cam = Camera::GetCubemapGenCamera(cam, face);
                    tmp_cam._is_scene_camera = false;
                    tmp_cam._postprocess_enabled = false;
                    tmp_cam.OutputSize(cam.TargetTexture()->Width(), cam.TargetTexture()->Height());
                    tmp_cam.PrepareRenderFrame(_p_context->GetFrameCount(), GetTextureMipBias());
                    const u16 dst_view_index = cam.TargetTexture()->CalculateViewIndex(Texture::ETextureViewType::kRTV, face, 0, 0);
                    DoRender(tmp_cam, s, request, shadow_set_ptr, i == 1u && request._enable_shadows,
                             cam.TargetTexture(), dst_view_index);
                    _is_rendering_cubemap = false;
                    //CommandBufferPool::WaitForAllCommand();
                }
            }
        }
        else
        {
            DoRender(cam, s, request, shadow_set_ptr, request._enable_shadows);
        }

        for (auto &e: _events_after_tick)
        {
            e();
        }

        if (!_p_task_render_passes.empty())
        {
            for (auto task_pass: _p_task_render_passes)
            {
                task_pass->BeginPass(_p_context);
                task_pass->Execute(_p_context, _rendering_data);
            }
            _p_task_render_passes.clear();
        }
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
        const auto entry = std::find_if(_features.begin(), _features.end(), [&feature](const auto &item) { return item._feature == &feature; });
        const auto policy = entry != _features.end() ? entry->_policy : EFeatureViewPolicy::kAnyView;
        const bool path_tracing_requested = _is_use_raytracing.load();
        switch (policy)
        {
            case EFeatureViewPolicy::kPathTracing:
                return feature.IsActive(path_tracing_requested);
            case EFeatureViewPolicy::kOptionalPathTracing:
                return feature.IsActive(false);
            case EFeatureViewPolicy::kRaster:
            case EFeatureViewPolicy::kPerspectiveRaster:
                return feature.IsActive(!path_tracing_requested || !_raytrace_gi->IsActive());
            case EFeatureViewPolicy::kAnyView:
                return feature.IsActive();
        }
        return false;
    }

    void Renderer::BeginScene(const Camera &cam, const Scene &s)
    {
        _active_camera_hash = cam.RuntimeId();
        const Vector2D<u32> render_size = cam.RenderSize();
        u32 pixel_width = render_size.x, pixel_height = render_size.y;
        PrepareViewTargets(cam, pixel_width, pixel_height);
        PrepareViewSettings(cam, s);
        if (!_scene_preparation->IsPrepared())
            PrepareSceneRenderData(s);
        PrepareViews(s, cam);
        PrepareCamera(cam);
        const auto previous_size = _view_sizes.find(cam.RuntimeId());
        _rendering_data._is_res_changed = previous_size == _view_sizes.end() ||
            previous_size->second._size.x != pixel_width || previous_size->second._size.y != pixel_height;
        const u64 frame_index = _p_context->GetFrameCount();
        _view_sizes[cam.RuntimeId()] = ViewSizeState{Vector2D<u32>{pixel_width, pixel_height}, frame_index};
        while (_view_sizes.size() > kMaxCachedViewSizes)
        {
            const auto oldest = std::min_element(_view_sizes.begin(), _view_sizes.end(), [](const auto &lhs, const auto &rhs)
            {
                return lhs.second._last_used_frame < rhs.second._last_used_frame;
            });
            _view_sizes.erase(oldest);
        }
        _rendering_data._width = pixel_width;
        _rendering_data._height = pixel_height;
        _rendering_data._viewport = Rect{0, 0, (uint16_t) pixel_width, (uint16_t) pixel_height};
        _rendering_data._scissor_rect = _rendering_data._viewport;
        _rendering_data._camera_color_target_handle = _camera_color_handle;
        _rendering_data._camera_depth_target_handle = _camera_depth_handle;
        _rendering_data._camera_depth_tex_handle = _camera_depth_tex_handle;
        _rendering_data._final_rt_handle = _gameview_rt_handle;
        CollectViewPasses(cam);
        BindViewGlobals(cam, s);
        {
            PROFILE_BLOCK_CPU("WaitForSys")
            for (auto &sys: s.GetRegister().SystemView())
            {
                if (sys)
                    sys->WaitFor();
            }
        }
        RecordViewGraph(s);
    }

    void Renderer::PrepareViewTargets(const Camera &cam, u32 pixel_width, u32 pixel_height)
    {
        _rendering_data._width = pixel_width;
        _rendering_data._height = pixel_height;
            const Vector2D<u32> output_size = cam.OutputSize();
            if (_presentation_texture == nullptr || _presentation_texture->Width() != output_size.x ||
                _presentation_texture->Height() != output_size.y)
            {
                Ref<RenderTexture> matching_texture = nullptr;
                for (auto &texture: _presentation_texture_cache)
                {
                    if (texture->Width() == output_size.x && texture->Height() == output_size.y)
                    {
                        matching_texture = texture;
                        break;
                    }
                }
                if (matching_texture != nullptr)
                {
                    _presentation_texture = matching_texture;
                }
                else
                {
                    _presentation_texture = RenderTexture::Create(output_size.x, output_size.y, "RendererPresentation",
                                                                  ERenderTargetFormat::kDefaultHDR);
                    _presentation_texture_cache.emplace_back(_presentation_texture);
                    LOG_WARNING("Expand _presentation_texture_cache to {}",_presentation_texture_cache.size());
                }
            }
            _rendering_data._rg_handles._gbuffers[0] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kRGHalf),RenderResourceName::kGBuffer0);
            _rendering_data._rg_handles._gbuffers[1] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefault), RenderResourceName::kGBuffer1);
            _rendering_data._rg_handles._gbuffers[2] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefault), RenderResourceName::kGBuffer2);
            _rendering_data._rg_handles._gbuffers[3] = _rd_graph->CreateResource(TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kRGBAHalf), RenderResourceName::kGBuffer3);
            auto cam_color_desc = _rendering_data._camera_data._camera_color_target_desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefaultHDR);
            _rendering_data._rg_handles._color_target = _rd_graph->CreateResource(cam_color_desc, RenderResourceName::kCameraColorA);
            auto cam_depth_desc = _rendering_data._camera_data._camera_depth_target_desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDepth);
            cam_depth_desc._load = ELoadStoreAction::kNotCare;
            _rendering_data._rg_handles._depth_target = _rd_graph->CreateResource(cam_depth_desc, RenderResourceName::kCameraDepth);
            TextureDesc desc = TextureDesc(pixel_width, pixel_height, ERenderTargetFormat::kDefaultHDR);
            desc._load = ELoadStoreAction::kNotCare;
            _rendering_data._rg_handles._color_tex = _rd_graph->CreateResource(desc, RenderResourceName::kCameraColorTex);
            desc._format = ConvertRenderTextureFormatToPixelFormat(ERenderTargetFormat::kRFloat);
            _rendering_data._rg_handles._depth_tex = _rd_graph->CreateResource(desc, RenderResourceName::kCameraDepthTex);

            _rendering_data._rg_handles._raster_area_lights =
                _rd_graph->Import(_rendering_data._raster_area_light_buffer);
            if (_rendering_data._shadow_set != nullptr)
            {
                const auto directional_mode = _rendering_data._shadow_set->_directional._mode;
                _rendering_data._rg_handles._main_light_shadow_map =
                    _rd_graph->Import(_shadow_system.GetDirectionalShadowMap(directional_mode));
                _rendering_data._rg_handles._addi_shadow_maps =
                    _rd_graph->Import(_shadow_system.GetAdditionalShadowMap());
                _rendering_data._rg_handles._point_light_shadow_maps =
                    _rd_graph->Import(_shadow_system.GetPointShadowMap());
            }
            else
            {
                _rendering_data._rg_handles._main_light_shadow_map = {};
                _rendering_data._rg_handles._addi_shadow_maps = {};
                _rendering_data._rg_handles._point_light_shadow_maps = {};
            }

            auto mv_desc = TextureDesc(_rendering_data._width, _rendering_data._height, ERenderTargetFormat::kRGHalf);
            mv_desc._format = EALGFormat::kALGFormatR16G16B16A16_FLOAT;
            _rendering_data._rg_handles._motion_vector_tex = _rd_graph->CreateResource(mv_desc, RenderResourceName::kMotionVectorTex);
            auto hzb_desc = TextureDesc((_rendering_data._width + 1) >> 1, (_rendering_data._height + 1) >> 1, ERenderTargetFormat::kRFloat);
            hzb_desc._is_random_access = true;
            hzb_desc._mip_num = Texture::MaxMipmapCount(hzb_desc._width, hzb_desc._height);
            _rendering_data._rg_handles._hzb = _rd_graph->CreateResource(hzb_desc, RenderResourceName::kHZB);
            _rendering_data._rg_handles._ao_tex = RDG::RGHandle{0u, 0u};
            // 由 PostprocessStack 在注册阶段填充；未启用后处理时 FinalBlit 回退到 _color_target。
    }

    void Renderer::PrepareViewSettings(const Camera &cam, const Scene &s)
    {
        _rendering_data._scene = &s;
        _rendering_data._environment = &_environment_system.Runtime();
        _rendering_data._postprocess_settings = ResolvePostprocessSettings(s);
        _rendering_data._pre_exposure = 1.0f;
        _rendering_data._rg_handles._pre_exposure_ev = {};
        _rendering_data._rg_handles._previous_pre_exposure_ev = {};
        if (!IsRenderingProbe() && cam._postprocess_enabled)
        {
            const PhysicalCameraSettings &physical_settings = cam.PhysicalSettings();
            switch (physical_settings._exposure_mode)
            {
            case EExposureMode::kManualPhysical:
                _rendering_data._pre_exposure = cam.ComputeExposureMultiplier() *
                    ResolveSceneLuminanceToCdM2(_rendering_data._postprocess_settings._auto_exposure);
                break;
            case EExposureMode::kAuto:
            case EExposureMode::kAperturePriority:
            case EExposureMode::kShutterPriority:
            case EExposureMode::kAutoISO:
            {
                RenderTexture *pre_exposure = _postprocess_stack->GetPreExposureTexture(cam);
                RenderTexture *previous_pre_exposure = _postprocess_stack->GetPreviousPreExposureTexture(cam);
                if (pre_exposure != nullptr)
                    _rendering_data._rg_handles._pre_exposure_ev = _rd_graph->Import(pre_exposure);
                if (previous_pre_exposure != nullptr)
                    _rendering_data._rg_handles._previous_pre_exposure_ev = _rd_graph->Import(previous_pre_exposure);
                break;
            }
            case EExposureMode::kLegacyManual:
            default:
                break;
            }
        }
    }

    void Renderer::CollectViewPasses(const Camera &cam)
    {
        const bool is_probe = IsRenderingProbe();
        const bool raytracing = !is_probe && _is_use_raytracing.load() && _raytrace_gi->IsActive() && _raytrace_gi->PrepareForView();
        if (!is_probe)
            _raytrace_gi->SetPipelineActive(raytracing);
        if (is_probe)
        {
            if (static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kLit))
            {
                _sky_pass->Setup(false);
                if (_rendering_data._shadow_set != nullptr)
                    _render_passes.emplace_back(_shadowcast_pass.get());
                _render_passes.emplace_back(_gbuffer_pass.get());
                _render_passes.emplace_back(_lighting_pass.get());
                _render_passes.emplace_back(_forward_pass.get());
            }
            if (cam._is_render_sky_box)
                _render_passes.emplace_back(_sky_pass.get());
        }
        else if (raytracing)
        {
            _render_passes.emplace_back(_gbuffer_pass.get());
            _render_passes.emplace_back(_motion_vector_pass.get());
            _render_passes.emplace_back(_coptdepth_pass.get());
            //_render_passes.emplace_back(_depth_only_pass.get());
        }
        else
        {
            if (static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kLit))
            {
                _sky_pass->Setup(false);
                if (_rendering_data._shadow_set != nullptr)
                    _render_passes.emplace_back(_shadowcast_pass.get());
                if (!_rendering_data._is_debug_voxel)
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
            if (_is_hiz_active)
                _render_passes.emplace_back(_hzb_pass.get());
            //_render_passes.emplace_back(_gui_pass.get());
            if (static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kWireframe))
            {
                _sky_pass->Setup(!(static_cast<u32>(_mode) & static_cast<u32>(EShadingMode::kLit)));
                _render_passes.emplace_back(_wireframe_pass.get());
            }
            if (cam._is_render_sky_box)
                _render_passes.emplace_back(_sky_pass.get());
        }
        if (cam._is_scene_camera)
            _render_passes.emplace_back(_gizmo_pass.get());
        if (cam._postprocess_enabled)
        {
            _render_passes.emplace_back(_copycolor_pass.get());
            _render_passes.emplace_back(_postprocess_stack.get());
        }
        for (const auto &entry: _features)
        {
            auto *feature = entry._feature;
            bool active = false;
            switch (entry._policy)
            {
                case EFeatureViewPolicy::kAnyView:
                    active = feature->IsActive();
                    break;
                case EFeatureViewPolicy::kRaster:
                    active = !is_probe && !raytracing && feature->IsActive();
                    break;
                case EFeatureViewPolicy::kPerspectiveRaster:
                    active = !is_probe && !raytracing && cam.Type() == ECameraType::kPerspective && feature->IsActive();
                    break;
                case EFeatureViewPolicy::kPathTracing:
                    active = raytracing;
                    break;
                case EFeatureViewPolicy::kOptionalPathTracing:
                    active = raytracing && feature->IsActive(false);
                    break;
            }
            if (active)
                feature->AddRenderPasses(*this, _rendering_data);
        }
        std::stable_sort(_render_passes.begin(), _render_passes.end(), [](RenderPass *a, RenderPass *b) -> bool
                         { return *a < *b; });
    }

    void Renderer::BindViewGlobals(const Camera &cam, const Scene &s)
    {
        _target_tex = g_pRenderTexturePool->Get(_rendering_data._camera_color_target_handle);
        Shader::SetGlobalBuffer("_RasterAreaLights", _rendering_data._raster_area_light_buffer);
        ComputeShader::SetGlobalBuffer("_RasterAreaLights", _rendering_data._raster_area_light_buffer);
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerScene, _cur_fs->GetSceneCB(s.HashCode()));
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _cur_fs->GetCameraCB(cam.RuntimeId()));
        Shader::SetGlobalTexture("_LTC_Lut1", ResourceMgr::Get().Get<Texture2D>("Runtime/ltc_lut1"));
        Shader::SetGlobalTexture("_LTC_Lut2", ResourceMgr::Get().Get<Texture2D>("Runtime/ltc_lut2"));
        ComputeShader::SetGlobalBuffer(RenderConstants::kCBufNamePerScene, _cur_fs->GetSceneCB(s.HashCode()));
        ComputeShader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _cur_fs->GetCameraCB(cam.RuntimeId()));
    }

    void Renderer::RecordViewGraph(const Scene &s)
    {
        _rendering_data._postprocess_input = nullptr;//taa关闭时，这个不赋值会导致bloom输入为空
        _environment_system.RecordRenderGraph(*_rd_graph, _rendering_data);
        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>();
            animation_system != nullptr)
            animation_system->RecordSkinningRenderGraph(*_rd_graph, _rendering_data);
        {
            for (auto *pass: _render_passes)
            {
                if (pass->IsActive())
                {
                    PROFILE_BLOCK_CPU(std::format("Record {}", pass->Name()).c_str())
                    pass->OnRecordRenderGraph(*_rd_graph, _rendering_data);
                }
            }
        }
        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>();
            animation_system != nullptr)
            _rd_graph->AddVertexBufferReads(animation_system->GetSkinningOutputHandles());
    }

    void Renderer::EndScene(const Scene &s)
    {
        _render_passes.clear();
        _rendering_data.Reset();
        _rd_graph->EndFrame();
        Gizmo::EndFrame();
    }
    void Renderer::FrameCleanup()
    {
    }

    void Renderer::SubmitTaskPass(RenderPass *task)
    {
        _p_task_render_passes.emplace_back(task);
    }
    void Renderer::RemoveTaskPass(RenderPass *task)
    {
        _p_task_render_passes.remove(task);
    }
    void Renderer::ResizeBuffer(u32 width, u32 height)
    {
        _resize_events.emplace(Vector2f{(f32) width, (f32) height});
    }
    void Renderer::RegisterEventBeforeTick(BeforeTickEvent e)
    {
        _events_before_tick.emplace_back(e);
    }
    void Renderer::RegisterEventAfterTick(AfterTickEvent e)
    {
        _events_after_tick.emplace_back(e);
    }
    //void Renderer::RegisterEventAfterTick(AfterTickEvent e)
    //{
    //	events_after_tick.emplace_back(e);
    //}
    //void Renderer::UnRegisterEventBeforeTick(BeforeTickEvent e)
    //{
    //	_events_before_tick.remove(e);
    //}
    //void Renderer::UnRegisterEventAfterTick(AfterTickEvent e)
    //{
    //	_events_after_tick.remove(e);
    //}

    void Renderer::PrepareSceneRenderData(const Scene &s)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.Scene")
        _environment_system.Update(s);
        _rendering_data._environment = &_environment_system.Runtime();
        _scene_preparation->Prepare(s, *_cur_fs, _rendering_data, _render_request, _p_context->GetFrameCount());
    }

    void Renderer::PrepareViews(const Scene &s, const Camera &cam)
    {
        PROFILE_BLOCK_CPU("RenderPrepare.BuildViews")
        for (auto &view : _view_data)
        {
            if (view._camera == &cam)
            {
                _active_view_data = &view;
                return;
            }
        }
        const u32 first_view_index = static_cast<u32>(_view_data.size());
        ViewRenderData main_view;
        main_view._camera = &cam;
        main_view._view_type = cam._is_scene_camera ? ERenderViewType::kCamera : ERenderViewType::kPreview;
        main_view._frame_index = g_pGfxContext->GetFrameCount();
        main_view._input._frustum = cam.GetViewFrustum();
        main_view._input._camera_position = cam.Position();
        main_view._input._layer_mask = cam._layer_mask;
        main_view._input._is_custom_vp = cam.IsCustomVP();
        _view_data.emplace_back(std::move(main_view));
        _active_view_data = &_view_data.back();
        DispatchViewCulls(s, first_view_index);
    }

    void Renderer::PrepareFrameViews(const Scene &s, const Vector<Camera *> &cameras)
    {
        if (cameras.empty())
            return;
        if (!_scene_preparation->IsPrepared())
        {
            _rendering_data._scene = &s;
            _rendering_data._postprocess_settings = ResolvePostprocessSettings(s);
            PrepareSceneRenderData(s);
        }
        if (!_view_data.empty())
            return;

        for (auto *camera : cameras)
        {
            if (camera == nullptr)
                continue;
            ViewRenderData view;
            view._camera = camera;
            view._view_type = camera->_is_scene_camera ? ERenderViewType::kCamera : ERenderViewType::kPreview;
            view._frame_index = g_pGfxContext->GetFrameCount();
            view._input._frustum = camera->GetViewFrustum();
            view._input._camera_position = camera->Position();
            view._input._layer_mask = camera->_layer_mask;
            view._input._is_custom_vp = camera->IsCustomVP();
            _view_data.emplace_back(std::move(view));
        }
        _active_view_data = _view_data.empty() ? nullptr : &_view_data.back();
        DispatchViewCulls(s, 0u);
    }

    void Renderer::DispatchViewCulls(const Scene &s, u32 first_view_index)
    {
        JobGroup cull_group;
        PROFILE_BLOCK_CPU("RenderPrepare.Cull")
        for (u32 view_index = first_view_index; view_index < _view_data.size(); ++view_index)
        {
            JobSystem::Get().Dispatch(cull_group, [this, &s, view_index]()
            {
                auto &view = _view_data[view_index];
                PROFILE_BLOCK_CPU("RenderPrepare.Cull.Main")
                Cull(_scene_preparation->Data(), view._input, view._cull_result);
                for (const auto &[queue, objects] : view._cull_result)
                {
                    (void)queue;
                    for (const auto &object : objects)
                    {
                        if ((object._flags & kPrimitiveSkinned) != 0u)
                            view._visible_skinned_primitives.emplace_back(object._primitive_index);
                    }
                }
            });
        }
        JobSystem::Get().Wait(cull_group);

        if (auto *animation_system = const_cast<Scene &>(s).GetRegister().GetSystem<ECS::AnimationSystem>(); animation_system != nullptr)
        {
            PROFILE_BLOCK_CPU("RenderPrepare.Skinning")
            for (auto &view : _view_data)
                animation_system->PrepareVisibleSkinning(view._cull_result);
        }
        _scene_preparation->RefreshScenePrimitiveVertexBuffers(_view_data);
    }


    void Renderer::PrepareCamera(const Camera &cam)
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
                     g_pGfxContext->GetFrameCount(), cam.HashCode(), static_cast<i32>(cam._anti_aliasing), jitter.x,
                     jitter.y, jitter.z, jitter.w, uv_delta.x, uv_delta.y, jittered_vp[2][0], jittered_vp[2][1],
                     no_jitter_vp[2][0], no_jitter_vp[2][1]);
        }
        //auto cam_hash = cam.HashCode();
        auto cam_cb_data = ConstantBuffer::As<CBufferPerCameraData>(_cur_fs->GetCameraCB(cam.RuntimeId()));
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
            (IsRenderingProbe() ? 0.0f : cam.GetAutoTextureMipBias()), -16.0f, 15.99f);
        cam_cb_data->_pre_exposure = std::isfinite(_rendering_data._pre_exposure) &&
                                     _rendering_data._pre_exposure > 0.0f
            ? _rendering_data._pre_exposure : 1.0f;
        cam_cb_data->_pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
        if (_rendering_data._rg_handles._pre_exposure_ev.IsValid())
        {
            RenderTexture *pre_exposure = _postprocess_stack->GetPreExposureTexture(cam);
            if (pre_exposure != nullptr)
            {
                const i32 texture_index = pre_exposure->GetBindlessSRVIndex();
                if (texture_index >= 0)
                    cam_cb_data->_pre_exposure_ev_texture_index = static_cast<u32>(texture_index);
            }
        }
        cam_cb_data->_RenderFeatureFlags = _render_request._feature_flags;
        ApplyShadowSetToCameraData(*cam_cb_data, _rendering_data._shadow_set);
        _rendering_data._cull_results = _active_view_data != nullptr ? &_active_view_data->_cull_result : nullptr;
        _rendering_data._camera = &cam;
        _rendering_data._p_per_camera_cbuf = _cur_fs->GetCameraCB(cam.RuntimeId());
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

    RenderTexture *Renderer::TargetTexture()
    {
        return _target_tex;
    }

    Vector<RDG::RenderGraphDebugSnapshot> Renderer::GetRenderGraphDebugSnapshots() const
    {
        return _rd_graph->GetDebugSnapshots();
    }

    void Renderer::SetDebugTexturePreviewRequest(u64 camera_runtime_id, String resource_name,
                                                 u32 pass_record_index, String pass_name, u32 pass_ordinal,
                                                 u32 access_index, bool is_output, u32 mip_level, u32 array_slice,
                                                 u32 display_mode, u32 exposure_index, u32 color_space_mode)
    {
        _texture_debugger->SetDebugTexturePreviewRequest(camera_runtime_id, std::move(resource_name),
            pass_record_index, std::move(pass_name), pass_ordinal, access_index, is_output, mip_level, array_slice,
            display_mode, exposure_index, color_space_mode);
    }

    Ref<RenderTexture> Renderer::GetDebugTexturePreview() const
    {
        return _texture_debugger->GetDebugTexturePreview();
    }

    void Renderer::SetDebugTexturePreviewFrozen(bool frozen)
    {
        _texture_debugger->SetDebugTexturePreviewFrozen(frozen);
    }

    bool Renderer::IsDebugTexturePreviewFrozen() const
    {
        return _texture_debugger->IsDebugTexturePreviewFrozen();
    }

    void Renderer::SetDebugTextureThumbnailRequests(u64 camera_runtime_id,
                                                     Vector<DebugTexturePreviewSelection> selections,
                                                     bool capture_all, bool realtime)
    {
        _texture_debugger->SetDebugTextureThumbnailRequests(camera_runtime_id, std::move(selections), capture_all, realtime);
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

    void Renderer::DoRender(const Camera &cam, const Scene &s, const RenderRequest &request,
                            const ShadowSet *shadow_set, bool render_shadow_maps,
                            RenderTexture *output_target, i32 output_view_index)
    {
        _render_request = request;
        _rendering_data._shadow_set = shadow_set;
        _rendering_data._render_shadow_maps = render_shadow_maps;
        {
            PROFILE_BLOCK_CPU("BeginScene")
            BeginScene(cam, s);
        }
            RenderTexture *final_target = output_target != nullptr ? output_target : _presentation_texture.get();
            if (final_target != nullptr)
            {
                const RDG::RGHandle source_handle = _rendering_data.FinalColorHandle();
                const RDG::RGHandle target_handle = _rd_graph->Import(final_target);
                RDG::RGHandle output_handle;
                const String final_blit_name = output_view_index >= 0
                    ? std::format("CubemapFinalBlit_Face{}", output_view_index % 10000 + 1)
                    : "FinalBlit";
                _rd_graph->AddPass(final_blit_name, RDG::PassDesc(), [source_handle, target_handle, &output_handle](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(source_handle);
                    output_handle = builder.Write(target_handle);
                }, [source_handle, target_handle, output_view_index,
                 point_sampling = cam.UpsamplingFilter() == EUpsamplingFilter::kPoint](RDG::RenderGraph &graph, CommandBuffer *cmd,
                                                                       const RenderingData &)
                {
                    auto *src = graph.Resolve<Texture>(source_handle);
                    auto *dst = graph.Resolve<RenderTexture>(target_handle);
                    if (src == nullptr || dst == nullptr)
                        return;
                    auto blit_material = ResourceMgr::Get().Get<Material>("Runtime/Material/Blit");
                    const u16 pass_index = point_sampling ? 1u : 0u;
                    if (output_view_index >= 0)
                        cmd->Blit(src, dst, 0, static_cast<u16>(output_view_index), blit_material, pass_index);
                    else
                        cmd->Blit(src, dst, blit_material, pass_index);
                });
                const RDG::RGHandle presentation_read_handle = output_handle;
                _rd_graph->AddPass("PreparePresentation", RDG::PassDesc(), [presentation_read_handle](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(presentation_read_handle, EResourceUsage::kReadSRV);
                }, [](RDG::RenderGraph &, CommandBuffer *, const RenderingData &) {});
                _target_tex = final_target;
            }
            _texture_debugger->Record(cam, *_rd_graph, *_p_context);
            _rd_graph->Execute(*_p_context, _rendering_data);
        EndScene(s);
    }

    void Renderer::CullShadowSet(const Scene &s, ShadowSet &shadow_set)
    {
        JobGroup cull_group;
        for (u32 view_index = 0u; view_index < shadow_set._views.size(); ++view_index)
        {
            JobSystem::Get().Dispatch(cull_group, [this, &shadow_set, view_index]()
            {
                ShadowView &view = shadow_set._views[view_index];
                ViewCullInput input;
                input._frustum = view._camera.GetViewFrustum();
                input._camera_position = view._camera.Position();
                input._layer_mask = view._camera._layer_mask;
                input._is_custom_vp = view._camera.IsCustomVP();
                Cull(_scene_preparation->Data(), input, view._cull_result);
            });
        }
        JobSystem::Get().Wait(cull_group);
        _scene_preparation->RefreshScenePrimitiveVertexBuffers(_view_data);
        (void)s;
    }

    void Renderer::Cull(const SceneRenderData &scene_data, const ViewCullInput &input, CullResult &output)
    {
        output.clear();
        if (scene_data._primitives == nullptr)
            return;
        const auto &vf = input._frustum;
        for (const ScenePrimitive &primitive : *scene_data._primitives)
        {
            if ((primitive._layer_mask & input._layer_mask) == 0u ||
                (!input._is_custom_vp && !ViewFrustum::Conatin(vf, primitive._world_bounds)) || primitive._material == nullptr)
                continue;
            const u32 queue_id = primitive._material->RenderQueue();
            output[queue_id].emplace_back(RenderableObjectData{primitive._primitive_index,
                Distance(primitive._world_bounds.Center(), input._camera_position), primitive._submesh_index, primitive._mesh,
                primitive._material, primitive._vertex_buffer, primitive._index_buffer, primitive._geometry_id,
                primitive._flags, primitive._entity_id});
        }
        for (auto &it: output)
        {
            auto &objs = it.second;
            const bool is_transparent = it.first >= Shader::kRenderQueueTransparent;
            std::sort(objs.begin(), objs.end(), [is_transparent](const RenderableObjectData &a, const RenderableObjectData &b)
            {
                return is_transparent ? a._distance_to_cam > b._distance_to_cam : a._distance_to_cam < b._distance_to_cam;
            });
        }
    }
    void Renderer::StableSort(Vector<RenderPass *> list)
    {
        for (int i = 0; i < list.size() - 1; i++)
        {
            for (int j = 0; j < list.size() - 1 - i; j++)
            {
                if (list[j] > list[j + 1])
                {
                    RenderPass *temp = list[j];
                    list[j] = list[j + 1];
                    list[j + 1] = temp;
                }
            }
        }
    }
}// namespace Ailu
