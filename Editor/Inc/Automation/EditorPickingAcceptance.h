#pragma once

#include "Render/PickPass.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Application.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Shader.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/TerrainComponents.h"
#include "Assets/AssetEditor.h"
#include "Terrain/TerrainAsset.h"
#include "Common/Selection.h"

#include <chrono>
#include <future>

namespace Ailu::Editor
{
    // Runs in the Editor batch runner, using the production PickFeature and actual GPU readbacks.
    class EditorPickingAcceptance final
    {
    public:
        explicit EditorPickingAcceptance(bool terrain_fixture = false)
            : _previous_current(Render::Camera::sCurrent), _previous_scene_camera(Render::Camera::sScene),
              _previous_main(Render::Camera::sMain), _renderer(Render::RenderPipeline::Get().GetRenderer()), _terrain_fixture(terrain_fixture)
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
                auto shader = AssetSystem::Get().LoadSnapshot<Render::Shader>(path);
                if (!shader)
                    return;
                _pick_shaders.push_back(std::move(shader));
            }
            _source = SceneManagement::SceneMgr::Get().Create("PickingSource");
            _destination = SceneManagement::SceneMgr::Get().Create("PickingDestination");
            if (_terrain_fixture)
            {
                TerrainData data;
                String error;
                auto terrain = MakeRef<TerrainAsset>("Picking terrain");
                if (!CreateFlatTerrain({129u, 129u}, {128.0f, 128.0f}, -3.0f, data, &error) || !terrain->SetData(std::move(data), &error))
                    return;
                const auto result = AssetSystem::Get().Authoring().CreateAndSave(
                    "project://Terrain/Picking-" + Guid::Generate().ToString() + ".alasset", terrain);
                if (!result._success)
                    return;
                _terrain_guid = result._guid;
                _source_entity = AddTerrain(*_source);
                _destination_entity = AddTerrain(*_destination);
            }
            else
            {
                _source_entity = _source->AddObject(mesh, material);
                _destination_entity = _destination->AddObject(mesh, material);
            }
            _camera.Name("PickingAcceptanceCamera");
            _camera.Position({0.0f, 0.0f, -5.0f});
            _camera.Rotation(Quaternion::Identity());
            if (_terrain_fixture)
            {
                _camera.Position({64.0f, 40.0f, 64.0f});
                _camera.Rotation(Quaternion::AngleAxis(90.0f, Vector3f::kRight));
            }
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
            if (!_pick || (_stage < 3u && _source_entity != _destination_entity) || _source->ID() == _destination->ID())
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
                        promise->set_value({entity, submesh, scene ? scene->ID() : 0u, Application::IsMainThread()});
                    });
                if (_stage == 1u)
                {
                    _pending_before_switch = _pending.wait_for(0ms) != std::future_status::ready;
                    SceneManagement::SceneMgr::Get().OpenTemporaryScene(_destination);
                }
                if (_terrain_fixture && _stage == 3u)
                {
                    _pending_before_delete = _pending.wait_for(0ms) != std::future_status::ready;
                    _destination->RemoveObject(_destination_entity);
                    _destination->FixedUpdate(1.0f / 60.0f);
                    // The allocator uses a FIFO of free indices; consume its bounded initial pool until the retired index is reused.
                    for (u32 attempt = 0u; attempt < 1024u && !_generation_reused; ++attempt)
                    {
                        _occluder = _destination->AddObject(Render::Mesh::s_cube.lock(), Render::Material::s_standard_defered_lit.lock());
                        _generation_reused = ECS::EntityIndex(_occluder) == ECS::EntityIndex(_destination_entity) && _occluder != _destination_entity;
                    }
                    auto *transform = _destination->GetRegister().GetComponent<ECS::TransformComponent>(_occluder);
                    transform->SetLocalPosition({64.0f, 10.0f, 64.0f});
                    transform->SetLocalScale({8.0f, 8.0f, 8.0f});
                    AddTerrain(*_destination);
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
                if (result._entity != _source_entity || result._scene_id != _source->ID())
                    error = "source positive control picked the wrong scene/entity";
            }
            else if (_stage == 1u)
            {
                if (!_pending_before_switch || result._scene_id != _destination->ID() || result._entity != ECS::kInvalidEntity)
                    error = "pending source readback was not rejected after switching to the destination scene";
            }
            else if (_stage == 2u && (result._entity != _destination_entity || result._scene_id != _destination->ID()))
                error = "destination positive control failed after the scene switch";
            else if (_terrain_fixture && _stage == 3u)
            {
                if (!_pending_before_delete || !_generation_reused || result._entity != ECS::kInvalidEntity)
                    error = "pending Terrain pick was not rejected after full entity generation reuse";
            }
            else if (_terrain_fixture && _stage == 4u)
            {
                if (result._entity != _occluder || result._scene_id != _destination->ID())
                    error = "ordinary Mesh did not occlude the Terrain in the GPU pick buffer";
            }
            else if (!_terrain_fixture && _stage == 3u && (result._entity != ECS::kInvalidEntity || result._scene_id != _destination->ID() ||
                                                           _destination->IsValidEntity(_destination_entity)))
                error = "picking retained the last geometry after its deletion";
            if (!error.empty())
                return true;
            if (_stage == 2u)
            {
                if (_terrain_fixture)
                    Selection::SetSelection(_destination_entity);
                else
                    _destination->RemoveObject(_destination_entity);
            }
            if (++_stage == (_terrain_fixture ? 5u : 4u))
            {
                details = std::format("source_pick=PASS pending_before_switch={} aliased_entity={} stale_pick=REJECTED destination_pick=PASS main_thread=PASS",
                                      _pending_before_switch, _source_entity);
                if (_terrain_fixture)
                    details += " terrain_gpu_pick=PASS generation_reuse=REJECTED mesh_occlusion=PASS";
                else
                    details += " delete_last_geometry=PASS empty_pick=PASS";
                return true;
            }
            _wait_until_frame = frame + 10u;
            return false;
        }

    private:
        ECS::Entity AddTerrain(SceneManagement::Scene &scene)
        {
            const auto entity = scene.AddObject("Picking terrain");
            scene.GetRegister().AddComponent<ECS::TerrainComponent>(entity)._terrain.SetGuid(_terrain_guid);
            scene.MarkStructureChanged();
            return entity;
        }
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
        bool _terrain_fixture = false;
        bool _pending_before_delete = false;
        bool _generation_reused = false;
        ECS::Entity _occluder = ECS::kInvalidEntity;
        Guid _terrain_guid;
    };
}
