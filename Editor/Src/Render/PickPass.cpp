#include "Render/PickPass.h"
#include "Common/Selection.h"
#include "Framework/Common/Profiler.h"
#include "Render/CommandBuffer.h"
#include "Render/ShaderInterop.h"
#include <Framework/Common/ResourceMgr.h>
#include <Render/Gizmo.h>
#include <Render/GraphicsContext.h>
#include <Render/Material.h>
#include <Render/Renderer.h>
#include "Physics/2D/Physics2DSystem.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/2D/Sprite.h"
#include "Scene/Scene.h"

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
            void DrawPhysicsCollider(ECS::Register &registry, ECS::Entity entity, const RenderingData &rendering_data)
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
                    if (!rendering_data._camera) return;
                    const auto clip = TransformVector(rendering_data._camera->GetViewProjNoJitter(), Vector4f(position, 1.0f));
                    if (!std::isfinite(clip.w) || clip.w <= 0 || std::abs(clip.x) > clip.w || std::abs(clip.y) > clip.w) return;
                    const Vector2f point((0.5f + clip.x / clip.w * 0.5f) * rendering_data._width,
                                         (0.5f + clip.y / clip.w * 0.5f) * rendering_data._height);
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

            const ScenePrimitive *FindScenePrimitive(const RenderingData &rendering_data, ECS::Entity entity, u16 submesh_index)
            {
                if (rendering_data._scene_primitives == nullptr)
                    return nullptr;
                const auto &primitives = *rendering_data._scene_primitives;
                const auto it = std::find_if(primitives.begin(), primitives.end(), [entity, submesh_index](const ScenePrimitive &primitive)
                {
                    return primitive._entity_id == static_cast<u32>(entity) && primitive._submesh_index == submesh_index;
                });
                return it != primitives.end() ? &*it : nullptr;
            }

            void DrawSelectedScenePrimitive(CommandBuffer *cmd, const RenderingData &rendering_data, ECS::Entity entity,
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
            _pick_gen = MakeScope<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/pick_buffer.alasset"),
                                            "Runtime/PickGen");
            _select_gen = MakeScope<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/select_buffer.alasset"),
                                              "Runtime/SelectGen");
            _sprite_pick_gen = MakeScope<Material>(
                    ResourceMgr::Get().Get<Shader>("Shaders/hlsl/sprite_pick_buffer.alasset"), "Runtime/SpritePickGen");
            _sprite_select_gen =
                    MakeScope<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/sprite_select_buffer.alasset"),
                                        "Runtime/SpriteSelectGen");
            _editor_outline = MakeScope<Material>(ResourceMgr::Get().Get<Shader>("Shaders/hlsl/editor_outline.alasset"),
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
                    !transform || !sprite_renderer._visible || !sprite_renderer._sprite)
                    continue;
                if (selected_only && std::find(Selection::SelectedEntities().begin(), Selection::SelectedEntities().end(), entity) ==
                                         Selection::SelectedEntities().end())
                    continue;
                auto *texture = sprite_renderer._sprite->_texture.get();
                if (!texture)
                    continue;

                SpriteRenderData data;
                data._local_to_world = transform->GetWorldMatrix();
                data._uv_rect = sprite_renderer._sprite->_uv_rect;
                data._color = sprite_renderer._color;
                data._size = sprite_renderer._sprite->GetRenderSize();
                data._pivot = sprite_renderer._sprite->_pivot;
                data._texture = texture;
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

        void PickPass::RecordSpritePick(CommandBuffer *cmd, const RenderingData &rendering_data)
        {
            if (!rendering_data._scene || !rendering_data._camera)
                return;
            CollectSprites(*rendering_data._scene, *rendering_data._camera, false);
            _sprite_batcher->RenderWithMaterial(cmd, _sprite_pick_gen.get());
        }

        void PickPass::RecordSpriteSelection(CommandBuffer *cmd, const RenderingData &rendering_data)
        {
            if (!rendering_data._scene || !rendering_data._camera)
                return;
            CollectSprites(*rendering_data._scene, *rendering_data._camera, true);
            _sprite_batcher->RenderWithMaterial(cmd, _sprite_select_gen.get());
        }
        void PickPass::OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &rendering_data)
        {
            static auto mat_point_light = ResourceMgr::Get().Get<Material>("Runtime/Material/PointLightBillboard");
            static auto mat_directional_light =
                    ResourceMgr::Get().Get<Material>("Runtime/Material/DirectionalLightBillboard");
            static auto mat_spot_light = ResourceMgr::Get().Get<Material>("Runtime/Material/SpotLightBillboard");
            static auto mat_area_light = ResourceMgr::Get().Get<Material>("Runtime/Material/AreaLightBillboard");
            static auto mat_camera = ResourceMgr::Get().Get<Material>("Runtime/Material/CameraBillboard");
            static auto mat_gird_plane = ResourceMgr::Get().Get<Material>("Runtime/Material/GridPlane");
            static auto mat_lightprobe = ResourceMgr::Get().Get<Material>("Runtime/Material/LightProbeBillboard");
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
                if (rendering_data._environment == nullptr)
                    return;
                builder.Read(rendering_data._rg_handles._environment_sky);
                builder.Read(rendering_data._rg_handles._environment_diffuse);
                builder.Read(rendering_data._rg_handles._environment_specular);
            };
            if (rendering_data._scene != nullptr && rendering_data._camera != nullptr)
                CollectSprites(*rendering_data._scene, *rendering_data._camera, false);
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
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &rendering_data)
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
                                 rendering_data._environment != nullptr)
                        {
                            SetupEnvironmentPreviewMaterial(rendering_data._environment->_debug_material, *comp,
                                                             *rendering_data._environment);
                            if (rendering_data._environment->_debug_material != nullptr &&
                                GetEnvironmentPreviewTexture(*comp, *rendering_data._environment) != nullptr)
                                cmd->DrawMesh(Mesh::s_sphere.lock().get(), rendering_data._environment->_debug_material,
                                              t->GetWorldMatrix(), 0, 0, 1);
                        }
                        else if (auto comp = r.GetComponent<ECS::CCamera>(entity); comp != nullptr)
                        {
                            Camera::DrawGizmo(&comp->_camera, Colors::kWhite);
                        }
                    }
                }
                cmd->SetRenderTarget(_color_handle, _depth_handle);
             for (const auto &queue_data: *rendering_data._cull_results)
                {
                    auto &[queue, objs] = queue_data;
                    for (auto &obj: objs)
                    {
                        cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, _pick_gen.get(), obj._submesh_index, 0u,
                                           CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                    }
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
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_directional_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kPoint:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_point_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kSpot:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_spot_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kArea:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_area_light, obj_data, 0, 1, 1);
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
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_lightprobe, obj_data, 0, 1, 1);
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
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_camera, obj_data, 0, 1, 1);
                    ++entity_index;
                }
            });
            static RDG::RGHandle select_buf,select_buf_blur;
            if (Selection::SelectedEntities().size() == 0)
                return;
            if (rendering_data._scene != nullptr && rendering_data._camera != nullptr)
                CollectSprites(*rendering_data._scene, *rendering_data._camera, true);
            graph.AddPass("SelectBuffer", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    TextureDesc desc(_color->Width(), _color->Height(),ERenderTargetFormat::kDefault);
                    select_buf = builder.AllocTexture(desc,"select_buffer");
                    select_buf = builder.Write(select_buf);
                    // The second selected-mesh pass tests occlusion against the existing final scene depth.
                    builder.Read(rendering_data.FinalDepthHandle(), EResourceUsage::kDSV);
                    read_sprite_resources(builder);
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &rendering_data)
                          {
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
            _editor_outline->SetVector("_SelectBuffer_TexelSize", Vector4f(1.0f / _color->Width(), 1.0f / _color->Height(), (f32) _color->Width(), (f32) _color->Height()));

            graph.AddPass("GenerateOutline", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    TextureDesc desc(_color->Width(), _color->Height(),ERenderTargetFormat::kDefault);
                    select_buf_blur = builder.AllocTexture(desc,"select_buffer_blur");
                    builder.Read(select_buf);
                    select_buf_blur = builder.Write(select_buf_blur);
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &rendering_data) { 
                    _editor_outline->SetTexture("_SelectBuffer", graph.Resolve<Texture>(select_buf));
                    cmd->SetRenderTarget(select_buf_blur);
                    cmd->DrawFullScreenQuad(_editor_outline.get());
                });
                graph.AddPass("BlurOutline", RDG::PassDesc(), [&](RDG::RenderGraphBuilder &builder)
                          {
                    builder.Read(select_buf_blur);
                    select_buf = builder.Write(select_buf);
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &rendering_data)
                          { 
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
                }, [this](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &rendering_data)
                          { 
                    _editor_outline->SetTexture("_SelectBuffer", graph.Resolve<Texture>(select_buf));
                    cmd->SetRenderTargetLoadAction(rendering_data.FinalColorHandle(), ELoadStoreAction::kLoad);
                    cmd->SetRenderTarget(rendering_data.FinalColorHandle());
                    cmd->DrawFullScreenQuad(_editor_outline.get(),2); });
        }
        void PickPass::Execute(GraphicsContext *context, RenderingData &rendering_data)
        {
            static auto mat_point_light = ResourceMgr::Get().Get<Material>("Runtime/Material/PointLightBillboard");
            static auto mat_directional_light =
                    ResourceMgr::Get().Get<Material>("Runtime/Material/DirectionalLightBillboard");
            static auto mat_spot_light = ResourceMgr::Get().Get<Material>("Runtime/Material/SpotLightBillboard");
            static auto mat_area_light = ResourceMgr::Get().Get<Material>("Runtime/Material/AreaLightBillboard");
            static auto mat_camera = ResourceMgr::Get().Get<Material>("Runtime/Material/CameraBillboard");
            static auto mat_gird_plane = ResourceMgr::Get().Get<Material>("Runtime/Material/GridPlane");
            static auto mat_lightprobe = ResourceMgr::Get().Get<Material>("Runtime/Material/LightProbeBillboard");

            auto cmd = CommandBufferPool::Get(_name);
            {
                PROFILE_BLOCK_GPU(cmd.get(), "PickPass");
                ECS::Register &r = SceneMgr::Get().ActiveScene()->GetRegister();
                cmd->SetRenderTarget(rendering_data._camera_color_target_handle, rendering_data._camera_depth_target_handle);
                if (auto &selected = Editor::Selection::SelectedEntities(); selected.size() > 0)
                {
                    for (auto entity: selected)
                    {
                        const ECS::TransformComponent& t = *r.GetComponent<ECS::TransformComponent>(entity);
                        if (auto comp = r.GetComponent<ECS::LightComponent>(entity); comp != nullptr)
                        {
                            const ECS::LightComponent& comp_ref = *comp;
                            DrawLightGizmo(t, comp_ref);
                            continue;
                        }
                        else if (auto comp = r.GetComponent<ECS::CLightProbe>(entity); comp != nullptr)
                        {
                            //Gizmo::DrawCube(t._position, comp->_size);
                            Vector3f ext = Vector3f(comp->_size) * 0.5f;
                            Gizmo::DrawAABB(t.GetPosition() - ext, t.GetPosition() + ext);
                            cmd->DrawMesh(Mesh::s_sphere.lock().get(), comp->_debug_material, t.GetWorldMatrix(), 0, 0, 1);
                        }
                        else if (auto comp = r.GetComponent<ECS::EnvironmentComponent>(entity); comp != nullptr &&
                                 rendering_data._environment != nullptr)
                        {
                            SetupEnvironmentPreviewMaterial(rendering_data._environment->_debug_material, *comp,
                                                             *rendering_data._environment);
                            if (rendering_data._environment->_debug_material != nullptr &&
                                GetEnvironmentPreviewTexture(*comp, *rendering_data._environment) != nullptr)
                                cmd->DrawMesh(Mesh::s_sphere.lock().get(), rendering_data._environment->_debug_material,
                                              t.GetWorldMatrix(), 0, 0, 1);
                        }
                        else if (auto comp = r.GetComponent<ECS::CCamera>(entity); comp != nullptr)
                        {
                            Camera::DrawGizmo(&comp->_camera,Colors::kWhite);
                        }
                    }
                }
                //write to pick buffer
                cmd->SetRenderTarget(_color, _depth);
                //cmd->ClearRenderTarget(_color, _depth, Colors::kBlack, kZFar);
                for (const auto &queue_data: *rendering_data._cull_results)
                {
                    auto &[queue, objs] = queue_data;
                    for (auto &obj: objs)
                    {
                        cmd->DrawSceneMesh(obj._vertex_buffer, obj._index_buffer, _pick_gen.get(), obj._submesh_index, 0u,
                                           CBufferPrimitiveDrawData{obj._primitive_index}, 1u);
                    }
                }
                u16 entity_index = 0;
                for (auto &light_comp: r.View<ECS::LightComponent>())
                {
                    const auto &t = r.GetComponent<ECS::LightComponent, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->_local_transform._position;
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::LightComponent>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    switch (light_comp._type)
                    {
                        case ECS::ELightType::kDirectional:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_directional_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kPoint:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_point_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kSpot:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_spot_light, obj_data, 0, 1, 1);
                        }
                        break;
                        case ECS::ELightType::kArea:
                        {
                            cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_area_light, obj_data, 0, 1, 1);
                        }
                        break;
                    }
                    ++entity_index;
                }
                entity_index = 0;
                for (auto &light_comp: SceneMgr::Get().ActiveScene()->GetRegister().View<ECS::CLightProbe>())
                {
                    const auto &t = r.GetComponent<ECS::CLightProbe, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->_local_transform._position;
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::CLightProbe>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_lightprobe, obj_data, 0, 1, 1);
                }
                entity_index = 0;
                for (auto &light_comp: SceneMgr::Get().ActiveScene()->GetRegister().View<ECS::CCamera>())
                {
                    const auto &t = SceneMgr::Get().ActiveScene()->GetRegister().GetComponent<ECS::CCamera, ECS::TransformComponent>(entity_index);
                    auto world_pos = t->_local_transform._position;
                    CBufferPerObjectData obj_data;
                    obj_data._ObjectID = (i32)r.GetEntity<ECS::CCamera>(entity_index);
                    obj_data._MatrixWorld = MatrixTranslation(world_pos);
                    f32 scale = 2.0f;
                    obj_data._MatrixWorld = MatrixScale(scale, scale, scale) * obj_data._MatrixWorld;
                    cmd->DrawMesh(Mesh::s_quad.lock().get(), mat_camera, obj_data, 0, 1, 1);
                    ++entity_index;
                }
                //write to select buffer and draw debug outline
                if (auto &selected = Selection::SelectedEntities(); selected.size() > 0)
                {
                    RTHandle select_buf = cmd->GetTempRT(_color->Width(), _color->Height(), "select_buffer", ERenderTargetFormat::kDefault, false, false, false);
                    RTHandle select_buf_blur_temp = cmd->GetTempRT(_color->Width(), _color->Height(), "select_buf_blur_temp", ERenderTargetFormat::kDefault, false, false, false);
                    cmd->SetRenderTarget(select_buf, rendering_data._camera_depth_target_handle);
                    for (auto entity: selected)
                    {
                        if (r.GetComponent<ECS::StaticMeshComponent>(entity) != nullptr)
                        {
                            auto submesh = Selection::GetSelectedSubIndex(entity);
                            DrawSelectedScenePrimitive(cmd.get(), rendering_data, entity, submesh, _select_gen.get());
                        }
                        else if (auto comp = r.GetComponent<ECS::CSkeletonMesh>(entity); comp != nullptr)
                        {
                            auto submesh = Selection::GetSelectedSubIndex(entity);
                            DrawSelectedScenePrimitive(cmd.get(), rendering_data, entity, submesh, _select_gen.get());
                            Gizmo::DrawAABB(comp->_transformed_aabbs[0],Colors::kGreen);
                        }
                        DrawPhysicsCollider(r, entity, rendering_data);
                        if (auto *physics_system = r.GetSystem<ECS::Physics2DSystem>())
                            physics_system->World().DebugDrawCollider(r, entity, Colors::kGreen);
                    }
                    _editor_outline->SetTexture("_SelectBuffer", select_buf);
                    _editor_outline->SetVector("_SelectBuffer_TexelSize", Vector4f(1.0f / _color->Width(), 1.0f / _color->Height(), (f32) _color->Width(), (f32) _color->Height()));
                    //generate outline
                    cmd->SetRenderTarget(select_buf_blur_temp);
                    cmd->DrawFullScreenQuad(_editor_outline.get());
                    //blur outline
                    _editor_outline->SetTexture("_SelectBuffer", select_buf_blur_temp);
                    cmd->SetRenderTarget(select_buf);
                    cmd->DrawFullScreenQuad(_editor_outline.get(),1);
                    //apply to color target
                    _editor_outline->SetTexture("_SelectBuffer", select_buf);
                    cmd->SetRenderTarget(rendering_data._camera_color_target_handle);
                    cmd->DrawFullScreenQuad(_editor_outline.get(),2);

                    cmd->ReleaseTempRT(select_buf);
                    cmd->ReleaseTempRT(select_buf_blur_temp);
                }
            }
            context->ExecuteCommandBuffer(cmd);
            CommandBufferPool::Release(cmd);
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
                    ResourceMgr::Get().LoadAssetRef<ComputeShader>("Shaders/hlsl/Compute/pick_buffer_reader.alasset");
            _read_pickbuf_kernel = _read_pickbuf->FindKernel("cs_main");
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
        void Ailu::Render::PickFeature::AddRenderPasses(Renderer &renderer, const RenderingData &rendering_data)
        {
            if (rendering_data._camera->_is_scene_camera)
            {
                if (_pick_buf == nullptr || _pick_buf->Width() != rendering_data._width || _pick_buf->Height() != rendering_data._height)
                {
                    _pick_buf = RenderTexture::Create(rendering_data._width, rendering_data._height, "pick_buffer", ERenderTargetFormat::kRUint, false, false, false);
                    _pick_buf->_store_action = ELoadStoreAction::kClear;
                    _pick_buf_depth = RenderTexture::Create(rendering_data._width, rendering_data._height, "pick_buffer_depth", ERenderTargetFormat::kDepth, false, false, false);
                    _pick_buf_depth->_store_action = ELoadStoreAction::kClear;
                }
                if (IsActive())
                {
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
                _read_pickbuf->SetTexture("_PickBuffer", _pick_buf.get());
                _read_pickbuf->SetBuffer("_PickResult", _readback_buf.get());
                _read_pickbuf->SetVector("pixel_pos", Vector4f((f32) x, (f32) y, 0.0f, 0.0f));
                cmd->Dispatch(_read_pickbuf.get(), _read_pickbuf_kernel, 1, 1, 1);
                cmd->ReadbackBuffer(_readback_buf.get(), false, 4u, [on_value_get](const u8 *data, u32 size)
                                    {
                                        const u32 packed = *reinterpret_cast<const u32 *>(data);
                                        const u32 entity_index = packed >> 8u;
                                        const u32 submesh_index = packed & 0xFFu;
                                        auto *scene = SceneMgr::Get().ActiveScene();
                                        ECS::Entity entity = scene ? scene->GetRegister().GetAliveEntityByIndex(entity_index) : ECS::kInvalidEntity;
                                        on_value_get(entity, submesh_index);
                                    });
                GraphicsContext::Get().ExecuteCommandBuffer(cmd);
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
