#include "Render/RenderPipeline.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Framework/Common/JobSystem.h"
#include "Render/GraphicsContext.h"
#include "Render/StreamlineSR.h"
#include "Render/Material.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Application.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Profiler.h"
#include "Render/CommandBuffer.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "UI/GameUI.h"
#include "UI/UIRenderer.h"
#include "Render/FrameAllocator.h"
#include "pch.h"

//#ifdef _PIX_DEBUG
//#include "Ext/pix/Include/WinPixEventRuntime/pix3.h"
//#endif// _PIX_DEBUG

namespace Ailu::Render
{
    using SceneManagement::SceneMgr;
    
#pragma region FramePacket
    void ViewEntity::FormCamera(const Camera &cam, ViewEntity &entry)
    {
        entry._position = cam.Position();
        entry._layer_mask = cam._layer_mask;
        entry._frustum = cam.GetViewFrustum();
        entry._cam_hash = cam.RuntimeId();
        auto cam_cb_data = &entry._camera_data;
        const Vector2D<u32> render_size = cam.RenderSize();
        u32 pixel_width = render_size.x, pixel_height = render_size.y;
        cam_cb_data->_ScreenParams = Vector4f(1.0f / (f32) pixel_width, 1.0f / (f32) pixel_height, (f32) pixel_width, (f32) pixel_height);
        Camera::CalculateZBUfferAndProjParams(cam, cam_cb_data->_ZBufferParams, cam_cb_data->_ProjectionParams);
        cam_cb_data->_CameraPos = cam.Position();
        cam_cb_data->_MatrixV = cam.GetView();
        cam_cb_data->_MatrixP = cam.GetProj();
        cam_cb_data->_MatrixVP = cam.GetViewProjJittered();
        cam_cb_data->_MatrixVP_NoJitter = cam.GetViewProjNoJitter();
        cam_cb_data->_MatrixIVP = MatrixInverse(cam_cb_data->_MatrixVP);
        cam_cb_data->_MatrixVP_Pre = cam.GetPrevViewProj();
        auto &jitter = cam.GetJitter();
        cam_cb_data->_matrix_jitter_x = jitter.x;
        cam_cb_data->_matrix_jitter_y = jitter.y;
        cam_cb_data->_uv_jitter_x = jitter.z;
        cam_cb_data->_uv_jitter_y = jitter.w;
        cam.GetCornerInWorld(cam_cb_data->_LT, cam_cb_data->_LB, cam_cb_data->_RT, cam_cb_data->_RB);
    }
    void ViewEntity::PushRenderNode(const RenderNode &node)
    {
        _render_nodes[_render_node_count++ % RenderConstants::kMaxRenderObjectCount] = node;
    }
    void ViewEntity::SortRenderNode()
    {
        if (_render_node_count > 1)
        {
            std::sort(_render_nodes.begin(), _render_nodes.begin() + _render_node_count, [](const RenderNode &a, const RenderNode &b)
                      { return a._sqr_distance < b._sqr_distance; });
        }
    }
    void FramePacket::CopyCameraConstBuffer(const ViewEntity &view)
    {
        if (!_cam_cb.contains(view._cam_hash))
        {
            _cam_cb[view._cam_hash] = ConstantBuffer::Create(RenderConstants::kPerCameraDataSize, std::format("CameraCB_{}", view._cam_hash));
            LOG_INFO("Create CameraCB: {}", view._cam_hash);
        }
        memcpy(_cam_cb[view._cam_hash]->GetData(), &view._camera_data, RenderConstants::kPerCameraDataSize);
    }
    FramePacket::~FramePacket()
    {
    }
#pragma endregion

#pragma region RenderPipeline
    RenderPipeline::RenderPipeline()
    {
        Initialize();
    }
    void RenderPipeline::Initialize()
    {
        TIMER_BLOCK("RenderPipeline::Initialize()");
        _renderers.push_back(MakeScope<Renderer>());
        _renderers.back()->_p_cur_pipeline = this;
        Camera *current_camera = Camera::sCurrent != nullptr ? Camera::sCurrent : Camera::GetDefaultCamera();
        _cameras.emplace_back(current_camera);
        for (u32 frame_slot = 0u; frame_slot < _frame_res.size(); ++frame_slot)
            _frame_res[frame_slot].SetFrameSlot(frame_slot);
        _frame_res_manager = &FrameResourceManager::Get();
        _cur_frame_packet = nullptr;
        _cur_frame_res = nullptr;
    }
    void RenderPipeline::Destory()
    {
    }

    void RenderPipeline::Setup()
    {
        const u32 cur_slot = _frame_res_manager->GetActiveFrameSlot();
        const u32 prev_slot = _frame_res_manager->GetPreviousFrameSlot();
        _cur_frame_packet = &_frame_packets[cur_slot];
        _cur_frame_res = &_frame_res[cur_slot];
        //ProcessPendingRenderObjects();
        //{
        //    PROFILE_BLOCK_CPU(CollectView)
        //    CollectViews(*SceneMgr::Get().ActiveScene());
        //}
        // auto update_render_obj_job = JobSystem::Get().CreateJob("UpdateRenderObject",&RenderPipeline::UpdateRenderObject,this, 0u, (u32)_render_objs.size());
        // auto update_vis_obj_job = JobSystem::Get().CreateJob("UpdateVisibilityObject", &RenderPipeline::UpdateVisibilityObject, this, 0u, (u32)_visiblity_objs.size());
        // JobSystem::Get().AddDependency(update_render_obj_job,update_vis_obj_job);
        // JobSystem::Get().Dispatch(update_render_obj_job);
        _targets.clear();
        _cameras.clear();
        if (Application::Get().IsOffscreen() && Camera::sCurrent != nullptr)
        {
            if (auto *target = Application::Get().GetOffscreenTarget(); target != nullptr)
            {
                Camera::sCurrent->OutputSize(target->Width(), target->Height());
                Camera::sCurrent->TargetTexture(target);
            }
        }
        Camera *current_camera = Camera::sCurrent != nullptr ? Camera::sCurrent : Camera::GetDefaultCamera();
        _cameras.emplace_back(current_camera);
        if (_preview_camera != nullptr && _preview_target != nullptr)
        {
            const auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene != nullptr && (_is_preview_dirty || scene->ID() != _preview_scene_id ||
                                     scene->EditRevision() != _preview_edit_revision))
            {
                _preview_camera->TargetTexture(_preview_target);
                _cameras.emplace_back(_preview_camera);
            }
        }
        for (auto &r: _renderers)
            r->SetupFrameResource(&_frame_res[prev_slot], _cur_frame_res);
    }

    void RenderPipeline::SetPreviewCamera(Camera *camera, RenderTexture *target)
    {
        if (_preview_camera != camera || _preview_target != target)
            _is_preview_dirty = true;
        if (_preview_camera != nullptr && _preview_camera != camera)
            _preview_camera->TargetTexture(nullptr);
        _preview_camera = camera;
        _preview_target = target;
        if (_preview_camera != nullptr)
            _preview_camera->TargetTexture(_preview_target);
    }

    void RenderPipeline::Render()
    {
        if (Application::Get()._is_multi_thread_rendering.load() && NeedWaitForRenderThread() && Application::Get().GetFrameCount() > 0u)
        {
            Application::Get().WaitForRender();
            SetRenderThreadFramePending(false);
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        }
        else if (!Application::Get()._is_multi_thread_rendering.load() || !NeedWaitForRenderThread())
            SceneManagement::SceneMgr::Get().ReleaseRetiredRuntimeScene();
        GraphicsPipelineStateMgr::Get().TickRecipePrewarm();
        GpuResourceRegistry::Get().Sync(GraphicsContext::Get().GetFenceValueGPU());
        _frame_res_manager->NewFrame();
        Setup();
        for (auto *camera : _cameras)
            if (camera != nullptr)
            {
                SuperResolution::ResolveCamera(*camera);
                camera->PrepareRenderFrame(GraphicsContext::Get().GetFrameCount(), _renderers[0]->GetTextureMipBias());
            }
        const Scene &scene = *SceneManagement::SceneMgr::Get().ActiveScene();
        bool has_cubemap_camera = false;
        for (auto *camera : _cameras)
        {
            if (camera != nullptr && camera->TargetTexture() != nullptr &&
                camera->TargetTexture()->Dimension() == ETextureDimension::kCube)
            {
                has_cubemap_camera = true;
                break;
            }
        }
        if (!has_cubemap_camera)
            _renderers[0]->PrepareFrameViews(scene, _cameras);

        const bool render_ui = !Application::Get().IsOffscreen();
        const bool has_game_ui = render_ui && UI::GameUIService::Get() != nullptr && UI::GameUIService::Get()->HasWidgets();
        auto ui_cmd = render_ui ? CommandBufferPool::Get("UI") : nullptr;
        if (render_ui)
            UI::UIRenderer::Get()->Prepare();
        auto record_ui = [this, ui_cmd]() mutable
        {
            PROFILE_BLOCK_CPU("UIRender")
            // The window backbuffer is composited over the game output so the packaged Player and the
            // editor GameView show the same scene + HUD layer.
            auto *scene_color = _present_to_window
                                    ? (_game_view_output != nullptr ? _game_view_output.get()
                                                                    : (_targets.empty() ? nullptr : _targets.front()))
                                    : nullptr;
            auto *scene_target = _present_to_window
                ? RenderTexture::WindowBackBuffer(&Application::Get().GetWindow()) : nullptr;
            // Initialize windows while preserving the standalone scene beneath native UI.
            for (auto *backbuffer: RenderTexture::WindowBackBuffersSnapshot())
            {
                if (backbuffer == scene_target && scene_color != nullptr)
                    ui_cmd->Blit(scene_color, backbuffer);
                else
                {
                    ui_cmd->SetRenderTarget(backbuffer);
                    ui_cmd->ClearRenderTarget(Colors::kBlack);
                }
            }
            UI::UIRenderer::Get()->Record(ui_cmd.get(), scene_color, scene_target);
            const u64 capture_session = _window_capture_session.load();
            if (capture_session != 0u)
            {
                const auto status = ImageCaptureService::GetStatus(capture_session);
                if (status._state == EImageCaptureState::kPending || status._state == EImageCaptureState::kCapturing)
                {
                    auto *backbuffer = RenderTexture::WindowBackBuffer(&Application::Get().GetWindow());
                    ImageCaptureTextureDesc source;
                    source._debug_name = "MainWindowUI";
                    source._has_explicit_restore_state = true;
                    source._restore_state = EResourceState::kRenderTarget;
                    ImageCaptureService::TryCapture(capture_session, *ui_cmd, backbuffer, source);
                }
                else
                {
                    u64 expected_session = capture_session;
                    _window_capture_session.compare_exchange_strong(expected_session, 0u);
                }
            }
        };
        JobGroup ui_group;
        // The game HUD pass writes the game output target that the editor overlay samples in the same
        // frame, so both passes stay on the main recording thread whenever game UI is present.
        const bool is_parallel_ui_record = render_ui && !_present_to_window && _renderers[0]->_is_use_render_graph &&
                                           !has_game_ui;
        if (is_parallel_ui_record)
            JobSystem::Get().Dispatch(ui_group, [record_ui]() mutable { record_ui(); });

        for (auto cam: _cameras)
        {
            cam->SetRenderer(_renderers[0].get());
//#ifdef _PIX_DEBUG
//            PIXBeginEvent(cam->HashCode(), L"DeferedRenderer");
//            RenderSingleCamera(*cam, *_renderers[0].get());
//            PIXEndEvent();
//#else
//            RenderSingleCamera(*cam, *_renderers[0].get());
//#endif
            RenderSingleCamera(*cam, *_renderers[0].get(), scene);
            if (cam == _preview_camera)
            {
                _preview_scene_id = scene.ID();
                _preview_edit_revision = scene.EditRevision();
                _is_preview_dirty = false;
            }
            _targets.push_back(_renderers[0]->TargetTexture());
        }
        // Composite the display-linear scene into the LDR sRGB game surface, then draw game HUD widgets
        // on top. This pass must run after camera rendering and before the editor overlay pass samples it.
        if (has_game_ui)
        {
            auto *scene_target = _targets.empty() ? nullptr : _targets.front();
            auto *game_output = _game_view_output.get();
            if (scene_target != nullptr && game_output != nullptr &&
                game_output->Width() == scene_target->Width() && game_output->Height() == scene_target->Height())
            {
                PROFILE_BLOCK_CPU("GameUIComposite")
                auto game_ui_cmd = CommandBufferPool::Get("GameUI");
                game_ui_cmd->Blit(scene_target, game_output);
                // The game surface carries the scene image; UI drawing must load instead of clearing it.
                game_ui_cmd->SetRenderTargetLoadAction(game_output, ELoadStoreAction::kLoad);
                UI::GameUIService::Get()->RecordGameUI(game_ui_cmd.get());
                GraphicsContext::Get().ExecuteCommandBuffer(game_ui_cmd);
                CommandBufferPool::Release(game_ui_cmd);
            }
        }
        if (is_parallel_ui_record)
            JobSystem::Get().Wait(ui_group);
        else if (render_ui)
            record_ui();
        if (render_ui)
        {
            GraphicsContext::Get().ExecuteCommandBuffer(ui_cmd);
            CommandBufferPool::Release(ui_cmd);
        }
    }
    RenderTexture *RenderPipeline::GetTarget(u16 index)
    {
        if (index < _targets.size())
            return _targets[index];
        return nullptr;
    }

    RenderTexture *RenderPipeline::EnsureGameViewOutput(u16 width, u16 height)
    {
        if (width == 0u || height == 0u)
            return nullptr;
        if (_game_view_output != nullptr && _game_view_output->Width() == width &&
            _game_view_output->Height() == height)
            return _game_view_output.get();
        for (auto &texture: _game_view_output_cache)
        {
            if (texture->Width() == width && texture->Height() == height)
            {
                _game_view_output = texture;
                return _game_view_output.get();
            }
        }
        // kDefault without the linear flag is an sRGB surface: hardware encodes UI colors on write,
        // matching the swapchain composite path used by the packaged Player.
        auto texture = RenderTexture::Create(width, height, "GameViewOutput", ERenderTargetFormat::kDefault);
        if (texture == nullptr)
        {
            LOG_ERROR("RenderPipeline: failed to create the game view output surface {}x{}", width, height);
            return nullptr;
        }
        // The editor GameView keeps a raw texture pointer until its next Update; cached surfaces stay
        // alive so a resize cannot leave one frame referencing a destroyed texture.
        _game_view_output_cache.emplace_back(texture);
        _game_view_output = std::move(texture);
        return _game_view_output.get();
    }

    RenderTexture *RenderPipeline::GetGameViewTarget()
    {
        auto *service = UI::GameUIService::Get();
        if (service != nullptr && service->HasWidgets() && _game_view_output != nullptr)
            return _game_view_output.get();
        return GetTarget(0);
    }
    void RenderPipeline::RenderSingleCamera(const Camera &cam, Renderer &renderer, const Scene &scene)
    {
        renderer.Render(cam, scene);
    }
    void RenderPipeline::FrameCleanup()
    {
        g_pRenderTexturePool->RelesaeUnusedRT();
        for (auto &r: _renderers)
            r->FrameCleanup();
        if (_cur_frame_packet)
            _cur_frame_packet->ClearView();
        SetRenderThreadFramePending(true);
        _frame_res_manager->FrameCleanup();
    }
    void RenderPipeline::OnRenderObjectSubmeshCountChanged(u32 render_obj_id, u16 old_mesh_count, u32 new_mesh_count)
    {
        std::lock_guard<std::mutex> lock(_submesh_changed_lock);
        if (old_mesh_count < new_mesh_count)
        {
            for (u16 i = old_mesh_count; i < new_mesh_count; i++)
                _visiblity_objs.push_back(VisibilityObject(render_obj_id, i, new_mesh_count));
        }
        else
        {
            auto remove_start = std::remove_if(_visiblity_objs.begin(), _visiblity_objs.end(), [&](const VisibilityObject &obj) -> bool
                                               { return obj._submesh >= new_mesh_count; });
            _visiblity_objs.erase(remove_start, _visiblity_objs.end());
        }
        for (auto &it: _visiblity_objs)
        {
            if (it._render_obj_handle == render_obj_id)
                it._submesh_count = new_mesh_count;
        }
    }
    void RenderPipeline::UpdateRenderObject(u32 start, u32 end)
    {
        PROFILE_BLOCK_CPU("UpdateRenderObject")
        const auto &r = SceneMgr::Get().ActiveScene()->GetRegister();
        for (u32 i = start; i < end; i++)
        {
            auto &obj = _render_objs[i];
            const ECS::TransformComponent *transf = r.GetComponent<ECS::TransformComponent>(obj._game_obj_handle);
            obj._world_matrix = transf->GetWorldMatrix();
            if (!obj._is_dynamic)
                continue;
            Mesh *new_mesh = nullptr;
            if (obj._is_skin)
            {
                auto comp = r.GetComponent<ECS::CSkeletonMesh>(obj._game_obj_handle);
                new_mesh = comp->_p_mesh.get();
                obj._motion_type = comp->_motion_vector_type;
            }
            else
            {
                auto comp = r.GetComponent<ECS::StaticMeshComponent>(obj._game_obj_handle);
                new_mesh = comp->_p_mesh.get();
                obj._motion_type = comp->_motion_vector_type;
            }
            if (new_mesh != obj._mesh)
            {
                OnRenderObjectSubmeshCountChanged(obj._id, obj._mesh->SubmeshCount(), new_mesh->SubmeshCount());
            }
            obj._mesh = new_mesh;
            const Vector<Ref<Material>> &new_materisl = obj._is_skin ? r.GetComponent<ECS::CSkeletonMesh>(obj._game_obj_handle)->_p_mats 
                : r.GetComponent<ECS::StaticMeshComponent>(obj._game_obj_handle)->_p_mats;
            obj._materials.resize(new_materisl.size());
            for (u16 i = 0; i < new_materisl.size(); i++)
                obj._materials[i] = new_materisl[i] ? new_materisl[i].get() : nullptr;
        }
    }
    void RenderPipeline::UpdateVisibilityObject(u32 start, u32 end)
    {
        // PROFILE_BLOCK_CPU(UpdateVisibilityObject)
        // for (u32 i = start; i < end; i++)
        // {
        //     auto &obj = _visiblity_objs[i];
        //     const auto &render_obj = _render_objs[_render_obj_lut[obj._render_obj_handle]];
        //     const auto &raw_bound = render_obj._mesh->BoundBox();
        //     obj._bounding_box = raw_bound[obj._submesh + 1] * render_obj._world_matrix;
        // }
        // static Vector<WaitHandle> s_cull_task_handle(FramePacket::kMaxViewNum);
        // u32 cur_view_count = 0u;
        // for(u32 i = 0; i < _cur_frame_packet->GetViewNum(); ++i)
        // {
        //     auto& view = _cur_frame_packet->GetView(i);
        //     auto job = JobSystem::Get().CreateJob(std::format("CullView_{}",i), &RenderPipeline::CullView, this,view);
        //     //auto handle  = JobSystem::Get().Dispatch(job);
        //     //JobSystem::Get().Wait(handle);
        //     s_cull_task_handle[cur_view_count++] = std::move(JobSystem::Get().Dispatch(job));

        // }
        // for(u32 i = 0; i < _cur_frame_packet->GetViewNum(); ++i)
        // {
        //     JobSystem::Get().Wait(s_cull_task_handle[i]);
        // }
    }
    void RenderPipeline::OnAddRenderObject(ECS::Entity e)
    {
        _pending_add_render_objs.push(e);
    }
    void RenderPipeline::CollectViews(const Scene&s)
    {
        const auto &r = s.GetRegister();
        for (auto &cam: r.View<ECS::CCamera>())
        {
            auto &view_entry = _cur_frame_packet->FetchViewEntity();
            ViewEntity::FormCamera(cam._camera, view_entry);
            _cur_frame_packet->CopyCameraConstBuffer(view_entry);
        }
    }
    void RenderPipeline::ProcessPendingRenderObjects()
    {
        const auto &r = SceneMgr::Get().ActiveScene()->GetRegister();
        while (!_pending_add_render_objs.empty())
        {
            auto e = _pending_add_render_objs.front();
            _pending_add_render_objs.pop();
            if (auto comp = r.GetComponent<ECS::StaticMeshComponent>(e); comp != nullptr)
            {
                _render_objs.emplace_back(e, true, false, comp->_p_mesh ? comp->_p_mesh.get() : nullptr, comp->_p_mats);
            }
            else if (auto comp = r.GetComponent<ECS::CSkeletonMesh>(e); comp != nullptr)
            {
                auto p = &(comp->_p_mats);
                _render_objs.emplace_back(e, true, true, comp->_p_mesh ? comp->_p_mesh.get() : nullptr, comp->_p_mats);
            }
            _render_obj_lut[(u32)e] = (u32)(_render_objs.size() - 1);
            // std::sort(_render_objs.begin(),_render_objs.end());
            // _dynamic_obj_start_pos = (u32)std::distance(_render_objs.begin(),std::find(_render_objs.begin(),_render_objs.end(),
            //     [](const RenderObject& obj)->bool{return obj._is_dynamic;}));
            auto &obj = _render_objs.back();
            _visiblity_objs.emplace_back(obj._id, 0u, obj._mesh ? obj._mesh->SubmeshCount() : 0u);
        }
    }
    void RenderPipeline::CullView(ViewEntity &view_entity)
    {
        PROFILE_BLOCK_CPU(std::format("CullView_{}",view_entity._cam_hash))
        const auto &cam_vf = view_entity._frustum;
        for (auto &vis_obj: _visiblity_objs)
        {
            if (ViewFrustum::Conatin(cam_vf, vis_obj._bounding_box) && vis_obj._layer_mask & view_entity._layer_mask)
            {
                if (RenderObject *render_obj = GetRenderObject(vis_obj._render_obj_handle); render_obj != nullptr)
                {
                    RenderNode node;
                    node._game_obj_handle = (u32)GetRenderObject(vis_obj._render_obj_handle)->_game_obj_handle;
                    node._sqr_distance = SqrMagnitude(render_obj->_world_pos - view_entity._position);
                    node._render_obj_handle = vis_obj._render_obj_handle;
                    node._submesh = vis_obj._submesh;
                    node._mesh = render_obj->_mesh;
                    if (vis_obj._submesh >= render_obj->_materials.size() ||
                        render_obj->_materials[vis_obj._submesh] == nullptr)
                        continue;
                    node._mat = render_obj->_materials[vis_obj._submesh];
                    view_entity.PushRenderNode(node);
                }
            }
        }
        view_entity.SortRenderNode();
    }
    RenderObject *RenderPipeline::GetRenderObject(u32 render_obj_handle)
    {
        if (_render_obj_lut.contains(render_obj_handle))
            return &_render_objs[_render_obj_lut[render_obj_handle]];
        return nullptr;
    }

#pragma endregion

}// namespace Ailu
