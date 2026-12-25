#include "Render/Features/CommonPasses.h"
#include "Framework/Common/Log.h"
#include "Render/Shader.h"
#include "Render/RenderingData.h"
#include "Render/EnvironmentRuntimeData.h"
#include "Render/RenderDefaults.h"
#include "Framework/Common/EngineRuntime.h"
#include "Render/PickPass.h"
#include "Render/SceneDrawSubmission.h"
#include "Common/Selection.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Profiler.h"
#include "Render/CommandBuffer.h"
#include "Render/Mesh.h"
#include "Render/Camera.h"
#include "Render/Texture.h"
#include "Render/ShaderInterop.h"
#include <Framework/Common/AssetSystem.h>
#include <Render/Gizmo.h>
#include <Render/GraphicsContext.h>
#include <Render/Material.h>
#include <Render/Renderer.h>
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Terrain/TerrainRenderer.h"
#include "Render/2D/Sprite.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Geometry.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Components/SpriteComponents.h"

#include <algorithm>
#include <cmath>

namespace Ailu
{
    using namespace Editor;
    namespace Render
    {
        using SceneManagement::SceneMgr;

        namespace
        {
            void DrawPhysicsCollider(ECS::Register &registry, ECS::Entity entity, const RenderPassContext &rendering_data)
            {
                if (!registry.IsAlive(entity) || !registry.HasComponent<ECS::CCollider>(entity)) return;
                auto *physics = registry.GetSystem<ECS::Physics3DSystem>();
                Physics3DBodyDesc applied;
                if (!physics || !physics->ReadBodyDescription(entity, applied))
                {
                    // A rejected/disabled body has no collision shape. Show a diagnostic cross, never a plausible primitive.
                    const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
                    if (!transform) return;
                    const auto position = transform->GetPosition();
                    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) return;
                    if (!rendering_data._view._camera) return;
                    const auto clip = TransformVector(rendering_data._view._camera->GetViewProjNoJitter(), Vector4f(position, 1.0f));
                    if (!std::isfinite(clip.w) || clip.w <= 0 || std::abs(clip.x) > clip.w || std::abs(clip.y) > clip.w) return;
                    const Vector2f point((0.5f + clip.x / clip.w * 0.5f) * rendering_data._view._width,
                                         (0.5f + clip.y / clip.w * 0.5f) * rendering_data._view._height);
                    // Gizmo's orthographic screen camera uses a bottom-left origin (top=height, bottom=0).
                    // Screen-space Gizmo lines keep a real failure marker visible through the entity's visual mesh.
                    const Vector2f first(7, 7), second(7, -7);
                    Gizmo::DrawLine(point - first, point + first, Colors::kRed);
                    Gizmo::DrawLine(point - second, point + second, Colors::kRed);
                    return;
                }
                // Use actual collision pose rather than the render-interpolated mesh pose. This also works while paused.
                const auto &rotation = applied._pose._rotation;
                const auto center = applied._pose._position + rotation * applied._center;
                const auto color = applied._is_trigger ? Colors::kCyan : Colors::kGreen;
                const Vector3f axes[3] = {rotation * Vector3f::kRight, rotation * Vector3f::kUp, rotation * Vector3f::kForward};
                if (applied._shape == EPhysics3DShape::kBox)
                {
                    OBB box;
                    box._center = center;
                    box._half_axis_length = applied._half_extents;
                    for (u32 axis = 0; axis != 3; ++axis) box._local_axis[axis] = axes[axis];
                    Gizmo::DrawOBB(box, color);
                }
                else if (applied._shape == EPhysics3DShape::kSphere || applied._cylinder_half_height == 0)
                {
                    Sphere sphere;
                    sphere._center = center;
                    sphere._radius = applied._radius;
                    Gizmo::DrawSphere(sphere, color);
                }
                else if (applied._shape == EPhysics3DShape::kCapsule)
                {
                    const auto half_segment = axes[static_cast<u32>(applied._capsule_axis)] * applied._cylinder_half_height;
                    Capsule capsule;
                    capsule._top = center + half_segment;
                    capsule._bottom = center - half_segment;
                    capsule._height = applied._cylinder_half_height * 2;
                    capsule._radius = applied._radius;
                    Gizmo::DrawCapsule(capsule, color);
                }
                Gizmo::DrawLine(applied._pose._position, center, color);
                for (const auto &axis : axes) Gizmo::DrawLine(center - axis * 0.08f, center + axis * 0.08f, color);
            }

            const ScenePrimitive *FindScenePrimitive(const RenderPassContext &rendering_data, ECS::Entity entity, u16 submesh_index)
            {
                if (rendering_data._scene_data._scene_primitives == nullptr)
                    return nullptr;
                const auto &primitives = *rendering_data._scene_data._scene_primitives;
                const auto it = std::find_if(primitives.begin(), primitives.end(), [entity, submesh_index](const ScenePrimitive &primitive)
                {
                    return primitive._entity_id == static_cast<u32>(entity) && primitive._submesh_index == submesh_index;
                });
                return it != primitives.end() ? &*it : nullptr;
            }

            void DrawSelectedScenePrimitive(CommandBuffer *cmd, const RenderPassContext &rendering_data, ECS::Entity entity,
                                            u16 submesh_index, Material *material)
            {
                const auto *primitive = FindScenePrimitive(rendering_data, entity, submesh_index);
                if (primitive == nullptr || primitive->_vertex_buffer == nullptr || primitive->_index_buffer == nullptr)
                    return;
                const CBufferPrimitiveDrawData draw_data{primitive->_primitive_index};
                cmd->DrawSceneMesh(primitive->_vertex_buffer, primitive->_index_buffer, material, submesh_index, 0u,
                                   draw_data, 1u);
                cmd->DrawSceneMesh(primitive->_vertex_buffer, primitive->_index_buffer, material, submesh_index, 1u,
                                   draw_data, 1u);
            }

            Texture *GetEnvironmentPreviewTexture(const ECS::EnvironmentComponent &component,
                                                   const EnvironmentRuntimeData &environment)
            {
                switch (component._src_type)
                {
                case 0:
                    return environment._sky_cubemap.get();
                case 1:
                    return environment._diffuse_irradiance.get();
                case 2:
                    return environment._specular_prefilter.get();
                default:
                    return nullptr;
                }
            }

            void SetupEnvironmentPreviewMaterial(Material *material, const ECS::EnvironmentComponent &component,
                                                 const EnvironmentRuntimeData &environment)
            {
                if (material == nullptr)
                    return;
                Texture *source = GetEnvironmentPreviewTexture(component, environment);
                if (source == nullptr)
                    return;
                if (component._src_type == 2)
                    material->EnableKeyword("DEBUG_REFLECT");
                else
                    material->DisableKeyword("DEBUG_REFLECT");
                const f32 max_mipmap = source->MipmapLevel() > 0u ? static_cast<f32>(source->MipmapLevel() - 1u) : 0.0f;
                material->SetTexture("_SrcCubeMap", source);
                material->SetFloat("_mipmap", std::clamp(component._mipmap, 0.0f, max_mipmap));
            }
        }

        PickPass::PickPass() : RenderPass("PickPass")
        {
            _pick_gen = MakeScope<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/pick_buffer.alasset").ResolveMutableSnapshot().get(),
                                            "Runtime/PickGen");
            _select_gen = MakeScope<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/select_buffer.alasset").ResolveMutableSnapshot().get(),
                                              "Runtime/SelectGen");
            _sprite_pick_gen = MakeScope<Material>(
                    AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/sprite_pick_buffer.alasset").ResolveMutableSnapshot().get(), "Runtime/SpritePickGen");
            _sprite_select_gen =
                    MakeScope<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/sprite_select_buffer.alasset").ResolveMutableSnapshot().get(),
                                        "Runtime/SpriteSelectGen");
            _editor_outline = MakeScope<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/editor_outline.alasset").ResolveMutableSnapshot().get(),
                                                  "Runtime/EditorOutline");
            _sprite_batcher = MakeScope<SpriteBatcher>();
            _sprite_batcher->Initialize();
            _event = static_cast<ERenderPassEvent>(static_cast<u16>(ERenderPassEvent::kAfterPostprocess) - 1u);//before gizmo pass
        }
        PickPass::~PickPass()
        {
        }
        void PickPass::Setup(RenderTexture *pick_buf, RenderTexture *pick_buf_depth)
        {
            _color = pick_buf;
            _depth = pick_buf_depth;
        }

        void PickPass::CollectSprites(const SceneManagement::Scene &scene, const Camera &camera, bool selected_only)
        {
            _sprite_render_data.clear();
            auto &registry = scene.GetRegister();
            u64 entity_index = 0u;
            for (auto &sprite_renderer : registry.View<ECS::SpriteRendererComponent>())
            {
                const ECS::Entity entity = registry.GetEntity<ECS::SpriteRendererComponent>(entity_index);
                const auto *transform = registry.GetComponent<ECS::SpriteRendererComponent, ECS::TransformComponent>(entity_index);
                ++entity_index;
                if (!scene.IsEntityEnabled(entity) || !registry.IsComponentEnabled<ECS::SpriteRendererComponent>(entity) ||
                    !transform || !sprite_renderer._visible)
                    continue;
                if (selected_only && std::find(Selection::SelectedEntities().begin(), Selection::SelectedEntities().end(), entity) ==
                                         Selection::SelectedEntities().end())
                    continue;
                const auto sprite_snapshot = sprite_renderer.SpriteSnapshot();
                const auto texture_snapshot = sprite_snapshot ? sprite_snapshot->Texture() : nullptr;
                auto *texture = texture_snapshot.get();
                if (!texture)
                    continue;

                SpriteRenderData data;
                data._local_to_world = transform->GetWorldMatrix();
                data._uv_rect = sprite_snapshot->_uv_rect;
                data._color = sprite_renderer._color;
                data._size = sprite_snapshot->GetRenderSize();
                data._pivot = sprite_snapshot->_pivot;
                data._texture = texture;
                data._sprite_snapshot = sprite_snapshot;
                data._texture_snapshot = texture_snapshot;
                data._material_snapshot = sprite_renderer.MaterialSnapshot();
                data._sorting_layer = sprite_renderer._sorting_layer;
                data._order_in_layer = sprite_renderer._order_in_layer;
                data._blend_mode = sprite_renderer._blend_mode;
                data._flip_x = sprite_renderer._flip_x;
                data._flip_y = sprite_renderer._flip_y;
                data._entity_id = static_cast<u32>(entity);
                data._distance_to_camera = Magnitude(transform->GetPosition() - camera.Position());
                _sprite_render_data.emplace_back(std::move(data));
            }
            std::stable_sort(_sprite_render_data.begin(), _sprite_render_data.end(),
                             [](const SpriteRenderData &lhs, const SpriteRenderData &rhs)
                             {
                                 if (lhs._sorting_layer != rhs._sorting_layer)
                                     return lhs._sorting_layer < rhs._sorting_layer;
                                 if (lhs._order_in_layer != rhs._order_in_layer)
                                     return lhs._order_in_layer < rhs._order_in_layer;
                                 return lhs._entity_id < rhs._entity_id;
                             });
            _sprite_batcher->Build(_sprite_render_data);
        }

        void PickPass::RecordSpritePick(CommandBuffer *cmd, const RenderPassContext &rendering_data)
        {
            if (!rendering_data._scene_data._scene || !rendering_data._view._camera)
                return;
            CollectSprites(*rendering_data._scene_data._scene, *rendering_data._view._camera, false);
            _sprite_batcher->RenderWithMaterial(cmd, _sprite_pick_gen.get());
        }

        void PickPass::RecordSpriteSelection(CommandBuffer *cmd, const RenderPassContext &rendering_data)
        {
            if (!rendering_data._scene_data._scene || !rendering_data._view._camera)
                return;
            CollectSprites(*rendering_data._scene_data._scene, *rendering_data._view._camera, true);
            _sprite_batcher->RenderWithMaterial(cmd, _sprite_select_gen.get());
        }
        void PickPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &rendering_data)
        {
            // Selection and physics debug state belong to the active Editor scene. Never interpret their entity IDs in another View's scene.
            if (rendering_data._scene_data._scene == nullptr || rendering_data._scene_data._scene != SceneMgr::Get().ActiveScene())
                return;
            auto mat_point_light = _billboard_materials._point_light;
            auto mat_directional_light = _billboard_materials._directional_light;
            auto mat_spot_light = _billboard_materials._spot_light;
            auto mat_area_light = _billboard_materials._area_light;
            auto mat_camera = _billboard_materials._camera;
            auto mat_lightprobe = _billboard_materials._light_probe;
            const auto read_sprite_resources = [this](RDG::RenderGraphBuilder &builder)
            {
                if (auto *instance_buffer = _sprite_batcher->InstanceBuffer(); instance_buffer != nullptr)
                    builder.Read(builder.Import(instance_buffer));
            };
            const auto read_light_probe_resources = [](RDG::RenderGraphBuilder &builder)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                if (scene == nullptr)
                    return;
                auto &registry = scene->GetRegister();
                for (auto &probe: registry.View<ECS::CLightProbe>())
                {
                    Texture *source = nullptr;
                    switch (probe._src_type)
                    {
                    case 0:
                        source = probe._cubemap.get();
                        break;
                    case 1:
                        source = probe._pass != nullptr ? probe._pass->_radiance_map.get() : nullptr;
                        break;
                    case 2:
                        source = probe._pass != nullptr ? probe._pass->_prefilter_cubemap.get() : nullptr;
                        break;
                    default:
                        break;
                    }
                    if (source != nullptr)
                        builder.Read(builder.Import(source));
                }
            };
            const auto read_environment_resources = [&rendering_data](RDG::RenderGraphBuilder &builder)
            {
                if (rendering_data._scene_data._environment == nullptr)
                    return;
                builder.Read(rendering_data._rg_handles._environment_sky);
                builder.Read(rendering_data._rg_handles._environment_diffuse);
                builder.Read(rendering_data._rg_handles._environment_specular);
            };
            if (rendering_data._scene_data._scene != nullptr && rendering_data._view._camera != nullptr)
                CollectSprites(*rendering_data._scene_data._scene, *rendering_data._view._camera, false);
            graph.AddPass("PickBuffer", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                            {
                                     _color_handle = builder.Import(_color);
                                     _depth_handle = builder.Import(_depth);
                                     _color_handle = builder.Write(_color_handle);
                                     _depth_handle = builder.Write(_depth_handle,EResourceUsage::kDSV);
                                     builder.Read(rendering_data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                                     builder.Read(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                                     rendering_data.FinalColorHandle() = builder.Write(rendering_data.FinalColorHandle());
                                     rendering_data.FinalDepthHandle() = builder.Write(rendering_data.FinalDepthHandle(),
                                                                                             EResourceUsage::kDSV);
                                     read_sprite_resources(builder);
                                     read_light_probe_resources(builder);
                                     read_environment_resources(builder);
                }, [this, mat_point_light, mat_directional_light, mat_spot_light, mat_area_light, mat_camera, mat_lightprobe]
                (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                {
                ECS::Register &r = SceneMgr::Get().ActiveScene()->GetRegister();
                cmd->SetRenderTargetLoadAction(rendering_data.FinalColorHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTargetLoadAction(rendering_data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                cmd->SetRenderTarget(rendering_data.FinalColorHandle(),
                                     rendering_data.FinalDepthHandle());
                if (auto &selected = Editor::Selection::SelectedEntities(); selected.size() > 0)
                {
                    for (auto entity: selected)
                    {
                        const auto t = r.GetComponent<ECS::TransformComponent>(entity);
                        if (auto comp = r.GetComponent<ECS::LightComponent>(entity); comp != nullptr)
                        {
                            DrawLightGizmo(*t, *comp);
                            continue;
                        }
                        else if (auto comp = r.GetComponent<ECS::CLightProbe>(entity); comp != nullptr)
                        {
                            //Gizmo::DrawCube(t._position, comp->_size);
                            Vector3f ext = Vector3f(comp->_size) * 0.5f;
                            Gizmo::DrawAABB(t->_position - ext, t->_position + ext);
                            cmd->DrawMesh(Mesh::s_sphere.lock().get(), comp->_debug_material, t->GetWorldMatrix(), 0, 0, 1);
                        }
                        else if (auto comp = r.GetComponent<ECS::EnvironmentComponent>(entity); comp != nullptr &&
                                 rendering_data._scene_data._environment != nullptr)
                        {
                            SetupEnvironmentPreviewMaterial(rendering_data._scene_data._environment->_debug_material, *comp,
                                                             *rendering_data._scene_data._environment);
                            if (rendering_data._scene_data._environment->_debug_material != nullptr &&
                                GetEnvironmentPreviewTexture(*comp, *rendering_data._scene_data._environment) != nullptr)
                                cmd->DrawMesh(Mesh::s_sphere.lock().get(), rendering_data._scene_data._environment->_debug_material,
                                              t->GetWorldMatrix(), 0, 0, 1);
                        }
                        else if (auto comp = r.GetComponent<ECS::CCamera>(entity); comp != nullptr)
                        {
                            Camera::DrawGizmo(&comp->_camera, Colors::kWhite);
                        }
                    }
                }
                cmd->SetRenderTarget(_color_handle, _depth_handle);
                for (const auto &[queue, objects] : *rendering_data._view._cull_results)
                {
                    Vector<QueuedDrawItem> draw_items;
                    draw_items.reserve(objects.size());
                    Array<QueuedDrawItem, 64u> geometry_templates{};
                    for (const auto &object : objects)
                    {
                        auto &cached = geometry_templates[object._geometry_id % geometry_templates.size()];
                        const auto &command = cached._command;
                        const bool cache_hit = object._geometry_id != 0u && command._material == _pick_gen.get() &&
                            command._geometry_id == object._geometry_id && command._vertex_buffer == object._vertex_buffer &&
                            command._index_buffer == object._index_buffer && command._submesh_index == object._submesh_index;
                        if (!cache_hit)
                        {
                            cached = MakeQueuedDrawItem(queue, object, _pick_gen.get(), 0u, false, UINT32_MAX, 0u);
                        }
                        auto item = cached;
                        item._submission_cache_hit |= cache_hit;
                        item._primitive_draw_data._primitive_base = object._primitive_index;
                        item._view_depth = object._distance_to_cam;
                        draw_items.push_back(item);
                    }
                    // Equal-depth picking is order-sensitive: only adjacent compatible objects may share a draw.
                    EmitQueuedDraws(cmd, draw_items, EDrawSortPolicy::kSubmissionOrder);
                }
                RecordSpritePick(cmd, rendering_data);
                u16 entity_index = 0;
                for (auto &light_comp: r.View<ECS::LightComponent>())
                {
                    const auto &t = r.GetComponent<ECS::LightComponent, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->GetPosition();
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::LightComponent>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    switch (light_comp._type)
                    {
                        case ECS::ELightType::kDirectional:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_directional_light.get(), obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kPoint:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_point_light.get(), obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kSpot:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_spot_light.get(), obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kArea:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_area_light.get(), obj_data, 0, 1, 1);
                        }
                        break;
                    }
                    ++entity_index;
                }
                entity_index = 0;
                for (auto &light_comp: SceneMgr::Get().ActiveScene()->GetRegister().View<ECS::CLightProbe>())
                {
                    const auto &t = r.GetComponent<ECS::CLightProbe, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->GetPosition();
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::CLightProbe>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_lightprobe.get(), obj_data, 0, 1, 1);
                }
                entity_index = 0;
                for (auto &light_comp: SceneMgr::Get().ActiveScene()->GetRegister().View<ECS::CCamera>())
                {
                    const auto &t = SceneMgr::Get().ActiveScene()->GetRegister().GetComponent<ECS::CCamera, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->GetPosition();
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::CCamera>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_camera.get(), obj_data, 0, 1, 1);
                    ++entity_index;
                }
            });
            if (rendering_data._view._terrain_renderer != nullptr)
                rendering_data._view._terrain_renderer->RecordPicking(graph, rendering_data, _color, _depth);
            // Setup assigns handles after executor captures are constructed; shared ownership keeps this Graph's handles alive through recording.
            auto outline_handles = std::make_shared<std::pair<RDG::RGHandle, RDG::RGHandle>>();
            auto &select_buf = outline_handles->first;
            auto &select_buf_blur = outline_handles->second;
            if (Selection::SelectedEntities().size() == 0)
                return;
            if (rendering_data._scene_data._scene != nullptr && rendering_data._view._camera != nullptr)
                CollectSprites(*rendering_data._scene_data._scene, *rendering_data._view._camera, true);
            graph.AddPass("SelectBuffer", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    TextureDesc desc(_color->Width(), _color->Height(),ERenderTargetFormat::kDefault);
                    select_buf = builder.AllocTexture(desc,"select_buffer");
                    select_buf = builder.Write(select_buf);
                    // The second selected-mesh pass tests occlusion against the existing final scene depth.
                    builder.Read(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                    read_sprite_resources(builder);
                }, [this, outline_handles](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                          {
                const auto select_buf = outline_handles->first;
                if (auto &selected = Selection::SelectedEntities(); selected.size() > 0)
                {
                    cmd->SetRenderTargetLoadAction(rendering_data.FinalDepthHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(select_buf, rendering_data.FinalDepthHandle());
                    RecordSpriteSelection(cmd, rendering_data);
                    ECS::Register &r = SceneMgr::Get().ActiveScene()->GetRegister();
                    for (auto entity: selected)
                    {
                        if (r.GetComponent<ECS::StaticMeshComponent>(entity) != nullptr)
                        {
                            auto submesh = Selection::GetSelectedSubIndex(entity);
                            DrawSelectedScenePrimitive(cmd, rendering_data, entity, submesh, _select_gen.get());
                        }
                        else if (auto comp = r.GetComponent<ECS::CSkeletonMesh>(entity); comp != nullptr)
                        {
                            auto submesh = Selection::GetSelectedSubIndex(entity);
                            DrawSelectedScenePrimitive(cmd, rendering_data, entity, submesh, _select_gen.get());
                            Gizmo::DrawAABB(comp->_transformed_aabbs[0], Colors::kGreen);
                        }
                        DrawPhysicsCollider(r, entity, rendering_data);
                        if (auto *physics_system = r.GetSystem<ECS::Physics2DSystem>())
                            physics_system->World().DebugDrawCollider(r, entity, Colors::kGreen);
                    }
                } });
            if (rendering_data._view._terrain_renderer != nullptr)
            {
                const auto &selected = Selection::SelectedEntities();
                const Vector<u64> selected_entities(selected.begin(), selected.end());
                rendering_data._view._terrain_renderer->RecordSelection(graph, rendering_data, select_buf,
                                                                        rendering_data.FinalDepthHandle(), selected_entities);
            }
            _editor_outline->SetVector("_SelectBuffer_TexelSize", Vector4f(1.0f / _color->Width(), 1.0f / _color->Height(), (f32) _color->Width(), (f32) _color->Height()));

            graph.AddPass("GenerateOutline", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    TextureDesc desc(_color->Width(), _color->Height(),ERenderTargetFormat::kDefault);
                    select_buf_blur = builder.AllocTexture(desc,"select_buffer_blur");
                    builder.Read(select_buf);
                    select_buf_blur = builder.Write(select_buf_blur);
                }, [this, outline_handles](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data) {
                    const auto [select_buf, select_buf_blur] = *outline_handles;
                    _editor_outline->SetTexture("_SelectBuffer", graph.Resolve<Texture>(select_buf));
                    cmd->SetRenderTarget(select_buf_blur);
                    cmd->DrawFullScreenQuad(_editor_outline.get());
                });
                graph.AddPass("BlurOutline", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    builder.Read(select_buf_blur);
                    select_buf = builder.Write(select_buf);
                }, [this, outline_handles](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                          { 
                    const auto [select_buf, select_buf_blur] = *outline_handles;
                    _editor_outline->SetTexture("_SelectBuffer", graph.Resolve<Texture>(select_buf_blur));
                    cmd->SetRenderTarget(select_buf);
                    cmd->DrawFullScreenQuad(_editor_outline.get(),1); 
                });
            graph.AddPass("ApplyOutline", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    builder.Read(select_buf);
                    // The outline blends into the loaded color attachment and samples only select_buf.
                    builder.Read(rendering_data.FinalColorHandle(), EResourceUsage::kWriteRTV);
                    rendering_data.FinalColorHandle() = builder.Write(rendering_data.FinalColorHandle());
                }, [this, outline_handles](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &rendering_data)
                          { 
                    const auto select_buf = outline_handles->first;
                    _editor_outline->SetTexture("_SelectBuffer", graph.Resolve<Texture>(select_buf));
                    cmd->SetRenderTargetLoadAction(rendering_data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(rendering_data.FinalColorHandle());
                    cmd->DrawFullScreenQuad(_editor_outline.get(),2); });
        }
        void PickPass::DrawLightGizmo(const ECS::TransformComponent& transf, const ECS::LightComponent& comp)
        {
            switch (comp._type)
            {
                case Ailu::ECS::ELightType::kDirectional:
                {
                    Vector3f light_to = comp._light._light_dir.xyz;
                    light_to.x *= 2.0f;
                    light_to.y *= 2.0f;
                    light_to.z *= 2.0f;
                    Vector3f points[5]{
                        Vector3f(0.0f, 0.0f, 0.0f),
                        Vector3f(-1.0f, 0.0f, 1.0f),
                        Vector3f(1.0f, 0.0f, 1.0f),
                        Vector3f(1.0f, 0.0f, -1.0f),
                        Vector3f(-1.0f, 0.0f, -1.0f)
                    };
                    auto mat = transf.GetWorldMatrix();
                    for (u16 i = 0; i < 5; ++i)
                    {
                        TransformCoord(points[i], mat);
                        Gizmo::DrawLine(points[i], points[i] + light_to, comp._light._light_color);
                    }
                    //Gizmo::DrawLine(transf._position, transf._position + light_to, comp->_light._light_color);
                    Gizmo::DrawCircle(transf._position, 0.5f, 24, comp._light._light_color, Quaternion::ToMat4f(transf._rotation));
                    return;
                }
                case Ailu::ECS::ELightType::kPoint:
                {
                    //范围球
                    Gizmo::DrawCircle(transf._position, comp._light._range, 24, comp._light._light_color, MatrixRotationX(ToRadius(90.0f)));
                    Gizmo::DrawCircle(transf._position, comp._light._range, 24, comp._light._light_color, MatrixRotationZ(ToRadius(90.0f)));
                    Gizmo::DrawCircle(transf._position, comp._light._range, 24, comp._light._light_color);
                    //光源大小
                    Gizmo::DrawCircle(transf._position, comp._light._source_radius, 24, comp._light._light_color, MatrixRotationX(ToRadius(90.0f)));
                    Gizmo::DrawCircle(transf._position, comp._light._source_radius, 24, comp._light._light_color, MatrixRotationZ(ToRadius(90.0f)));
                    Gizmo::DrawCircle(transf._position, comp._light._source_radius, 24, comp._light._light_color);
                    return;
                }
                case Ailu::ECS::ELightType::kSpot:
                {
                    float angleIncrement = 90.0;
                    auto rot_mat = Quaternion::ToMat4f(transf._rotation);
                    Vector3f light_to = comp._light._light_dir.xyz;
                    light_to *= comp._light._range;
                    {
                        Vector3f inner_center = light_to + transf._position;
                        float inner_radius = tan(ToRadius(comp._light._spot_inner_angle / 2.0f)) * comp._light._range;
                        Gizmo::DrawLine(transf._position, transf._position + light_to * 10.f, Colors::kYellow);
                        Gizmo::DrawCircle(inner_center, inner_radius, 24, comp._light._light_color, rot_mat);
                        for (int i = 0; i < 4; ++i)
                        {
                            float angle1 = ToRadius(angleIncrement * static_cast<float>(i));
                            float angle2 = ToRadius(angleIncrement * static_cast<float>(i + 1));
                            Vector3f point1(inner_center.x + inner_radius * cos(angle1), inner_center.y, inner_center.z + inner_radius * sin(angle1));
                            Vector3f point2(inner_center.x + inner_radius * cos(angle2), inner_center.y, inner_center.z + inner_radius * sin(angle2));
                            point1 -= inner_center;
                            point2 -= inner_center;
                            point1 = transf._rotation * point1;
                            point2 = transf._rotation * point2;
                            //TransformCoord(point1, rot_mat);
                            //TransformCoord(point2, rot_mat);
                            point1 += inner_center;
                            point2 += inner_center;
                            Gizmo::DrawLine(transf._position, point2, comp._light._light_color);
                        }
                    }
                    light_to *= 0.9f;
                    {
                        Vector3f outer_center = light_to + transf._position;
                        float outer_radius = tan(ToRadius(comp._light._spot_outer_angle / 2.0f)) * comp._light._range;
                        Gizmo::DrawCircle(outer_center, outer_radius, 24, comp._light._light_color, rot_mat);
                        for (int i = 0; i < 4; ++i)
                        {
                            float angle1 = ToRadius(angleIncrement * static_cast<float>(i));
                            float angle2 = ToRadius(angleIncrement * static_cast<float>(i + 1));
                            Vector3f point1(outer_center.x + outer_radius * cos(angle1), outer_center.y, outer_center.z + outer_radius * sin(angle1));
                            Vector3f point2(outer_center.x + outer_radius * cos(angle2), outer_center.y, outer_center.z + outer_radius * sin(angle2));
                            point1 -= outer_center;
                            point2 -= outer_center;
                            TransformCoord(point1, rot_mat);
                            TransformCoord(point2, rot_mat);
                            point1 += outer_center;
                            point2 += outer_center;
                            Gizmo::DrawLine(transf._position, point2, comp._light._light_color);
                        }
                    }
                    return;
                }
                case ECS::ELightType::kArea:
                {
                    Vector3f light_to = comp._light._light_dir.xyz;
                    light_to.x *= comp._light._range;
                    light_to.y *= comp._light._range;
                    light_to.z *= comp._light._range;
                    Gizmo::DrawLine(transf._position, transf._position + light_to, comp._light._light_color);
                    if (comp._light._area_shape == ECS::EAreaLightShape::kRectangle)
                    {
                        Vector3f points[4];
                        f32 w = comp._light._area_width * 0.5f,h = comp._light._area_height * 0.5f;
                        points[0].x = -w;
                        points[0].z = h;
                        points[1].x = w;
                        points[1].z = h;
                        points[2].x = w;
                        points[2].z = -h;
                        points[3].x = -w;
                        points[3].z = -h;
                        auto mat = transf.GetWorldMatrix();
                        TransformCoord(points[0], mat);
                        TransformCoord(points[1], mat);
                        TransformCoord(points[2], mat);
                        TransformCoord(points[3], mat);
                        Gizmo::DrawLine(points[0], points[1], comp._light._light_color);
                        Gizmo::DrawLine(points[1], points[2], comp._light._light_color);
                        Gizmo::DrawLine(points[2], points[3], comp._light._light_color);
                        Gizmo::DrawLine(points[3], points[0], comp._light._light_color);
                    }
                    else
                    {
                        Gizmo::DrawCircle(transf._position, comp._light._area_disc_radius, 24, comp._light._light_color, Quaternion::ToMat4f(transf._rotation));
                    }
                }
            }
        }
        //-----------------------------------------------------------------------PickFeature----------------------------------------------------------------------------
        PickFeature::PickFeature() : RenderFeature("Pick")
        {
            _read_pickbuf =
                    AssetSystem::Get().Load<ComputeShader>("Shaders/hlsl/Compute/pick_buffer_reader.alasset");
            const auto read_pickbuf_snapshot = _read_pickbuf.Get();
            _read_pickbuf_kernel = read_pickbuf_snapshot->FindKernel("cs_main");
            BufferDesc desc{};
            desc._size = 256;
            desc._is_readable = true;
            desc._format = EALGFormat::kALGFormatR32_UINT;
            desc._is_random_write = true;
            desc._target = EGPUBufferTarget::kCopyDestination;
            _readback_buf = GPUBuffer::Create(desc);
        }
        PickFeature::~PickFeature()
        {

        }
        bool PickFeature::SupportsView(const ResolvedRenderViewConfig &view_config) const
        {
            return view_config._is_scene_camera;
        }
        void Ailu::Render::PickFeature::AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                                                        const ResolvedRenderViewConfig &view_config)
        {
            _pick.SetBillboardMaterials(renderer.GetBillboardMaterials());
            if (view_config._is_scene_camera)
            {
                if (_pick_buf == nullptr || _pick_buf->Width() != rendering_data._view._width || _pick_buf->Height() != rendering_data._view._height)
                {
                    _pick_buf = RenderTexture::Create(rendering_data._view._width, rendering_data._view._height, "pick_buffer", ERenderTargetFormat::kRUint, false, false, false);
                    _pick_buf->_store_action = ELoadStoreAction::kClear;
                    _pick_buf_depth = RenderTexture::Create(rendering_data._view._width, rendering_data._view._height, "pick_buffer_depth", ERenderTargetFormat::kDepth, false, false, false);
                    _pick_buf_depth->_store_action = ELoadStoreAction::kClear;
                }
                if (IsActive())
                {
                    const auto *scene = rendering_data._scene_data._scene;
                    if (scene == nullptr || scene != SceneMgr::Get().ActiveScene())
                        return;
                    _pick_scene_id = scene->ID();
                    auto entities = std::make_shared<HashMap<u32, ECS::Entity>>();
                    entities->reserve(scene->EntityView().size());
                    for (const auto entity : scene->EntityView())
                        entities->emplace(ECS::EntityIndex(entity), entity);
                    _pick_entities = std::move(entities);
                    _pick.Setup(_pick_buf.get(), _pick_buf_depth.get());
                    renderer.EnqueuePass(&_pick);
                }
            }
        }
        void PickFeature::GetPickID(u16 x, u16 y, std::function<void(ECS::Entity,u32)> on_value_get) const
        {
            if (IsActive())
            {
                auto cmd = CommandBufferPool::Get("ReadbackPickBuffer");
                const auto read_pickbuf_snapshot = _read_pickbuf.Get();
                read_pickbuf_snapshot->SetTexture("_PickBuffer", _pick_buf.get());
                read_pickbuf_snapshot->SetBuffer("_PickResult", _readback_buf.get());
                read_pickbuf_snapshot->SetVector("pixel_pos", Vector4f((f32) x, (f32) y, 0.0f, 0.0f));
                cmd->Dispatch(read_pickbuf_snapshot.get(), _read_pickbuf_kernel, 1, 1, 1);
                cmd->ReadbackBuffer(_readback_buf.get(), false, 4u,
                                    [on_value_get = std::move(on_value_get), scene_id = _pick_scene_id, entities = _pick_entities](const u8 *data, u32 size)
                                    {
                                        const u32 packed = *reinterpret_cast<const u32 *>(data);
                                        // GPU readback completes on a worker. Scene lookup and Editor selection belong to the main thread.
                                        Application::Get()._dispatcher.Enqueue([on_value_get, scene_id, packed, entities]()
                                        {
                                            const u32 entity_index = packed >> 8u;
                                            const u32 submesh_index = packed & 0xFFu;
                                            auto *scene = SceneMgr::Get().ActiveScene();
                                            const auto found = entities ? entities->find(entity_index) : HashMap<u32, ECS::Entity>::const_iterator{};
                                            const ECS::Entity recorded = entities && found != entities->end() ? found->second : ECS::kInvalidEntity;
                                            const ECS::Entity entity = scene != nullptr && scene->ID() == scene_id && scene->IsValidEntity(recorded) &&
                                                !scene->IsEntityPendingDelete(recorded) ? recorded : ECS::kInvalidEntity;
                                            on_value_get(entity, submesh_index);
                                        });
                                    });
                auto &context = GraphicsContext::Get();
                // Input can request a pick between submission frames. Dispatch/readback cannot enter a resource-only Prelude.
                if (context.HasProducingFrame())
                    context.ExecuteCommandBuffer(cmd);
                else
                    context.ExecuteCommandBufferSync(cmd);
                CommandBufferPool::Release(cmd);
            }
            else
            {
                LOG_WARNING("Pick feature not active!");
            }
        }
        //-----------------------------------------------------------------------PickFeature----------------------------------------------------------------------------
    };//namespace Editor
};// namespace Ailu
