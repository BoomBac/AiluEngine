#pragma once

#include "Render/PickPass.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Application.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderPipeline.h"
#include "Render/Shader.h"
#include "Scene/Scene.h"

#include <chrono>
#include <future>

namespace Ailu::Editor
{
    // Runs in the Editor batch runner, using the production PickFeature and actual GPU readbacks.
    class EditorPickingAcceptance final
    {
    public:
        EditorPickingAcceptance()
            : _previous_current(Render::Camera::sCurrent), _previous_scene_camera(Render::Camera::sScene),
              _previous_main(Render::Camera::sMain), _renderer(Render::RenderPipeline::Get().GetRenderer())
        {
            auto mesh = Render::Mesh::s_cube.lock();
            auto material = Render::Material::s_standard_defered_lit.lock();
            if (!mesh || !material || !_renderer)
                return;
            // Load the production picking shaders before registering a dynamically created feature.
            for (const char *path: {"Shaders/hlsl/pick_buffer.alasset", "Shaders/hlsl/select_buffer.alasset",
                                    "Shaders/hlsl/sprite_pick_buffer.alasset", "Shaders/hlsl/sprite_select_buffer.alasset",
                                    "Shaders/hlsl/editor_outline.alasset"})
            {
                auto shader = ResourceMgr::Get().Load<Render::Shader>(path);
                if (!shader)
                    return;
                _pick_shaders.push_back(std::move(shader));
            }
            _source = SceneManagement::SceneMgr::Get().Create("PickingSource");
            _destination = SceneManagement::SceneMgr::Get().Create("PickingDestination");
            _source_entity = _source->AddObject(mesh, material);
            _destination_entity = _destination->AddObject(mesh, material);
            _camera.Name("PickingAcceptanceCamera");
            _camera.Position({0.0f, 0.0f, -5.0f});
            _camera.Rotation(Quaternion::Identity());
            _camera.Near(0.1f);
            _camera.Far(100.0f);
            _camera.OutputSize(256u, 256u);
            _camera.Aspect(1.0f);
            _camera._is_scene_camera = true;
            _camera._layer_mask = static_cast<u32>(-1);
            _camera.RecalculateMatrix(true);
            Render::Camera::sScene = &_camera;
            SceneManagement::SceneMgr::Get().OpenTemporaryScene(_source);
            _pick = MakeScope<Render::PickFeature>();
            _pick->SetActive(true);
            _wait_until_frame = Render::GraphicsContext::Get().GetFrameCount() + 30u;
        }

        ~EditorPickingAcceptance()
        {
            if (!_pick)
                return;
            // Batch Tick runs after the previous render-thread boundary, before preparing this frame.
            Render::GraphicsContext::Get().WaitForGpu();
            if (_registered)
                _renderer->RemoveFeature(_pick.get());
            SceneManagement::SceneMgr::Get().CloseTemporaryScene();
            Render::Camera::sScene = _previous_scene_camera;
            Render::Camera::sCurrent = _previous_current;
            Render::Camera::sMain = _previous_main;
        }

        bool Tick(String &error, String &details)
        {
            using namespace std::chrono_literals;
            if (!_pick || _source_entity != _destination_entity || _source->HashCode() == _destination->HashCode())
            {
                error = "fixture requires ready resources, distinct scenes and identical entity handles";
                return true;
            }
            const auto frame = Render::GraphicsContext::Get().GetFrameCount();
            if (frame < _wait_until_frame)
                return false;
            if (!_registered)
            {
                _renderer->AddFeature(_pick.get());
                _registered = true;
                _wait_until_frame = frame + 10u;
                return false;
            }
            if (!_pending.valid())
            {
                auto promise = std::make_shared<std::promise<PickResult>>();
                _pending = promise->get_future();
                const auto size = _camera.RenderSize();
                _pick->GetPickID(static_cast<u16>(size.x / 2u), static_cast<u16>(size.y / 2u),
                    [promise](ECS::Entity entity, u32 submesh)
                    {
                        auto *scene = SceneManagement::SceneMgr::Get().ActiveScene();
                        promise->set_value({entity, submesh, scene ? scene->HashCode() : 0u, Application::IsMainThread()});
                    });
                if (_stage == 1u)
                {
                    _pending_before_switch = _pending.wait_for(0ms) != std::future_status::ready;
                    SceneManagement::SceneMgr::Get().OpenTemporaryScene(_destination);
                }
                return false;
            }
            if (_pending.wait_for(0ms) != std::future_status::ready)
                return false;
            const auto result = _pending.get();
            if (!result._on_main_thread)
            {
                error = "Picking completion ran outside the main thread";
                return true;
            }
            if (_stage == 0u)
            {
                // First-use shader/mesh readiness can skip draws. Only arm the race after a valid positive control.
                if (result._entity == ECS::kInvalidEntity)
                {
                    _wait_until_frame = frame + 10u;
                    return false;
                }
                if (result._entity != _source_entity || result._scene_id != _source->HashCode())
                    error = "source positive control picked the wrong scene/entity";
            }
            else if (_stage == 1u)
            {
                if (!_pending_before_switch || result._scene_id != _destination->HashCode() || result._entity != ECS::kInvalidEntity)
                    error = "pending source readback was not rejected after switching to the destination scene";
            }
            else if (result._entity != _destination_entity || result._scene_id != _destination->HashCode())
                error = "destination positive control failed after the scene switch";
            if (!error.empty())
                return true;
            if (++_stage == 3u)
            {
                details = std::format("source_pick=PASS pending_before_switch={} aliased_entity={} stale_pick=REJECTED destination_pick=PASS main_thread=PASS",
                                      _pending_before_switch, _source_entity);
                return true;
            }
            _wait_until_frame = frame + 10u;
            return false;
        }

    private:
        struct PickResult
        {
            ECS::Entity _entity;
            u32 _submesh;
            u64 _scene_id;
            bool _on_main_thread;
        };
        Render::Camera *_previous_current;
        Render::Camera *_previous_scene_camera;
        Render::Camera *_previous_main;
        Render::Renderer *_renderer;
        Render::Camera _camera;
        Ref<SceneManagement::Scene> _source;
        Ref<SceneManagement::Scene> _destination;
        Scope<Render::PickFeature> _pick;
        Vector<Ref<Render::Shader>> _pick_shaders;
        std::future<PickResult> _pending;
        ECS::Entity _source_entity = ECS::kInvalidEntity;
        ECS::Entity _destination_entity = ECS::kInvalidEntity;
        u64 _wait_until_frame = 0u;
        u32 _stage = 0u;
        bool _pending_before_switch = false;
        bool _registered = false;
    };
}
