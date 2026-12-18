#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Widgets/RenderView.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Editors/TerrainAssetEditor.h"
#include "Foliage/FoliagePaintSession.h"
#include "Scene/FoliageAuthoring.h"
#include "Scene/Components/FoliageComponents.h"
#include "Widgets/FoliageToolPanel.h"
#include "Terrain/TerrainInstanceQuery.h"
#include "Common/EditorIconButton.h"
#include "Dock/DockManager.h"
#include "Framework/Common/Allocator.hpp"
#include "UI/Basic.h"
#include "UI/Widget.h"
#include "UI/Container.h"
#include "UI/GameUI.h"
#include "Render/Camera.h"
#include "Render/AssetPreviewMaterial.h"
#include "Render/RenderPipeline.h"
#include "Render/Renderer.h"
#include "Render/Texture.h"
#include "EditorApp.h"
#include "Framework/Events/LayerStack.h"
#include "Common/EditorTheme.h"
#include "Widgets/EditorLayer.h"
#include "Widgets/PlaceActor.h"
#include "Common/Selection.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/AssetSystem.h"
#include "PlaceActor/PlaceActorRegistry.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Common/TransformGizmo.h"
#include "Assets/PrefabAsset.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Color.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/CameraComponents.h"
#include "Scene/Components/TerrainComponents.h"
#include "Scene/PrefabSystem.h"
#include "Terrain/TerrainQuery.h"
#include "UI/DragDrop.h"
#include "UI/Composite.h"
#include <cmath>

#include "Render/Gizmo.h"
#include "Render/Material.h"
#include "Physics/Collision.h"

#include "Render/Features/RayTraceGI.h"
#include "Render/Features/DDGI.h"

using namespace Ailu::UI;

namespace Ailu
{

    Render::Renderer *s_renderer = nullptr;
    namespace Editor
    {
        using Render::Camera;
        using SceneManagement::SceneMgr;
        namespace
        {
            constexpr u32 kSceneViewRTAlign = 64u;
            constexpr f32 kSceneViewResizeDebounceTime = 0.15f;
            constexpr f32 kSceneToolbarHeight = 32.0f;
            constexpr f32 kSceneToolbarTop = 8.0f;
            constexpr f32 kSceneToolbarLeft = 12.0f;
            constexpr f32 kSceneToolbarButtonWidth = 72.0f;
            constexpr f32 kSceneToolbarSmallButtonWidth = 52.0f;
            constexpr f32 kSceneToolbarDropdownWidth = 64.0f;
            constexpr f32 kSceneToolbarButtonGap = 4.0f;
            const Vector2f kPreviewRTSize = Vector2f(320.0f, 180.0f) * 0.8f;
            const Vector2f kSunVisibilityDebugSize(168.0f, 64.0f);
            constexpr f32 kSunVisibilityDebugRightMargin = 12.0f;
            constexpr f32 kSunVisibilityDebugBottomMargin = 12.0f;

            class SceneViewDebugBorder final : public UI::Border
            {
            public:
                UI::UIElement *HitTest(Vector2f) override { return nullptr; }
            };

            u32 AlignSceneViewSize(f32 value)
            {
                const u32 clamped = std::max<u32>(1u, static_cast<u32>(std::ceil(value)));
                return ((clamped + kSceneViewRTAlign - 1u) / kSceneViewRTAlign) * kSceneViewRTAlign;
            }

            Vector2UInt CalculateSceneViewOutputSize(const Vector2f &view_size)
            {
                return Vector2UInt(AlignSceneViewSize(view_size.x), AlignSceneViewSize(view_size.y));
            }

            UIBrush MakeSceneToolbarBrush(const Color &color)
            {
                UIBrush brush;
                brush._type = EUIBrushType::kColor;
                brush._tint = color;
                return brush;
            }

            void ApplySunVisibilityDebugStyle(UI::Border *frame, UI::Text *label)
            {
                if (frame == nullptr || label == nullptr)
                    return;
                const auto &colors = g_editor_ui_theme._colors;
                Color background = colors._surface;
                background.a = 0.94f;
                auto &frame_style = frame->GetStyleOverride();
                frame_style.SetBackground(MakeSceneToolbarBrush(background));
                frame_style.SetBorderColor(colors._border);
                frame_style.SetBorderWidth(1.0f);
                frame_style.SetCornerRadius(5.0f);
                frame->InvalidateStyle(EStyleInvalidation::kPaintOnly);
                label->GetStyleOverride().SetContentColor(colors._text_primary);
                label->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }

            UIControlVisual MakeSceneToolbarButtonVisual(const Color &background, const Color &border, const Color &text)
            {
                UIControlVisual visual;
                visual._background = MakeSceneToolbarBrush(background);
                visual._border_color = border;
                visual._border_width = Vector4f(1.0f);
                visual._content_color = text;
                visual._corner_radius = Vector4f(4.0f);
                return visual;
            }

            void ApplySceneToolbarButtonStyle(Button *button, bool active)
            {
                if (button == nullptr)
                    return;

                const auto &colors = g_editor_ui_theme._colors;
                const bool camera_button = button->Name() == "SceneCameraSettings";
                const Color normal_bg = camera_button ? colors._surface : active ? colors._accent : Colors::kTransparent;
                const Color hovered_bg = colors._surface_hovered;
                const Color pressed_bg = colors._surface_pressed;
                const Color border = camera_button ? colors._border : Colors::kTransparent;
                // Active accent surfaces use the theme surface as the on-accent ink so the
                // same code stays legible on the dark cyan and light orange palettes.
                const Color text = active ? colors._surface : colors._text_primary;

                auto &style = button->GetStyleOverride();
                style._normal = MakeSceneToolbarButtonVisual(normal_bg, border, text);
                style._hovered = MakeSceneToolbarButtonVisual(hovered_bg, border, colors._text_primary);
                style._pressed = MakeSceneToolbarButtonVisual(pressed_bg, border, colors._text_primary);
                style._focused = MakeSceneToolbarButtonVisual(normal_bg, border, text);
                style._padding = Padding(8.0f, 0.0f, 8.0f, 0.0f);
                style._min_size = Vector2f(kSceneToolbarButtonWidth, 24.0f);
                style._font_size = 12.0f;
                style._override_mask = (u32)EUIButtonStyleOverride::kNormal | (u32)EUIButtonStyleOverride::kHovered |
                                       (u32)EUIButtonStyleOverride::kPressed | (u32)EUIButtonStyleOverride::kFocused |
                                       (u32)EUIButtonStyleOverride::kPadding | (u32)EUIButtonStyleOverride::kMinSize |
                                       (u32)EUIButtonStyleOverride::kFontSize;
                button->InvalidateStyle();
            }

            void ApplySceneToolbarSmallButtonStyle(Button *button, bool active)
            {
                if (button == nullptr)
                    return;
                ApplySceneToolbarButtonStyle(button, active);
                auto &style = button->GetStyleOverride();
                style._min_size = Vector2f(kSceneToolbarSmallButtonWidth, 24.0f);
                button->InvalidateStyle();
            }

            i32 SceneView2DOrientationToIndex(ESceneView2DOrientation orientation)
            {
                return static_cast<i32>(orientation);
            }

            ESceneView2DOrientation SceneView2DOrientationFromIndex(i32 index)
            {
                switch (index)
                {
                    case 1: return ESceneView2DOrientation::kNegX;
                    case 2: return ESceneView2DOrientation::kNegY;
                    case 3: return ESceneView2DOrientation::kNegZ;
                    case 0:
                    default: return ESceneView2DOrientation::kXY;
                }
            }

            void GetSceneView2DCameraBasis(ESceneView2DOrientation orientation, Vector3f &direction, Vector3f &up)
            {
                switch (orientation)
                {
                    case ESceneView2DOrientation::kNegX:
                        direction = -Vector3f::kRight;
                        up = Vector3f::kUp;
                        break;
                    case ESceneView2DOrientation::kNegY:
                        direction = -Vector3f::kUp;
                        up = Vector3f::kForward;
                        break;
                    case ESceneView2DOrientation::kNegZ:
                        direction = -Vector3f::kForward;
                        up = Vector3f::kUp;
                        break;
                    case ESceneView2DOrientation::kXY:
                    default:
                        direction = -Vector3f::kForward;
                        up = Vector3f::kUp;
                        break;
                }
            }

            f32 CalculateSceneView2DSize(const Camera *camera, const Vector3f &direction)
            {
                constexpr f32 kDefault2DCameraSize = 20.0f;
                if (camera == nullptr)
                    return kDefault2DCameraSize;

                f32 distance_to_origin_plane = std::abs(DotProduct(camera->Position(), direction));
                if (distance_to_origin_plane <= 0.01f)
                    return camera->Size() > 0.0f ? camera->Size() : kDefault2DCameraSize;
                return std::max(0.05f, distance_to_origin_plane * 2.0f * std::tan(camera->FovH() * k2Radius * 0.5f));
            }
        }
        #pragma region RenderView
        static class EditorLayer* s_editor_layer;
        RenderView::RenderView() : DockWindow("RenderView")
        {
            _view_canvas = _content_root->AddChild<UI::Canvas>();
            _view_canvas->Name("RenderViewportCanvas");
            _view_canvas->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed);
            _view_canvas->SetPadding(UI::Padding(_content_root->Thickness()));
            _view_canvas->InvalidateLayout();
            _source = _view_canvas->AddChild<UI::Image>();
            _source->Name("RenderViewportImage");
            _source->GetSlotAs<UI::CanvasSlot>().Position(Vector2f::kZero).Size(_size);
            _on_size_change += [this](Vector2f new_size)
            {
                auto t = _content_root->Thickness();
                const Vector2f content_size = {
                        std::max(1.0f, new_size.x - t.x - t.z),
                        std::max(1.0f, new_size.y - TitleContentOffset() - t.y - t.w)};
                _view_canvas->GetSlot()->Size(content_size);
                LayoutSource(content_size);
            };
        }
        void RenderView::LayoutSource(Vector2f content_size)
        {
            _source->GetSlotAs<UI::CanvasSlot>().Position(Vector2f(_view_inset))
                .Size(Max(Vector2f(1.0f), content_size - Vector2f(_view_inset * 2.0f)));
        }
        void RenderView::Update(f32 dt)
        {
            DockWindow::Update(dt);
            if (_size.x > 1.0f && _size.y > 1.0f &&
                (_last_synced_size.x != _size.x || _last_synced_size.y != _size.y))
            {
                _last_synced_size = _size;
                _on_size_change_delegate.Invoke(_size);
            }
            const f32 inset = _use_view_inset ? 12.0f : 0.0f;
            if (_view_inset != inset)
            {
                _view_inset = inset;
                _source->GetStyleOverride().SetCornerRadius(inset > 0.0f ? 8.0f : 0.0f);
                _source->InvalidateStyle();
                _on_size_change_delegate.Invoke(_size);
            }
        }
        void RenderView::SetSource(Render::Texture *tex)
        {
            if (tex)
            {
                // A paused/hidden view can display its last image after the Renderer evicts that view's cache entry.
                _source_texture = std::dynamic_pointer_cast<Render::Texture>(tex->SharedFromThis());
                _source->SetTexture(tex);
            }
        }
        #pragma endregion

        #pragma region SceneView
        SceneView::SceneView()
        {
            _use_view_inset = true;
            constexpr f32 kPreviewBorderWidth = 2.0f;
            constexpr f32 kPreviewCornerRadius = 10.0f;
            _camera_preview_frame = _view_canvas->AddChild<UI::Border>();
            _camera_preview_frame->GetSlotAs<UI::CanvasSlot>().Position(Vector2f::kZero).Size(kPreviewRTSize);
            _camera_preview_frame->Thickness(kPreviewBorderWidth);
            _camera_preview_frame->CornerRadius(kPreviewCornerRadius);
            _camera_preview_frame->_bg_color = Color(0.03f, 0.04f, 0.06f, 0.92f);
            _camera_preview_frame->_border_color = Color(1.0f, 1.0f, 1.0f, 0.22f);
            UIBrush preview_background;
            preview_background._type = EUIBrushType::kColor;
            preview_background._tint = _camera_preview_frame->_bg_color;
            auto &preview_style = _camera_preview_frame->GetStyleOverride();
            preview_style.SetBackground(preview_background);
            preview_style.SetBorderColor(_camera_preview_frame->_border_color);
            preview_style.SetBorderWidth(kPreviewBorderWidth);
            preview_style.SetCornerRadius(kPreviewCornerRadius);
            _camera_preview = _camera_preview_frame->AddChild<UI::Image>();
            _camera_preview->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            _camera_preview->GetStyleOverride().SetCornerRadius(kPreviewCornerRadius - kPreviewBorderWidth);
            _camera_preview_frame->_visibility = UI::EVisibility::kHide;
            _camera_preview_frame->SetVisible(false);
            auto *debug_frame = _view_canvas->AddChild<SceneViewDebugBorder>();
            _sun_visibility_debug_frame = debug_frame;
            _sun_visibility_debug_frame->Name("SunVisibilityDebugFrame");
            _sun_visibility_debug_frame->GetSlotAs<UI::CanvasSlot>().Position(Vector2f::kZero).Size(kSunVisibilityDebugSize);
            _sun_visibility_debug_frame->Thickness(1.0f);
            _sun_visibility_debug_frame->CornerRadius(5.0f);
            auto *debug_content = _sun_visibility_debug_frame->AddChild<UI::VerticalBox>();
            debug_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            debug_content->GetStyleOverride().SetBackground(MakeSceneToolbarBrush(Colors::kTransparent));
            _sun_visibility_debug_label = debug_content->AddChild<UI::Text>();
            _sun_visibility_debug_label->SetText("Sun Visibility", false);
            _sun_visibility_debug_label->FontSize(11.0f, false);
            _sun_visibility_debug_label->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 18.0f})
                .Margin(Padding(6.0f, 2.0f, 6.0f, 0.0f));
            _sun_visibility_debug_image = debug_content->AddChild<UI::Image>();
            _sun_visibility_debug_image->Name("SunVisibilityDebugImage");
            _sun_visibility_debug_image->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 36.0f})
                .Margin(Padding(4.0f, 0.0f, 4.0f, 4.0f));
            _sun_visibility_debug_image->GetStyleOverride().SetCornerRadius(2.0f);
            ApplySunVisibilityDebugStyle(_sun_visibility_debug_frame, _sun_visibility_debug_label);
            _sun_visibility_debug_frame->SetVisible(false);
            _stored_camera_type = Render::ECameraType::kPerspective;
            if (Camera::sCurrent == nullptr)
            {
                LOG_WARNING("Current Camera is null");
                Camera::GetDefaultCamera();
                Camera::sCurrent->_anti_aliasing = Render::EAntiAliasing::kNone;
            }
            _camera_controller = &Editor::EditorApp::GetEditor()->GetSceneCameraController();
            _camera_controller->Attach(Camera::sCurrent);
            _camera_controller->_is_receive_input = true;
            _camera_controller->_camera_near = Camera::sCurrent->Near();
            _camera_controller->_camera_far = Camera::sCurrent->Far();
            _canvas_camera_controller.Attach(Camera::sCurrent);
            Camera::sCurrent->_is_scene_camera = true;
            Camera::sCurrent->_is_gen_voxel = true;
            Camera::sCurrent->_is_enable = true;
            BuildSceneToolbar();
            _on_size_change += [this](Vector2f new_size)
            {
                auto t = _content_root->Thickness();
                _view_size = {
                        std::max(1.0f, new_size.x - t.x - t.z - _view_inset * 2.0f),
                        std::max(1.0f, new_size.y - TitleContentOffset() - t.y - t.w - _view_inset * 2.0f)};
                _pending_output_size = CalculateSceneViewOutputSize(_view_size);
                _resize_stable_time = 0.0f;
                UpdateSceneToolbarLayout();
            };
            _on_size_change_delegate.Invoke(_size);
            s_renderer = Render::RenderPipeline::Get().GetRenderer();
            for (auto &layer: EditorApp::Get().GetLayerStack())
            {
                if (s_editor_layer = dynamic_cast<EditorLayer *>(layer); s_editor_layer != nullptr)
                {
                    break;
                }
            }
            _source->OnMouseMove() += [this](UI::UIEvent &e) {
                Vector4f rect = e._current_target->GetArrangeRect();
                _mouse_pos = e._mouse_position - rect.xy;
            };
            // 新增：按下开始拖拽
            _source->OnMouseDown() += [this](UI::UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    Vector4f rect = e._current_target->GetArrangeRect();
                    Vector2f local_pos = e._mouse_position - rect.xy;
                    Vector2f render_pos = ViewToRenderPosition(local_pos);
                    if (auto editor = _terrain_editor.lock(); editor && editor->BrushEnabled())
                    {
                        _mouse_pos = local_pos;
                        _terrain_pointer_down = true;
                        _terrain_has_last_sample = false;
                        const auto *scene = SceneMgr::Get().ActiveScene();
                        _terrain_press_scene = scene ? scene->ID() : kInvalidObjectId;
                        _terrain_press_entity = Selection::FirstEntity();
                        const auto *component = scene && scene->IsValidEntity(_terrain_press_entity) ?
                            scene->GetRegister().GetComponent<ECS::TerrainComponent>(_terrain_press_entity) : nullptr;
                        _terrain_press_snapshot = component ? component->_terrain.Resolve() : nullptr;
                        _terrain_press_guid = component ? component->_terrain.GetGuid() : Guid::EmptyGuid();
                        _terrain_press_revision = AssetSystem::Get().GetHandle<TerrainAsset>(_terrain_press_guid).GetRevision();
                        _terrain_press_edit_revision = AssetSystem::Get().Authoring().EditState(_terrain_press_guid)._revision;
                        _terrain_stroke_started = false;
                        RequestTerrainBrushSample();
                        e._is_handled = true;
                        return;
                    }
                    if (_transform_gizmo->IsHover(render_pos,Camera::sCurrent))
                        _transform_gizmo->BeginDrag(render_pos);
                    // 可视需要决定是否拦截
                    // e._is_handled = true;
                }
                else if (e._key_code == EKey::kRBUTTON)
                {
                    if (_terrain_pointer_down)
                        CancelTerrainPress();
                    const bool restored_projection = _camera_controller->RestoreProjection();
                    _is_camera_input_active = true;
                    Vector4f rect = e._current_target->GetArrangeRect();
                    Vector2f local_pos = e._mouse_position - rect.xy;
                    if (IsSceneCamera2D())
                    {
                        _canvas_camera_controller.Attach(Camera::sCurrent);
                        _canvas_camera_controller.BeginDrag(local_pos);
                    }
                    else
                    {
                        _camera_controller->_is_receive_input = true;
                        if (!restored_projection)
                            _camera_controller->ResetRoll();
                        _camera_input_last_mouse_pos = Input::GetGlobalMousePosAccurate();
                        _has_camera_input_last_mouse_pos = true;
                        SetCursor(NULL);
                    }
                }
            };
            static Render::RayTraceGI *ray_trace = nullptr;
            static Render::DDGIFeature *ddgi = nullptr;
            for (auto f : Render::RenderPipeline::Get().GetRenderer()->GetFeatures())
            {
                if (ray_trace == nullptr && f->GetType() == Render::RayTraceGI::StaticType())
                    ray_trace = dynamic_cast<Render::RayTraceGI *>(f);
                if (ddgi == nullptr)
                    ddgi = dynamic_cast<Render::DDGIFeature *>(f);
            }
            // 新增：抬起结束拖拽
            _source->OnMouseUp() += [this](UI::UIEvent &e)
            {
                if (e._key_code == EKey::kLBUTTON)
                {
                    if (auto editor = _terrain_editor.lock(); editor && editor->BrushEnabled())
                    {
                        Vector4f rect = e._current_target->GetArrangeRect();
                        _mouse_pos = e._mouse_position - rect.xy;
                        if (!TerrainPressIsCurrent())
                        {
                            CancelTerrainPress();
                        }
                        else
                        {
                            RequestTerrainBrushSample();
                            if (_terrain_pointer_down)
                                CompleteTerrainPress();
                        }
                        e._is_handled = true;
                        return;
                    }
                    if (_transform_gizmo->IsDragging())
                    {
                        _transform_gizmo->EndDrag();
                    }
                    else
                    {
                        Vector4f rect = e._current_target->GetArrangeRect();
                        Vector2f local_pos = e._mouse_position - rect.xy;
                        Vector2f render_pos = ViewToRenderPosition(local_pos);
                        const bool probe_picked = ddgi != nullptr && Camera::sCurrent != nullptr &&
                                                  ddgi->PickProbe(*Camera::sCurrent, render_pos);
                        if (ray_trace != nullptr)
                            ray_trace->_debug_pos = local_pos;
                        if (probe_picked)
                        {
                            Selection::AddAndRemovePreSelection(ddgi->GetSelectedProbeEntity(), 0u);
                            LOG_INFO("Pick DDGI probe: volume={}, index={}", ddgi->GetSelectedProbeEntity(),
                                     ddgi->GetSelectedProbeIndex());
                            return;
                        }
                        s_editor_layer->_pick.GetPickID((u16) render_pos.x, (u16) render_pos.y, [local_pos](ECS::Entity closest_entity,u32 submesh_index)
                        {
                            LOG_INFO("Pick entity: {},subidex: {} on pos {}", closest_entity, submesh_index, local_pos.ToString());
                            Selection::AddAndRemovePreSelection(closest_entity,submesh_index);
                        });
                    }
                }
                else if (e._key_code == EKey::kRBUTTON)
                {
                    _is_camera_input_active = false;
                    if (IsSceneCamera2D())
                    {
                        _canvas_camera_controller.EndDrag();
                    }
                    else
                    {
                        _camera_controller->_is_receive_input = false;
                        _has_camera_input_last_mouse_pos = false;
                        while (::ShowCursor(TRUE) < 0);
                    }
                }
            };
            _source->OnKeyDown() += [this](UI::UIEvent &e)
            {
                const auto terrain_editor = _terrain_editor.lock();
                auto *focused_element = UI::UIManager::Get()->GetFocusedElement();
                const auto *focused_input = dynamic_cast<const UI::InputBlock *>(focused_element);
                const bool text_input_active = focused_input != nullptr && focused_input->IsEditing();
                if (terrain_editor && terrain_editor->BrushEnabled() && IsSceneViewportFocused() && !text_input_active)
                {
                    const auto key = static_cast<i32>(e._key_code);
                    if (e._key_code == EKey::kF)
                    {
                        terrain_editor->BeginTemporarySmooth();
                        e._is_handled = true;
                        return;
                    }
                    if (key == 0xDB || key == 0xDD)
                    {
                        const bool increase = key == 0xDD;
                        if (Input::IsKeyDown(EKey::kSHIFT))
                            terrain_editor->AdjustBrushStrength(increase);
                        else
                            terrain_editor->AdjustBrushSize(increase);
                        e._is_handled = true;
                        return;
                    }
                }
                if (e._key_code == EKey::kW)
                {
                    _transform_gizmo->SetMode(EGizmoMode::kTranslate);
                }
                else if (e._key_code == EKey::kE)
                {
                    _transform_gizmo->SetMode(EGizmoMode::kRotate);
                }
                else if (e._key_code == EKey::kR)
                {
                    _transform_gizmo->SetMode(EGizmoMode::kScale);
                }
                else if (e._key_code == EKey::kQ && !Input::IsKeyDown(EKey::kRBUTTON))
                {
                    _transform_gizmo->ToggleSpace();
                }
                else if (e._key_code == EKey::kSHIFT)
                {
                    _camera_controller->Accelerate(true);
                }
            };
            _source->OnKeyUp() += [this](UI::UIEvent &e) {
                if (e._key_code == EKey::kSHIFT)
                {
                    _camera_controller->Accelerate(false);
                }
                if (e._key_code == EKey::kF)
                    if (auto editor = _terrain_editor.lock())
                        editor->EndTemporarySmooth();
            };
            _source->OnMouseScroll() += [this](UI::UIEvent &e)
            {
                if (_terrain_pointer_down)
                    CancelTerrainPress();
                _camera_controller->RestoreProjection();
                if (IsSceneCamera2D())
                {
                    _canvas_camera_controller.Attach(Camera::sCurrent);
                    _canvas_camera_controller.Zoom(e._scroll_delta);
                }
                else
                {
                    f32 d = _camera_controller->_base_camera_move_speed * 0.1f;
                    _camera_controller->_base_camera_move_speed += e._scroll_delta > 0.0f ? d : -d;
                    //LOG_INFO("Camera move speed: {}", _camera_controller->_base_camera_move_speed);
                }
            };

            _transform_gizmo = MakeScope<TransformGizmo>();
            DropHandler handler;
            handler._can_drop = [](const DragPayload &payload) -> bool
            {
                return payload._type == EDragType::kMesh || payload._type == EDragType::kPrefab ||
                       payload._type == EDragType::kCustomUserData;
            };
            handler._on_drop = [this](const DragPayload &payload, f32 x, f32 y)
            {
                LOG_INFO("SceneView {} drop", StaticEnum<EDragType>()->GetNameByEnum(payload._type));
                if (payload._type == EDragType::kCustomUserData && payload._data == nullptr)
                    return;
                auto *scene = SceneMgr::Get().ActiveScene();
                if (scene == nullptr)
                    return;
                if (payload._type == EDragType::kCustomUserData)
                {
                    const auto *place_payload = static_cast<const PlaceActorDragPayload *>(payload._data);
                    if (place_payload == nullptr)
                        return;

                    PlaceActorSpawnContext context;
                    context._scene = scene;
                    context._position = _drag_preview_pos;
                    _pending_place_actor_spawns.push_back({place_payload->_id, context._position, scene});
                    return;
                }
                if (payload._type == EDragType::kPrefab)
                {
                    Ref<PrefabAssetDocument> prefab = AssetSystem::Get().LoadSnapshot<PrefabAssetDocument>(payload._asset_guid);
                    if (prefab == nullptr)
                        return;
                    const SceneManagement::PrefabInstantiateResult result = SceneManagement::PrefabSystem::Instantiate(*scene, *prefab);
                    if (result._root == ECS::kInvalidEntity)
                        return;
                    if (auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(result._root))
                        transform->SetLocalPosition(_drag_preview_pos);
                    Selection::SetSelection(result._root);
                    return;
                }
                if (payload._type != EDragType::kMesh)
                    return;
                auto mesh = AssetSystem::Get().LoadSnapshot<Render::Mesh>(payload._asset_guid);
                if (mesh == nullptr)
                    return;
                _drag_preview_mesh = mesh;
                Vector<Ref<Render::Material>> mats;
                for (u16 i = 0; i < mesh->SubmeshCount(); i++)
                {
                    Ref<Render::Material> mat;
                    for (const auto &material_info : mesh->GetCacheMaterials())
                    {
                        if (material_info._slot != i)
                            continue;
                        if (!material_info._asset_guid.IsEmpty())
                            mat = AssetSystem::Get().LoadSnapshot<Render::Material>(material_info._asset_guid);
                        if (mat)
                            break;
                        const String local_id = Render::GetImportedMaterialLocalId(material_info);
                        for (const Guid &child_guid : AssetSystem::Get().Database().Children(payload._asset_guid))
                        {
                            const auto child = AssetSystem::Get().Database().Find(child_guid);
                            if (child && child->_sub_asset && child->_sub_asset->_local_id == local_id)
                                mat = AssetSystem::Get().LoadSnapshot<Render::Material>(child_guid);
                        }
                    }
                    mats.push_back(mat? mat : Render::Material::s_checker.lock());
                }
                ECS::Entity new_entity = ECS::kInvalidEntity;
                if (auto skeleton_mesh = std::dynamic_pointer_cast<Render::SkeletonMesh>(mesh); skeleton_mesh != nullptr)
                {
                    new_entity = scene->AddObject();
                    auto &component = scene->GetRegister().AddComponent<ECS::CSkeletonMesh>(new_entity);
                    component._p_mesh = std::move(skeleton_mesh);
                    component._p_mats = mats;
                    component._transformed_aabbs.resize(component._p_mesh->SubmeshCount() + 1u);
                }
                else
                {
                    new_entity = scene->AddObject(mesh, mats);
                }
                scene->GetRegister().GetComponent<ECS::TransformComponent>(new_entity)->_local_transform._position = _drag_preview_pos;
            };
            _source->SetDropHandler(handler);
        }
        void SceneView::SetTerrainEditor(const Ref<TerrainAssetEditor> &editor)
        {
            const auto previous = _terrain_editor.lock();
            if (previous && previous != editor)
            {
                _terrain_pointer_down = false;
                _terrain_has_last_sample = false;
                _terrain_press_snapshot.reset();
                _terrain_stroke_started = false;
                previous->DeactivateEditModeFromView();
            }
            _terrain_editor = editor;
            if (!editor)
            {
                _terrain_pointer_down = false;
                _terrain_has_last_sample = false;
                _terrain_press_snapshot.reset();
                _terrain_stroke_started = false;
            }
        }

        bool SceneView::IsTerrainEditorBound(const TerrainAssetEditor *editor) const
        {
            return editor != nullptr && _terrain_editor.lock().get() == editor;
        }

        bool SceneView::TryGetTerrainHoverSample(TerrainSample &sample) const
        {
            auto editor = _terrain_editor.lock();
            auto *scene = SceneMgr::Get().ActiveScene();
            if (!editor || !editor->BrushEnabled() || scene == nullptr)
                return false;
            const auto entity = editor->ResolveEditTarget(*scene);
            if (!scene->IsValidEntity(entity))
                return false;
            Vector2f local_position;
            Vector3f world_position;
            if (!TerrainBrushHit(_mouse_pos, local_position, world_position))
                return false;
            const auto *component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity);
            const auto terrain = component ? component->_terrain.Resolve() : nullptr;
            if (!terrain)
                return false;
            const TerrainData *data = &terrain->GetData();
            const u64 revision = AssetSystem::Get().GetHandle<TerrainAsset>(component->_terrain.GetGuid()).GetRevision();
            if (const TerrainData *working_data = nullptr; editor->TryGetWorkingTerrain(component->_terrain.GetGuid(), revision, working_data))
                data = working_data;
            return SampleSurface(*data, local_position, sample);
        }

        bool SceneView::TerrainBrushHit(Vector2f local_position, Vector2f &terrain_position, Vector3f &world_position) const
        {
            auto editor = _terrain_editor.lock();
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = _terrain_pointer_down ? _terrain_press_entity :
                (editor && scene ? editor->ResolveEditTarget(*scene) : ECS::kInvalidEntity);
            if (!editor || !editor->BrushEnabled() || !scene || !scene->IsValidEntity(entity) || !Camera::sCurrent ||
                local_position.x < 0.0f || local_position.y < 0.0f || local_position.x >= _view_size.x || local_position.y >= _view_size.y)
                return false;
            if (!editor->IsEditTarget(*scene, entity))
                return false;
            const auto *component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity);
            const auto terrain = component ? component->_terrain.Resolve() : nullptr;
            const Guid target_guid = _terrain_pointer_down ? _terrain_press_guid : editor->GetAssetGuid();
            if (!terrain || component->_terrain.GetGuid() != target_guid || !scene->IsEntityEnabled(entity) ||
                !scene->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(entity) || !component->_visible)
                return false;
            Vector3f translation;
            if (!ResolveTerrainTranslation(*scene, entity, translation))
                return false;
            const Ray ray{Camera::sCurrent->Position() - translation, Camera::sCurrent->ScreenToWorld(ViewToRenderPosition(local_position))};
            TerrainHit hit;
            const TerrainData *source_data = &terrain->GetData();
            const u64 revision = AssetSystem::Get().GetHandle<TerrainAsset>(target_guid).GetRevision();
            if (const TerrainData *working_data = nullptr;
                editor->TryGetWorkingTerrain(target_guid, revision, working_data))
                source_data = working_data;
            if (!RaycastTerrain(*source_data, ray, 100000.0f, hit))
                return false;
            terrain_position = {hit._sample._position.x, hit._sample._position.z};
            world_position = hit._sample._position + translation;
            return true;
        }

        bool SceneView::TerrainPressIsCurrent() const
        {
            const auto *scene = SceneMgr::Get().ActiveScene();
            const auto editor = _terrain_editor.lock();
            if (!_terrain_pointer_down || !_terrain_press_snapshot || !scene || scene->ID() != _terrain_press_scene || !editor ||
                Selection::FirstEntity() != _terrain_press_entity || editor->GetAssetGuid() != _terrain_press_guid ||
                !scene->IsValidEntity(_terrain_press_entity))
                return false;
            const auto *component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(_terrain_press_entity);
            return component && scene->IsEntityEnabled(_terrain_press_entity) &&
                scene->GetRegister().IsComponentEnabled<ECS::TerrainComponent>(_terrain_press_entity) && component->_visible &&
                component->_terrain.GetGuid() == _terrain_press_guid && component->_terrain.Resolve() == _terrain_press_snapshot &&
                editor->IsEditTarget(*scene, _terrain_press_entity) &&
                AssetSystem::Get().GetHandle<TerrainAsset>(_terrain_press_guid).GetRevision() == _terrain_press_revision &&
                AssetSystem::Get().Authoring().EditState(_terrain_press_guid)._revision == _terrain_press_edit_revision;
        }

        void SceneView::CancelTerrainPress()
        {
            if (auto editor = _terrain_editor.lock())
                editor->CancelStroke();
            _terrain_pointer_down = false;
            _terrain_has_last_sample = false;
            _terrain_press_snapshot.reset();
            _terrain_stroke_started = false;
        }

        void SceneView::CompleteTerrainPress()
        {
            auto editor = _terrain_editor.lock();
            if (!editor || !_terrain_pointer_down)
                return;
            if (!TerrainPressIsCurrent())
            {
                CancelTerrainPress();
                return;
            }
            if (_terrain_stroke_started && editor->IsStrokeActive())
            {
                Vector2f terrain_position;
                Vector3f world_position;
                if (TerrainBrushHit(_mouse_pos, terrain_position, world_position))
                {
                    _terrain_last_sample_position = terrain_position;
                    _terrain_has_last_sample = true;
                }
                else
                    editor->BreakStrokePath();
                editor->FinishStroke(_terrain_last_sample_position, Input::IsKeyDown(EKey::kSHIFT));
            }
            _terrain_pointer_down = false;
            _terrain_press_snapshot.reset();
            _terrain_has_last_sample = false;
            _terrain_stroke_started = false;
        }

        void SceneView::RequestTerrainBrushSample()
        {
            auto editor = _terrain_editor.lock();
            auto *scene = SceneMgr::Get().ActiveScene();
            Vector2f terrain_position;
            Vector3f world_position;
            if (!_terrain_pointer_down || !scene || !editor)
                return;
            if (!TerrainPressIsCurrent())
            {
                CancelTerrainPress();
                return;
            }
            if (_terrain_stroke_started)
                return;
            if (!TerrainBrushHit(_mouse_pos, terrain_position, world_position))
                return;
            _terrain_stroke_started = editor->BeginStroke(*scene, _terrain_press_entity, terrain_position);
            if (!_terrain_stroke_started)
            {
                CancelTerrainPress();
                return;
            }
            _terrain_last_sample_position = terrain_position;
            _terrain_has_last_sample = true;
        }

        void SceneView::UpdateTerrainBrush(f32 dt)
        {
            const auto editor = _terrain_editor.lock();
            if (!editor)
                return;
            if (const auto *foliage_panel = dynamic_cast<FoliageToolPanel *>(DockManager::Get().FindDockWindow("Ailu::Editor::FoliageToolPanel"));
                foliage_panel != nullptr && foliage_panel->Session().BrushEnabled())
            {
                if (_terrain_pointer_down || editor->IsStrokeActive())
                    CancelTerrainPress();
                return;
            }
            if (Input::IsKeyDownAccurate(EKey::kESCAPE) && editor->IsEditModeActive())
            {
                if (_terrain_pointer_down || editor->IsStrokeActive())
                    CancelTerrainPress();
                else
                    editor->ExitEditMode();
                return;
            }
            if (Application::Get()._is_playing_mode || !editor->BrushEnabled() ||
                (_terrain_pointer_down && (!TerrainPressIsCurrent() || UI::UIManager::Get()->_capture_target != _source)))
            {
                if (_terrain_pointer_down || editor->IsStrokeActive())
                    CancelTerrainPress();
                return;
            }
            if (_terrain_pointer_down && !Input::IsKeyDown(EKey::kLBUTTON))
                CompleteTerrainPress();
            if (_terrain_pointer_down)
            {
                Vector2f terrain_position;
                Vector3f stroke_world_position;
                if (!TerrainPressIsCurrent())
                {
                    CancelTerrainPress();
                    return;
                }
                if (TerrainBrushHit(_mouse_pos, terrain_position, stroke_world_position))
                {
                    if (!_terrain_stroke_started)
                        RequestTerrainBrushSample();
                    if (_terrain_stroke_started && editor->IsStrokeActive())
                    {
                        editor->ContinueStroke(terrain_position, dt, Input::IsKeyDown(EKey::kSHIFT));
                        _terrain_last_sample_position = terrain_position;
                        _terrain_has_last_sample = true;
                    }
                }
                else if (_terrain_stroke_started)
                {
                    editor->BreakStrokePath();
                    _terrain_has_last_sample = false;
                }
            }
            auto *ui_manager = UI::UIManager::Get();
            if (!_is_camera_input_active && ui_manager != nullptr && ui_manager->_hover_target == _source)
            {
                Vector2f center;
                Vector3f ignored_world_position;
                auto *scene = SceneMgr::Get().ActiveScene();
                const auto entity = scene != nullptr ? editor->ResolveEditTarget(*scene) : ECS::kInvalidEntity;
                if (scene != nullptr && scene->IsValidEntity(entity) && TerrainBrushHit(_mouse_pos, center, ignored_world_position))
                {
                    const auto *component = scene->GetRegister().GetComponent<ECS::TerrainComponent>(entity);
                    const auto terrain = component ? component->_terrain.Resolve() : nullptr;
                    Vector3f translation;
                    if (terrain && ResolveTerrainTranslation(*scene, entity, translation))
                    {
                        const TerrainData *data = &terrain->GetData();
                        const u64 revision = AssetSystem::Get().GetHandle<TerrainAsset>(component->_terrain.GetGuid()).GetRevision();
                        if (const TerrainData *working_data = nullptr;
                            editor->TryGetWorkingTerrain(component->_terrain.GetGuid(), revision, working_data))
                            data = working_data;
                        const auto &settings = editor->BrushSettings();
                        const Color color = Input::IsKeyDown(EKey::kSHIFT) ? Color(1.0f, 0.55f, 0.12f, 1.0f) :
                            Color(0.35f, 0.85f, 0.95f, 1.0f);
                        const auto draw_ring = [&](f32 radius)
                        {
                            constexpr u32 kRingSegments = 64u;
                            Vector3f previous;
                            bool previous_valid = false;
                            for (u32 index = 0u; index <= kRingSegments; ++index)
                            {
                                const f32 angle = Math::kTwoPi * index / kRingSegments;
                                TerrainSample sample;
                                const Vector2f position{center.x + std::cos(angle) * radius, center.y + std::sin(angle) * radius};
                                const bool valid = SampleSurface(*data, position, sample);
                                if (valid)
                                {
                                    const Vector3f point = sample._position + translation + Vector3f(0.0f, 0.03f, 0.0f);
                                    if (previous_valid)
                                        Render::Gizmo::DrawLine(previous, point, color);
                                    previous = point;
                                }
                                previous_valid = valid;
                            }
                        };
                        draw_ring(settings._radius);
                        if (settings._profile != ETerrainBrushProfile::kHard && settings._hardness > 0.0f)
                            draw_ring(settings._radius * settings._hardness);
                    }
                }
            }
        }

        void SceneView::ProcessPendingPlaceActorSpawns()
        {
            auto *active_scene = SceneMgr::Get().ActiveScene();
            for (const auto &pending_spawn : _pending_place_actor_spawns)
            {
                if (active_scene == nullptr || active_scene != pending_spawn._scene)
                    continue;

                PlaceActorSpawnContext context;
                context._scene = active_scene;
                context._position = pending_spawn._position;
                const ECS::Entity new_entity = PlaceActorRegistry::Get().Spawn(pending_spawn._id, context);
                if (new_entity != ECS::kInvalidEntity)
                    Selection::SetSelection(new_entity);
            }
            _pending_place_actor_spawns.clear();
        }

        bool SceneView::FoliageBrushHit(Vector2f local_position, Vector3f &world_position, Vector3f &world_normal) const
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr || Camera::sCurrent == nullptr || local_position.x < 0.0f || local_position.y < 0.0f ||
                local_position.x >= _view_size.x || local_position.y >= _view_size.y)
                return false;
            const Ray ray{Camera::sCurrent->Position(), Camera::sCurrent->ScreenToWorld(ViewToRenderPosition(local_position))};
            FoliageSurfaceSample sample{};
            if (!RaycastFoliageSurface(*scene, ray, 100000.0f, sample) || !sample._hit)
                return false;
            world_position = sample._position_ws;
            world_normal = sample._normal_ws;
            return true;
        }

        bool SceneView::FoliagePressIsCurrent() const
        {
            auto *panel = dynamic_cast<FoliageToolPanel *>(DockManager::Get().FindDockWindow("Ailu::Editor::FoliageToolPanel"));
            auto *scene = SceneMgr::Get().ActiveScene();
            if (!_foliage_pointer_down || panel == nullptr || scene == nullptr || scene->ID() != _foliage_press_scene ||
                scene->FindEntity(_foliage_press_guid) != _foliage_press_entity ||
                !scene->IsValidEntity(_foliage_press_entity) || scene->IsEntityPendingDelete(_foliage_press_entity))
                return false;
            return scene->GetRegister().GetComponent<ECS::FoliageComponent>(_foliage_press_entity) != nullptr;
        }

        void SceneView::CancelFoliageStroke()
        {
            auto *panel = dynamic_cast<FoliageToolPanel *>(DockManager::Get().FindDockWindow("Ailu::Editor::FoliageToolPanel"));
            auto *scene = SceneMgr::Get().ActiveScene();
            if (panel != nullptr && scene != nullptr && scene->ID() == _foliage_press_scene)
                panel->Session().CancelStroke(*scene);
            _foliage_pointer_down = false;
            _foliage_stroke_started = false;
            _foliage_has_last_sample = false;
            _foliage_sample_timer = 0.0f;
        }

        void SceneView::CompleteFoliageStroke()
        {
            auto *panel = dynamic_cast<FoliageToolPanel *>(DockManager::Get().FindDockWindow("Ailu::Editor::FoliageToolPanel"));
            auto *scene = SceneMgr::Get().ActiveScene();
            if (panel == nullptr || scene == nullptr || !FoliagePressIsCurrent())
            {
                CancelFoliageStroke();
                return;
            }
            if (_foliage_stroke_started && panel->Session().IsStrokeActive())
                panel->Session().EndStroke(*scene, true);
            _foliage_pointer_down = false;
            _foliage_stroke_started = false;
            _foliage_has_last_sample = false;
            _foliage_sample_timer = 0.0f;
        }

        void SceneView::UpdateFoliageBrush(f32 dt)
        {
            auto *panel = dynamic_cast<FoliageToolPanel *>(DockManager::Get().FindDockWindow("Ailu::Editor::FoliageToolPanel"));
            auto *scene = SceneMgr::Get().ActiveScene();
            auto *ui_manager = UI::UIManager::Get();
            if (panel == nullptr || scene == nullptr)
            {
                if (_foliage_pointer_down)
                    CancelFoliageStroke();
                return;
            }
            auto &session = panel->Session();
            auto &settings = session.Settings();
            const auto terrain_editor = _terrain_editor.lock();
            if ((terrain_editor && terrain_editor->BrushEnabled()) || Application::Get()._is_playing_mode)
            {
                if (_foliage_pointer_down)
                    CancelFoliageStroke();
                return;
            }
            if (Input::IsKeyDownAccurate(EKey::kESCAPE))
            {
                if (_foliage_pointer_down || session.IsStrokeActive())
                    CancelFoliageStroke();
                else if (session.BrushEnabled())
                {
                    session.SetBrushEnabled(false);
                }
                return;
            }
            if (!session.BrushEnabled())
            {
                if (_foliage_pointer_down)
                    CancelFoliageStroke();
                return;
            }
            if (Input::IsKeyJustPressed(static_cast<EKey>(0xDB)))
                settings._radius = std::max(0.25f, settings._radius * 0.9f);
            if (Input::IsKeyJustPressed(static_cast<EKey>(0xDD)))
                settings._radius = std::min(32.0f, settings._radius * 1.1f);
            if (_foliage_pointer_down && (!FoliagePressIsCurrent() || (ui_manager != nullptr && ui_manager->_capture_target != _source)))
            {
                CancelFoliageStroke();
                return;
            }
            if (_foliage_pointer_down && !Input::IsKeyDown(EKey::kLBUTTON))
                CompleteFoliageStroke();
            if (!_foliage_pointer_down && Input::IsKeyDown(EKey::kLBUTTON) && !_is_camera_input_active &&
                ui_manager != nullptr && ui_manager->_hover_target == _source)
            {
                Vector3f hit_position, hit_normal;
                if (FoliageBrushHit(_mouse_pos, hit_position, hit_normal))
                {
                    ECS::Entity target = scene->FindEntity(panel->TargetEntityGuid());
                    if (target == ECS::kInvalidEntity || scene->GetRegister().GetComponent<ECS::FoliageComponent>(target) == nullptr)
                    {
                        target = ECS::kInvalidEntity;
                        for (const ECS::Entity selected : Selection::SelectedEntities())
                        {
                            if (scene->IsValidEntity(selected) && scene->GetRegister().GetComponent<ECS::FoliageComponent>(selected) != nullptr)
                            {
                                target = selected;
                                break;
                            }
                        }
                    }
                    if (target != ECS::kInvalidEntity && session.BeginStroke(*scene, target, hit_position, hit_normal))
                    {
                        _foliage_pointer_down = true;
                        _foliage_stroke_started = true;
                        _foliage_press_scene = scene->ID();
                        _foliage_press_entity = target;
                        _foliage_press_guid = scene->GetEntityGuid(target);
                        _foliage_last_sample_world = hit_position;
                        _foliage_has_last_sample = true;
                        _foliage_sample_timer = 0.0f;
                        session.ApplySample(*scene, hit_position, hit_normal, Input::IsKeyDown(EKey::kSHIFT));
                    }
                }
            }
            if (_foliage_pointer_down && FoliagePressIsCurrent())
            {
                Vector3f hit_position, hit_normal;
                if (FoliageBrushHit(_mouse_pos, hit_position, hit_normal))
                {
                    _foliage_sample_timer += dt;
                    const f32 spacing = std::max(0.25f, settings._radius * 0.25f);
                    const f32 moved = Distance(hit_position, _foliage_last_sample_world);
                    if (!_foliage_has_last_sample || moved >= spacing || _foliage_sample_timer >= 0.05f)
                    {
                        session.ApplySample(*scene, hit_position, hit_normal, Input::IsKeyDown(EKey::kSHIFT));
                        _foliage_last_sample_world = hit_position;
                        _foliage_has_last_sample = true;
                        _foliage_sample_timer = 0.0f;
                    }
                }
                else
                {
                    _foliage_has_last_sample = false;
                }
            }
            if (!_is_camera_input_active && ui_manager != nullptr && ui_manager->_hover_target == _source)
            {
                Vector3f center;
                Vector3f center_normal;
                if (FoliageBrushHit(_mouse_pos, center, center_normal))
                {
                    const bool erase_preview = Input::IsKeyDown(EKey::kSHIFT) || settings._mode == EFoliageBrushMode::kErase;
                    const Color color = erase_preview ? Color(1.0f, 0.55f, 0.12f, 1.0f) : Color(0.35f, 0.85f, 0.95f, 1.0f);
                    const auto draw_ring = [&](f32 ring_radius)
                    {
                        constexpr u32 kRingSegments = 64u;
                        Vector3f previous;
                        bool previous_valid = false;
                        for (u32 index = 0u; index <= kRingSegments; ++index)
                        {
                            const f32 angle = Math::kTwoPi * index / kRingSegments;
                            const Vector2f xz{center.x + std::cos(angle) * ring_radius, center.z + std::sin(angle) * ring_radius};
                            FoliageSurfaceSample sample{};
                            const bool valid = SampleFoliageSurface(*scene, xz, center.y, std::max(8.0f, settings._radius * 3.0f), sample);
                            if (valid)
                            {
                                const Vector3f point = sample._position_ws + Vector3f(0.0f, 0.03f, 0.0f);
                                if (previous_valid)
                                    Render::Gizmo::DrawLine(previous, point, color);
                                previous = point;
                            }
                            previous_valid = valid;
                        }
                    };
                    draw_ring(settings._radius);
                    if (settings._hardness > 0.0f && settings._hardness < 1.0f)
                        draw_ring(settings._radius * settings._hardness);
                    Render::Gizmo::DrawLine(center + Vector3f(0.0f, 0.03f, 0.0f),
                                            center + center_normal * 0.6f + Vector3f(0.0f, 0.03f, 0.0f), color);
                }
            }
        }

        void SceneView::Update(f32 dt)
        {
            RenderView::Update(dt);
            if (_scene_toolbar_theme_revision != g_editor_ui_theme.Revision())
            {
                _scene_toolbar_theme_revision = g_editor_ui_theme.Revision();
                ApplySceneToolbarButtonStyle(_btn_2d, false);
                ApplySceneToolbarButtonStyle(_btn_perspective, false);
                ApplySceneToolbarSmallButtonStyle(_btn_snap, false);
                const bool taa_enabled = Camera::sCurrent != nullptr && Camera::sCurrent->_anti_aliasing == Render::EAntiAliasing::kTAA;
                ApplySceneToolbarButtonStyle(_btn_taa_test, taa_enabled);
                ApplySceneToolbarButtonStyle(_btn_motion_vector_debug, _is_motion_vector_debug_enabled);
                ApplySceneToolbarButtonStyle(_btn_camera_settings, _camera_settings_panel != nullptr && _camera_settings_panel->IsVisible());
                ApplySunVisibilityDebugStyle(_sun_visibility_debug_frame, _sun_visibility_debug_label);
                _is_scene_toolbar_state_dirty = true;
            }
            UpdateTerrainBrush(dt);
            UpdateFoliageBrush(dt);
            if (Application::Get()._is_playing_mode)
            {
                auto &pipeline = Render::RenderPipeline::Get();
                if (auto *scene_camera = Camera::sScene)
                {
                    UpdateCameraOutputSize(dt, scene_camera);
                    const auto output_size = scene_camera->OutputSize();
                    if (_play_mode_scene_texture == nullptr || _play_mode_scene_texture->Width() != output_size.x ||
                        _play_mode_scene_texture->Height() != output_size.y)
                        _play_mode_scene_texture = Render::RenderTexture::Create(static_cast<u16>(output_size.x), static_cast<u16>(output_size.y),
                                                                                 "PlayModeSceneView");
                    pipeline.SetPreviewCamera(scene_camera, _play_mode_scene_texture.get());
                    SetSource(_play_mode_scene_texture.get());
                }
                else
                    pipeline.SetPreviewCamera(nullptr, nullptr);
                _camera_preview->SetTexture(nullptr);
                _camera_preview_frame->_visibility = UI::EVisibility::kHide;
                _camera_preview_frame->SetVisible(false);
                UpdateSunVisibilityDebug();
                return;
            }
            Camera::sCurrent = Camera::sScene;
            UpdateCameraPreview();
            UpdateCameraOutputSize(dt);
            UpdateSuperResolutionStatus();
            SetSource(Render::RenderPipeline::Get().GetTarget(0));
            UpdateSunVisibilityDebug();
            UpdateDragPreview();
            UpdateSceneToolbarBackdrop();
            if (Render::Camera::sCurrent)
            {
                auto rect = _source->GetArrangeRect();
                s_editor_layer->_viewport_size = Vector2f{rect.z, rect.w};
            }
            _transform_gizmo->SetSceneViewFocused(IsSceneViewportFocused());
            UpdateSceneToolbarState();
            if (_scene_status != nullptr)
            {
                const auto *scene = SceneMgr::Get().ActiveScene();
                const String status = std::format("{} | {} objects | {} selected",
                    IsSceneCamera2D() ? "2D" : "Persp", scene != nullptr ? scene->EntityNum() : 0u,
                    Selection::SelectedEntities().size());
                if (_scene_status_text->GetText() != status) _scene_status_text->SetText(status, false);
                const auto &colors = g_editor_ui_theme._colors;
                Color chip_background = colors._surface;
                chip_background.a = 0.9f;
                auto &style = _scene_status->GetStyleOverride();
                if (!NearbyEqual(_scene_status->_bg_color, chip_background))
                {
                    _scene_status->_bg_color = chip_background;
                    style.SetBackground(MakeSceneToolbarBrush(chip_background));
                    style.SetBorderColor(colors._border);
                    _scene_status->InvalidateStyle();
                    _scene_status_text->GetStyleOverride().SetContentColor(colors._text_primary);
                    _scene_status_text->InvalidateStyle();
                }
            }
            if (_transform_gizmo->IsDragging())
            {
                if (const auto *window = _content_widget->Parent())
                {
                    const auto [client_x, client_y] = window->GetClientPosition();
                    const Vector2f client_origin(static_cast<f32>(client_x), static_cast<f32>(client_y));
                    _mouse_pos = Input::GetGlobalMousePosAccurate() - client_origin - _source->GetArrangeRect().xy;
                }
            }
            _transform_gizmo->Update(dt, ViewToRenderPosition(_mouse_pos),Camera::sCurrent);
            _transform_gizmo->Draw();
            if (_drag_preview_mesh)
            {
                if (_drag_preview_material == nullptr)
                {
                    auto standard_material = Render::Material::s_standard_forward_lit.lock();
                    _drag_preview_material = CreatePerObjectPreviewMaterial(standard_material.get());
                }
                Render::Gizmo::DrawPreviewMesh(_drag_preview_mesh.get(), MatrixTranslation(_drag_preview_pos),
                                               _drag_preview_material.get());
            }
            ProcessCameraInput(dt);
            if (_camera_settings_panel != nullptr && _camera_settings_panel->IsVisible())
                UpdateSceneCameraTransformSettings();
        }
        void SceneView::TickBackground(f32 dt)
        {
            (void) dt;
            ProcessPendingPlaceActorSpawns();
            if (ContentWidget()->_visibility == UI::EVisibility::kVisible)
                return;
            Render::RenderPipeline::Get().SetPreviewCamera(nullptr, nullptr);
        }

        void SceneView::UpdateDragPreview()
        {
            static Guid s_last_drag_asset = Guid::EmptyGuid();
            static Render::Mesh *s_last_preview_mesh = nullptr;
            static bool s_logged_preview_position = false;
            const auto &payload = DragDropManager::Get().GetPayload();
            const bool is_mesh_drag = DragDropManager::Get().IsDragging(EDragType::kMesh);
            const bool is_place_actor_drag = DragDropManager::Get().IsDragging(EDragType::kCustomUserData);
            if (!is_mesh_drag && !is_place_actor_drag)
            {
                _drag_preview_mesh = nullptr;
                _drag_preview_material = nullptr;
                s_last_drag_asset = Guid::EmptyGuid();
                s_last_preview_mesh = nullptr;
                s_logged_preview_position = false;
                return;
            }

            const Guid asset = is_mesh_drag && payload ? payload->_asset_guid : Guid::EmptyGuid();
            _drag_preview_mesh = !asset.IsEmpty() ? AssetSystem::Get().LoadSnapshot<Render::Mesh>(asset) : nullptr;
            if (is_mesh_drag && (asset != s_last_drag_asset || _drag_preview_mesh.get() != s_last_preview_mesh))
            {
                auto *vertex_buffer = _drag_preview_mesh != nullptr ? _drag_preview_mesh->GetVertexBuffer().get() : nullptr;
                auto *index_buffer = _drag_preview_mesh != nullptr && _drag_preview_mesh->SubmeshCount() > 0u
                                         ? _drag_preview_mesh->GetIndexBuffer().get()
                                         : nullptr;
                LOG_INFO("[SceneView] DragPreview type={} asset={} obj={} mesh={} submeshes={} vb={} vb_ready={} ib={} ib_ready={}",
                         payload ? StaticEnum<EDragType>()->GetNameByEnum(payload->_type) : "<none>",
                         asset.ToString(),
                         _drag_preview_mesh ? _drag_preview_mesh->Name() : "<null>",
                         _drag_preview_mesh != nullptr ? _drag_preview_mesh->Name() : "<null>",
                         _drag_preview_mesh != nullptr ? _drag_preview_mesh->SubmeshCount() : 0u,
                         reinterpret_cast<std::uintptr_t>(vertex_buffer),
                         vertex_buffer != nullptr && vertex_buffer->IsReady(),
                         reinterpret_cast<std::uintptr_t>(index_buffer),
                         index_buffer != nullptr && index_buffer->IsReady());
                s_last_drag_asset = asset;
                s_last_preview_mesh = _drag_preview_mesh.get();
            }
            if ((is_mesh_drag && _drag_preview_mesh == nullptr) || Camera::sCurrent == nullptr)
                return;

            const Vector4f rect = _source->GetArrangeRect();
            _mouse_pos = Input::GetMousePos(Application::FocusedWindow()) - rect.xy;
            const Ray ray{Camera::sCurrent->Position(), Camera::sCurrent->ScreenToWorld(ViewToRenderPosition(_mouse_pos))};
            Vector3f position = Vector3f::kZero;
            bool has_position = false;
            auto *scene = SceneMgr::Get().ActiveScene();
            if (scene != nullptr)
            {
                const auto hit = scene->Pick(ray);
                if (hit != ECS::kInvalidEntity)
                {
                    auto *static_mesh = scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(hit);
                    if (static_mesh != nullptr && !static_mesh->_transformed_aabbs.empty())
                    {
                        const auto &box = static_mesh->_transformed_aabbs[0];
                        const Vector3f p = box.Center() + Vector3f(0.0f, box.GetHalfAxisLength().y, 0.0f);
                        has_position = Plane{p, Vector3f::kUp}.Intersect(ray._start, ray._dir, position);
                    }
                }
            }
            if (!has_position)
            {
                has_position = Plane{Vector3f::kZero, Vector3f::kUp}.Intersect(ray._start, ray._dir, position);
                if (!has_position)
                    position = ray._start + ray._dir * 10.0f;
            }
            if (_drag_preview_mesh != nullptr)
                position.y += _drag_preview_mesh->BoundBox()[0].GetHalfAxisLength().y;
            _drag_preview_pos = position;
            if (!s_logged_preview_position)
            {
                LOG_INFO("[SceneView] DragPreview placement world={} screen={} camera={}", _drag_preview_pos.ToString(),
                         Camera::sCurrent->WorldToScreen(_drag_preview_pos).ToString(), Camera::sCurrent->Position().ToString());
                s_logged_preview_position = true;
            }
        }
        void SceneView::BuildSceneToolbar()
        {
            if (_view_canvas == nullptr)
                return;

            _scene_toolbar_bg = _view_canvas->AddChild<UI::Border>();
            _scene_toolbar_bg->Thickness(1.0f);
            _scene_toolbar_bg->CornerRadius(5.0f);
            _scene_toolbar_bg->_bg_color = g_editor_ui_theme._colors._surface;
            _scene_toolbar_bg->_border_color = g_editor_ui_theme._colors._border;
            _scene_toolbar_bg->GetStyleOverride().SetCornerRadius(8.0f);
            _scene_toolbar_bg->GetStyleOverride().SetBorderColor(g_editor_ui_theme._colors._border);
            _scene_toolbar_bg->GetStyleOverride().SetBorderWidth(1.0f);
            _scene_toolbar_bg->GetSlotAs<UI::CanvasSlot>().Position({kSceneToolbarLeft, kSceneToolbarTop});

            _scene_toolbar = _scene_toolbar_bg->AddChild<UI::HorizontalBox>();
            _scene_toolbar->SetPadding(UI::Padding(6.0f, 3.0f, 6.0f, 3.0f));
            _scene_toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);

            _btn_2d = _scene_toolbar->AddChild<UI::Button>("2D");
            _btn_2d->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarButtonWidth, 24.0f})
                    .Margin(UI::Padding(0.0f, 0.0f, kSceneToolbarButtonGap, 0.0f));
            _btn_2d->OnMouseClick() += [this](UI::UIEvent &e)
            {
                SetSceneCamera2DOrthographic(_scene_2d_orientation);
                e._is_handled = true;
            };
            _dropdown_2d_orientation = _scene_toolbar->AddChild<UI::Dropdown>(Vector<String>{"XY", "-X", "-Y", "-Z"});

            _dropdown_2d_orientation->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarDropdownWidth, 24.0f})
                    .Margin(UI::Padding(0.0f, 0.0f, kSceneToolbarButtonGap, 0.0f));
            _dropdown_2d_orientation->SetSelectedIndex(SceneView2DOrientationToIndex(_scene_2d_orientation));
            _dropdown_2d_orientation->_on_selected_changed += [this](i32 index)
            {
                _scene_2d_orientation = SceneView2DOrientationFromIndex(index);
                if (IsSceneCamera2D())
                    SetSceneCamera2DOrthographic(_scene_2d_orientation);
            };

            _btn_perspective = _scene_toolbar->AddChild<UI::Button>("Persp");
            _btn_perspective->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarButtonWidth, 24.0f})
                    .Margin(UI::Padding(0.0f, 0.0f, kSceneToolbarButtonGap, 0.0f));
            _btn_perspective->OnMouseClick() += [this](UI::UIEvent &e)
            {
                SetSceneCameraPerspective();
                e._is_handled = true;
            };

            _btn_snap = _scene_toolbar->AddChild<UI::Button>("Snap");
            _btn_snap->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarSmallButtonWidth, 24.0f});
            _btn_snap->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (_transform_gizmo)
                {
                    _transform_gizmo->SetSnapEnabled(!_transform_gizmo->IsSnapEnabled());
                    _is_scene_toolbar_state_dirty = true;
                    UpdateSceneToolbarState();
                }
                e._is_handled = true;
            };

            _btn_taa_test = _scene_toolbar->AddChild<UI::Button>("TAA");
            _btn_taa_test->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarButtonWidth, 24.0f});
            _btn_taa_test->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (Camera::sCurrent != nullptr)
                {
                    const bool enable_jitter = Camera::sCurrent->_anti_aliasing != Render::EAntiAliasing::kTAA;
                    Camera::sCurrent->_anti_aliasing = enable_jitter ? Render::EAntiAliasing::kTAA
                                                                       : Render::EAntiAliasing::kNone;
                    Camera::sCurrent->MarkDirty();
                    Camera::sCurrent->EnableTemporalDebugFrames();
                    _btn_taa_test->SetText("TAA");
                    ApplySceneToolbarButtonStyle(_btn_taa_test, enable_jitter);
                }
                e._is_handled = true;
            };

            _btn_motion_vector_debug = _scene_toolbar->AddChild<UI::Button>("Motion");
            _btn_motion_vector_debug->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill)
                    .Size({kSceneToolbarButtonWidth, 24.0f});
            ApplySceneToolbarButtonStyle(_btn_motion_vector_debug, false);
            _btn_motion_vector_debug->OnMouseClick() += [this](UI::UIEvent &e)
            {
                _is_motion_vector_debug_enabled = !_is_motion_vector_debug_enabled;
                if (s_renderer != nullptr)
                    s_renderer->SetMotionVectorDebugView(_is_motion_vector_debug_enabled);
                ApplySceneToolbarButtonStyle(_btn_motion_vector_debug, _is_motion_vector_debug_enabled);
                e._is_handled = true;
            };

            BuildSceneCameraSettings();
            _scene_status = _view_canvas->AddChild<UI::Border>();
            _scene_status->Name("SceneViewportStatus");
            _scene_status->GetStyleOverride().SetBorderWidth(1.0f);
            _scene_status->GetStyleOverride().SetCornerRadius(7.0f);
            _scene_status->SetPadding(UI::Padding(7.0f, 3.0f, 7.0f, 3.0f));
            _scene_status_text = _scene_status->AddChild<UI::Text>();
            _scene_status_text->FontSize(11.0f);
            _scene_status_text->SetFontRole(UI::EUIFontRole::kMonospace);
            _scene_status_text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            UpdateSceneToolbarLayout();
            UpdateSceneToolbarState();
        }

        void SceneView::BuildSceneCameraSettings()
        {
            _btn_camera_settings = _view_canvas->AddChild<EditorIconButton>(EEditorIcon::Camera, "Camera");
            _btn_camera_settings->Name("SceneCameraSettings");
            _btn_camera_settings->GetSlotAs<UI::CanvasSlot>()
                    .Position({12.0f, kSceneToolbarTop})
                    .Size({92.0f, 28.0f});
            ApplySceneToolbarButtonStyle(_btn_camera_settings, false);
            _btn_camera_settings->OnMouseClick() += [this](UI::UIEvent &e)
            {
                const bool open = _camera_settings_panel != nullptr && !_camera_settings_panel->IsVisible();
                if (_camera_settings_panel != nullptr)
                    _camera_settings_panel->SetVisible(open);
                if (open)
                    UpdateSceneCameraSettings();
                ApplySceneToolbarButtonStyle(_btn_camera_settings, open);
                e._is_handled = true;
            };

            _camera_settings_panel = _view_canvas->AddChild<UI::Border>();
            _camera_settings_panel->GetSlotAs<UI::CanvasSlot>()
                    .Position({12.0f, kSceneToolbarTop + 34.0f})
                    .Size({276.0f, 348.0f});
            _camera_settings_panel->Thickness(1.0f);
            _camera_settings_panel->CornerRadius(5.0f);
            _camera_settings_panel->_bg_color = Color(0.06f, 0.07f, 0.09f, 0.94f);
            _camera_settings_panel->_border_color = Color(1.0f, 1.0f, 1.0f, 0.20f);
            _camera_settings_panel->GetStyleOverride().SetBackground(MakeSceneToolbarBrush(_camera_settings_panel->_bg_color));
            _camera_settings_panel->GetStyleOverride().SetBorderColor(_camera_settings_panel->_border_color);
            _camera_settings_panel->GetStyleOverride().SetBorderWidth(1.0f);
            _camera_settings_panel->GetStyleOverride().SetCornerRadius(5.0f);

            auto *settings_scroll = _camera_settings_panel->AddChild<UI::ScrollView>();
            settings_scroll->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            UIControlVisual transparent_scroll_visual;
            transparent_scroll_visual._background._type = EUIBrushType::kNone;
            auto &scroll_style = settings_scroll->GetStyleOverride();
            scroll_style.SetNormal(transparent_scroll_visual);
            scroll_style.SetHovered(transparent_scroll_visual);
            scroll_style.SetFocused(transparent_scroll_visual);
            scroll_style.SetDisabled(transparent_scroll_visual);
            auto *content = settings_scroll->AddChild<UI::VerticalBox>();
            content->SetPadding(UI::Padding(10.0f, 8.0f, 10.0f, 8.0f));
            content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto *title = content->AddChild<UI::Text>("Scene Camera");
            title->FontSize(15.0f);
            title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            auto add_vector_row = [content](const String &label, UI::InputBlock **inputs)
            {
                auto *row = content->AddChild<UI::HorizontalBox>();
                row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
                row->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({58.0f, 0.0f});
                for (u32 axis = 0; axis < 3; ++axis)
                {
                    auto *input = row->AddChild<UI::InputBlock>("0.00");
                    input->GetSlotAs<UI::LinearSlot>()
                            .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
                    inputs[axis] = input;
                }
            };
            add_vector_row("Position", _camera_position_inputs);
            add_vector_row("Rotation°", _camera_rotation_inputs);
            for (u32 axis = 0; axis < 3; ++axis)
            {
                _camera_position_inputs[axis]->_on_content_changed += [this, axis](String value)
                {
                    Camera *camera = Camera::sCurrent;
                    const auto parsed = StringUtils::ParseFloat(value);
                    if (camera == nullptr || !parsed.has_value() || !std::isfinite(*parsed))
                        return;
                    Vector3f position = camera->Position();
                    position[axis] = *parsed;
                    SetSceneCameraTransform(position, camera->Rotation());
                };
                _camera_rotation_inputs[axis]->_on_content_changed += [this, axis](String value)
                {
                    Camera *camera = Camera::sCurrent;
                    const auto parsed = StringUtils::ParseFloat(value);
                    if (camera == nullptr || !parsed.has_value() || !std::isfinite(*parsed))
                        return;
                    Vector3f rotation = Quaternion::EulerAngles(camera->Rotation());
                    rotation[axis] = *parsed;
                    SetSceneCameraTransform(camera->Position(), Quaternion::EulerAngles(rotation));
                };
            }
            auto *frustum_title = content->AddChild<UI::Text>("Frustum");
            frustum_title->FontSize(12.0f);
            frustum_title->_color = Color(0.72f, 0.76f, 0.82f, 1.0f);
            frustum_title->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 20.0f});

            auto add_float_row = [content](const String &label, const String &value, UI::HorizontalBox **out_row)
            {
                auto *row = content->AddChild<UI::HorizontalBox>();
                if (out_row != nullptr)
                    *out_row = row;
                row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
                row->AddChild<UI::Text>(label)->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
                auto *input = row->AddChild<UI::InputBlock>(value);
                input->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
                return input;
            };

            _camera_fov_input = add_float_row("FOV", "60", &_camera_fov_row);
            _camera_fov_input->_on_content_changed += [this](String value)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr)
                {
                    if (const auto parsed = StringUtils::ParseFloat(value); parsed.has_value())
                    {
                        camera->FovH(std::clamp(parsed.value(), 1.0f, 179.0f));
                        camera->MarkDirty();
                        camera->RecalculateMatrix(true);
                    }
                }
            };
            _camera_vertical_fov_status = content->AddChild<UI::Text>("Vertical FOV: 60.00 deg");
            _camera_vertical_fov_status->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 22.0f});

            auto *lens_projection_row = content->AddChild<UI::HorizontalBox>();
            lens_projection_row->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            lens_projection_row->AddChild<UI::Text>("Lens Projection")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_lens_projection_dropdown = lens_projection_row->AddChild<UI::Dropdown>(
                    Vector<String>{"Legacy FOV", "Physical Focal Length"});
            _camera_lens_projection_dropdown->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_lens_projection_dropdown->_on_selected_changed += [this](i32 index)
            {
                Camera *camera = Camera::sCurrent;
                if (camera == nullptr || index < 0 || index > 1)
                    return;
                camera->LensProjectionMode(static_cast<Render::ELensProjectionMode>(index));
                UpdateSceneCameraSettings();
            };

            _camera_sensor_width_input = add_float_row("Sensor Width (mm)", "36.00", &_camera_sensor_width_row);
            _camera_sensor_height_input = add_float_row("Sensor Height (mm)", "24.00", &_camera_sensor_height_row);
            _camera_focal_length_input = add_float_row("Focal Length (mm)", "50.00", &_camera_focal_length_row);
            auto bind_physical_input = [](UI::InputBlock *input, auto update)
            {
                input->_on_content_changed += [update](String value)
                {
                    Camera *camera = Camera::sCurrent;
                    const auto parsed = StringUtils::ParseFloat(value);
                    if (camera == nullptr || !parsed.has_value() || !std::isfinite(*parsed))
                        return;
                    Render::PhysicalCameraSettings settings = camera->PhysicalSettings();
                    update(settings, *parsed);
                    camera->PhysicalSettings(settings);
                };
            };
            bind_physical_input(_camera_sensor_width_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._sensor_width_mm = value;
            });
            bind_physical_input(_camera_sensor_height_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._sensor_height_mm = value;
            });
            bind_physical_input(_camera_focal_length_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._focal_length_mm = value;
            });

            auto *exposure_mode_row = content->AddChild<UI::HorizontalBox>();
            exposure_mode_row->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            exposure_mode_row->AddChild<UI::Text>("Exposure Mode")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_exposure_mode_dropdown = exposure_mode_row->AddChild<UI::Dropdown>(Vector<String>{
                    "Legacy Manual", "Manual Physical", "Auto", "Aperture Priority", "Shutter Priority", "Auto ISO"});
            _camera_exposure_mode_dropdown->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_exposure_mode_dropdown->_on_selected_changed += [this](i32 index)
            {
                Camera *camera = Camera::sCurrent;
                if (camera == nullptr || index < 0 || index > static_cast<i32>(Render::EExposureMode::kAutoISO))
                    return;
                camera->ExposureMode(static_cast<Render::EExposureMode>(index));
                UpdateSceneCameraSettings();
            };

            _camera_aperture_input = add_float_row("Aperture (f/)", "4.00", &_camera_aperture_row);
            _camera_shutter_input = add_float_row("Shutter (seconds)", "0.016667", &_camera_shutter_row);
            _camera_iso_input = add_float_row("ISO", "100", &_camera_iso_row);
            _camera_exposure_compensation_input = add_float_row("Exposure Compensation (EV)", "0.00",
                    &_camera_exposure_compensation_row);
            _camera_focus_distance_input = add_float_row(
                    "Focus Distance (m; used by DOF)", "10.00", &_camera_focus_distance_row);
            bind_physical_input(_camera_aperture_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._aperture_f_number = value;
            });
            bind_physical_input(_camera_shutter_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._shutter_seconds = value;
            });
            bind_physical_input(_camera_iso_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._iso = value;
            });
            bind_physical_input(_camera_exposure_compensation_input,
                    [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._exposure_compensation_ev = value;
            });
            bind_physical_input(_camera_focus_distance_input, [](Render::PhysicalCameraSettings &settings, f32 value)
            {
                settings._focus_distance_m = value;
            });
            _camera_ev100_status = content->AddChild<UI::Text>("Camera EV100 (settings): 0.00");
            _camera_ev100_status->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 22.0f});
            _camera_exposure_multiplier_status = content->AddChild<UI::Text>("Reference Exposure Multiplier: 1.00000");
            _camera_exposure_multiplier_status->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 22.0f});

            _camera_near_input = add_float_row("Near", "0.1", nullptr);
            _camera_near_input->_on_content_changed += [this](String value)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr)
                {
                    if (const auto parsed = StringUtils::ParseFloat(value); parsed.has_value())
                    {
                        camera->Near(std::clamp(parsed.value(), 0.001f, std::max(0.002f, camera->Far() - 0.001f)));
                        _camera_controller->_camera_near = camera->Near();
                        camera->MarkDirty();
                        camera->RecalculateMatrix(true);
                    }
                }
            };
            _camera_far_input = add_float_row("Far", "1000", nullptr);
            _camera_far_input->_on_content_changed += [this](String value)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr)
                {
                    if (const auto parsed = StringUtils::ParseFloat(value); parsed.has_value())
                    {
                        camera->Far(std::max(parsed.value(), camera->Near() + 0.001f));
                        _camera_controller->_camera_far = camera->Far();
                        camera->MarkDirty();
                        camera->RecalculateMatrix(true);
                    }
                }
            };
            _camera_render_scale_input = add_float_row("Render Scale", "1.00", nullptr);
            _camera_render_scale_input->_on_content_changed += [this](String value)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr)
                {
                    if (const auto parsed = StringUtils::ParseFloat(value); parsed.has_value())
                        camera->RenderScale(parsed.value());
                }
            };

            _camera_mip_bias_input = add_float_row("Global Mip Bias", "0.00", nullptr);
            _camera_mip_bias_input->_on_content_changed += [](String value)
            {
                const auto parsed = StringUtils::ParseFloat(value);
                auto *pipeline = Render::RenderPipeline::Instance();
                if (parsed.has_value() && pipeline != nullptr && pipeline->GetRenderer() != nullptr)
                    pipeline->GetRenderer()->SetTextureMipBias(parsed.value());
            };
            auto *auto_bias_row = content->AddChild<UI::HorizontalBox>();
            auto_bias_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            auto_bias_row->AddChild<UI::Text>("Auto SR Mip Bias")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_auto_mip_bias_checkbox = auto_bias_row->AddChild<UI::CheckBox>();
            _camera_auto_mip_bias_checkbox->_on_click += [](bool enabled)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr) camera->SetAutoTextureMipBiasEnabled(enabled);
            };
            _camera_mip_bias_status = content->AddChild<UI::Text>("Mip bias: 0.00");
            _camera_mip_bias_status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});

            _camera_size_input = add_float_row("Ortho Size", "10", &_camera_size_row);
            _camera_size_input->_on_content_changed += [this](String value)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr && camera->Type() == Render::ECameraType::kOrthographic)
                {
                    if (const auto parsed = StringUtils::ParseFloat(value); parsed.has_value())
                    {
                        camera->Size(std::max(parsed.value(), 0.01f));
                        camera->MarkDirty();
                        camera->RecalculateMatrix(true);
                    }
                }
            };

            auto *aa_row = content->AddChild<UI::HorizontalBox>();
            aa_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            aa_row->AddChild<UI::Text>("Anti-aliasing")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_aa_dropdown = aa_row->AddChild<UI::Dropdown>(Vector<String>{"None", "FXAA", "TAA"});
            _camera_aa_dropdown->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_aa_dropdown->_on_selected_changed += [](i32 index)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr && index >= 0 && index <= 2)
                    camera->_anti_aliasing = static_cast<Render::EAntiAliasing>(index);
            };

            _camera_upsampling_row = content->AddChild<UI::HorizontalBox>();
            auto *upsampling_row = _camera_upsampling_row;
            upsampling_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            upsampling_row->AddChild<UI::Text>("Upsampling")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_upsampling_dropdown = upsampling_row->AddChild<UI::Dropdown>(
                    Vector<String>{"Bilinear", "Point", "DLSS", "FSR"});
            _camera_upsampling_dropdown->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_upsampling_dropdown->_on_selected_changed += [this](i32 index)
            {
                Camera *camera = Camera::sCurrent;
                if (camera == nullptr || index < 0 || index > 3)
                    return;
                if (index < 2)
                {
                    camera->UpsamplingFilter(static_cast<Render::EUpsamplingFilter>(index));
                    camera->SuperResolutionMode(Render::ESuperResolutionMode::kOff);
                }
                else if (index == 2)
                    camera->SuperResolutionMode(Render::ESuperResolutionMode::kDlss);
                else
                    camera->SuperResolutionMode(Render::ESuperResolutionMode::kFsr);
                UpdateSceneCameraSettings();
            };

            auto *postprocess_row = content->AddChild<UI::HorizontalBox>();
            postprocess_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            postprocess_row->AddChild<UI::Text>("Post-processing")->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_postprocess_checkbox = postprocess_row->AddChild<UI::CheckBox>();
            _camera_postprocess_checkbox->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_postprocess_checkbox->_on_click += [](bool enabled)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr)
                    camera->_postprocess_enabled = enabled;
            };

            _camera_settings_panel->SetVisible(false);
        }

        void SceneView::SetSuperResolutionControls(bool enabled, bool fsr_selected)
        {
            if (_camera_upsampling_row == nullptr)
                return;

            auto *content = static_cast<UI::VerticalBox *>(_camera_upsampling_row->GetParent());
            if (content == nullptr)
                return;
            if (enabled == (_camera_sr_row != nullptr))
            {
                if (!enabled || _camera_sr_is_fsr == fsr_selected) return;
                _camera_sr_is_fsr = fsr_selected;
                if (enabled)
                {
                    auto *label = _camera_sr_row->ChildAt(0)->As<UI::Text>();
                    if (label != nullptr)
                        label->SetText("SR Quality");
                    if (_camera_sr_quality_dropdown != nullptr)
                        _camera_sr_quality_dropdown->SetItems(fsr_selected
                                ? Vector<String>{"Quality", "Balanced", "Performance", "Ultra Performance"}
                                : Vector<String>{"Quality", "Balanced", "Performance"});
                }
                return;
            }

            if (!enabled)
            {
                UI::HorizontalBox *sr_row = _camera_sr_row;
                UI::Text *sr_status = _camera_sr_status;
                UI::Text *sr_reason = _camera_sr_reason;
                _camera_sr_row = nullptr;
                _camera_sr_quality_dropdown = nullptr;
                _camera_sr_status = nullptr;
                _camera_sr_reason = nullptr;
                content->RemoveChild(sr_row);
                content->RemoveChild(sr_status);
                content->RemoveChild(sr_reason);
                return;
            }

            _camera_sr_is_fsr = fsr_selected;
            _camera_sr_row = content->AddChild<UI::HorizontalBox>();
            _camera_sr_row->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
            _camera_sr_row->AddChild<UI::Text>("SR Quality")
                    ->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_sr_quality_dropdown = _camera_sr_row->AddChild<UI::Dropdown>(fsr_selected
                    ? Vector<String>{"Quality", "Balanced", "Performance", "Ultra Performance"}
                    : Vector<String>{"Quality", "Balanced", "Performance"});
            _camera_sr_quality_dropdown->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f);
            _camera_sr_quality_dropdown->_on_selected_changed += [this](i32 index)
            {
                if (Camera *camera = Camera::sCurrent; camera != nullptr && index >= 0 && index <= 3)
                {
                    camera->SuperResolutionQuality(static_cast<Render::ESuperResolutionQuality>(index));
                    UpdateSceneCameraSettings();
                }
            };
            _camera_sr_status = content->AddChild<UI::Text>(
                    fsr_selected ? "FSR inactive; standard rendering" : "DLSS inactive; standard rendering");
            _camera_sr_reason = content->AddChild<UI::Text>("");
            _camera_sr_reason->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 0.0f});
            const u32 insert_index = static_cast<u32>(content->IndexOf(_camera_upsampling_row) + 1);
            content->MoveChild(_camera_sr_row, insert_index);
            content->MoveChild(_camera_sr_status, insert_index + 1);
            content->MoveChild(_camera_sr_reason, insert_index + 2);
        }

        void SceneView::UpdateSceneCameraSettings()
        {
            Camera *camera = Camera::sCurrent;
            if (camera == nullptr)
                return;

            UpdateSceneCameraTransformSettings();
            if (_camera_fov_input != nullptr)
                _camera_fov_input->SetContent(std::format("{:.2f}", camera->FovH()), false);
            const Render::PhysicalCameraSettings physical_settings = camera->PhysicalSettings();
            const bool is_perspective = camera->Type() == Render::ECameraType::kPerspective;
            const bool is_physical_lens = is_perspective &&
                    physical_settings._lens_projection_mode == Render::ELensProjectionMode::kPhysicalFocalLength;
            if (_camera_fov_row != nullptr)
            {
                _camera_fov_row->SetVisible(is_perspective && !is_physical_lens);
                const f32 fov_row_height = is_perspective && !is_physical_lens ? 28.0f : 0.0f;
                _camera_fov_row->GetSlotAs<UI::LinearSlot>().Size({0.0f, fov_row_height});
            }
            if (_camera_lens_projection_dropdown != nullptr)
            {
                _camera_lens_projection_dropdown->SetSelectedIndex(
                        static_cast<i32>(physical_settings._lens_projection_mode), false);
                auto *lens_row = static_cast<UI::HorizontalBox *>(_camera_lens_projection_dropdown->GetParent());
                lens_row->SetVisible(is_perspective);
                lens_row->GetSlotAs<UI::LinearSlot>().Size({0.0f, is_perspective ? 28.0f : 0.0f});
            }
            const auto set_physical_row = [is_physical_lens](UI::HorizontalBox *row, bool condition)
            {
                if (row == nullptr)
                    return;
                row->SetVisible(condition);
                row->GetSlotAs<UI::LinearSlot>().Size({0.0f, condition ? 28.0f : 0.0f});
            };
            set_physical_row(_camera_sensor_width_row, is_physical_lens);
            set_physical_row(_camera_sensor_height_row, is_physical_lens);
            set_physical_row(_camera_focal_length_row, is_physical_lens);
            if (_camera_vertical_fov_status != nullptr)
            {
                _camera_vertical_fov_status->SetVisible(is_physical_lens);
                _camera_vertical_fov_status->GetSlotAs<UI::LinearSlot>()
                        .Size({0.0f, is_physical_lens ? 22.0f : 0.0f});
                _camera_vertical_fov_status->SetText(std::format("Vertical FOV: {:.2f} deg", camera->FovH()));
            }
            if (_camera_lens_projection_dropdown != nullptr)
            {
                auto set_input = [](UI::InputBlock *input, f32 value, const char *format)
                {
                    if (input != nullptr)
                        input->SetContent(std::vformat(format, std::make_format_args(value)), false);
                };
                set_input(_camera_sensor_width_input, physical_settings._sensor_width_mm, "{:.2f}");
                set_input(_camera_sensor_height_input, physical_settings._sensor_height_mm, "{:.2f}");
                set_input(_camera_focal_length_input, physical_settings._focal_length_mm, "{:.2f}");
            }
            if (_camera_exposure_mode_dropdown != nullptr)
            {
                _camera_exposure_mode_dropdown->SetSelectedIndex(
                        static_cast<i32>(physical_settings._exposure_mode), false);
            }
            const bool is_physical_exposure = physical_settings._exposure_mode != Render::EExposureMode::kLegacyManual;
            set_physical_row(_camera_shutter_row, is_physical_exposure);
            set_physical_row(_camera_iso_row, is_physical_exposure);
            set_physical_row(_camera_exposure_compensation_row, is_physical_exposure);
            set_physical_row(_camera_focus_distance_row, true);
            set_physical_row(_camera_aperture_row, true);
            if (_camera_focus_distance_input != nullptr)
                _camera_focus_distance_input->SetContent(std::format("{:.2f}", physical_settings._focus_distance_m),
                                                         false);
            if (_camera_aperture_input != nullptr)
                _camera_aperture_input->SetContent(std::format("{:.2f}", physical_settings._aperture_f_number), false);
            if (is_physical_exposure)
            {
                if (_camera_shutter_input != nullptr)
                    _camera_shutter_input->SetContent(std::format("{:.6f}", physical_settings._shutter_seconds), false);
                if (_camera_iso_input != nullptr)
                    _camera_iso_input->SetContent(std::format("{:.0f}", physical_settings._iso), false);
                if (_camera_exposure_compensation_input != nullptr)
                    _camera_exposure_compensation_input->SetContent(
                            std::format("{:.2f}", physical_settings._exposure_compensation_ev), false);
                _camera_ev100_status->SetText(std::format("Camera EV100 (settings): {:.2f}", camera->ComputeEv100()));
                _camera_exposure_multiplier_status->SetText(std::format("Reference Exposure Multiplier: {:.5f}",
                        camera->ComputeExposureMultiplier()));
            }
            else
            {
                _camera_ev100_status->SetText("Legacy exposure: Controlled by Postprocess Volume");
                _camera_exposure_multiplier_status->SetText("");
            }
            if (_camera_near_input != nullptr)
                _camera_near_input->SetContent(std::format("{:.3f}", camera->Near()), false);
            if (_camera_far_input != nullptr)
                _camera_far_input->SetContent(std::format("{:.2f}", camera->Far()), false);
            if (_camera_size_input != nullptr)
            {
                const bool is_orthographic = camera->Type() == Render::ECameraType::kOrthographic;
                if (_camera_fov_row != nullptr)
                {
                    const bool show_fov = !is_orthographic && !is_physical_lens;
                    _camera_fov_row->SetVisible(show_fov);
                    _camera_fov_row->GetSlotAs<UI::LinearSlot>().Size({0.0f, show_fov ? 28.0f : 0.0f});
                }
                if (_camera_size_row != nullptr)
                {
                    _camera_size_row->SetVisible(is_orthographic);
                    _camera_size_row->GetSlotAs<UI::LinearSlot>().Size({0.0f, is_orthographic ? 28.0f : 0.0f});
                }
                _camera_size_input->SetContent(std::format("{:.2f}", camera->Size()), false);
            }
            if (_camera_aa_dropdown != nullptr)
                _camera_aa_dropdown->SetSelectedIndex(static_cast<i32>(camera->_anti_aliasing), false);
            auto *pipeline = Render::RenderPipeline::Instance();
            auto *renderer = pipeline != nullptr ? pipeline->GetRenderer() : nullptr;
            const f32 manual_bias = renderer != nullptr ? renderer->GetTextureMipBias() : 0.0f;
            if (_camera_mip_bias_input != nullptr)
                _camera_mip_bias_input->SetContent(std::format("{:.2f}", manual_bias), false);
            if (_camera_auto_mip_bias_checkbox != nullptr)
                _camera_auto_mip_bias_checkbox->SetChecked(camera->IsAutoTextureMipBiasEnabled(), false);
            if (_camera_mip_bias_status != nullptr)
                _camera_mip_bias_status->SetText(std::format("Mip bias: {:.2f} (auto {:.2f})",
                    std::clamp(manual_bias + camera->GetAutoTextureMipBias(), -16.0f, 15.99f), camera->GetAutoTextureMipBias()));
            if (_camera_render_scale_input != nullptr)
                _camera_render_scale_input->SetContent(std::format("{:.2f}", camera->RenderScale()), false);
            const bool dlss_selected = camera->SuperResolutionMode() == Render::ESuperResolutionMode::kDlss;
            const bool fsr_selected = camera->SuperResolutionMode() == Render::ESuperResolutionMode::kFsr;
            const bool super_resolution_selected = dlss_selected || fsr_selected;
            SetSuperResolutionControls(super_resolution_selected, fsr_selected);
            if (_camera_upsampling_dropdown != nullptr)
                _camera_upsampling_dropdown->SetSelectedIndex(
                        dlss_selected ? 2 : fsr_selected ? 3 : static_cast<i32>(camera->UpsamplingFilter()), false);
            if (_camera_sr_quality_dropdown != nullptr)
                _camera_sr_quality_dropdown->SetSelectedIndex(
                        static_cast<i32>(camera->SuperResolutionQuality()), false);
            UpdateSuperResolutionStatus();
            if (_camera_postprocess_checkbox != nullptr)
                _camera_postprocess_checkbox->SetChecked(camera->_postprocess_enabled, false);
        }

        void SceneView::SetSceneCameraTransform(const Vector3f &position, const Quaternion &rotation)
        {
            Camera *camera = Camera::sCurrent;
            if (camera == nullptr)
                return;

            camera->Position(position);
            camera->Rotation(rotation);
            camera->RecalculateMatrix(true);
            _camera_controller->SnapTo(position, rotation);
            if (IsSceneCamera2D())
            {
                _stored_camera_position = position;
                _stored_camera_rotation = rotation;
                _canvas_camera_controller.SetViewBasis(rotation * Vector3f::kForward, rotation * Vector3f::kUp);
            }
        }

        void SceneView::UpdateSceneCameraTransformSettings()
        {
            Camera *camera = Camera::sCurrent;
            if (camera == nullptr)
                return;

            const Vector3f position = camera->Position();
            const Vector3f rotation = Quaternion::EulerAngles(camera->Rotation());
            for (u32 axis = 0; axis < 3; ++axis)
            {
                if (_camera_position_inputs[axis] != nullptr && !_camera_position_inputs[axis]->IsEditing() &&
                    !_camera_position_inputs[axis]->IsDragAdjusting())
                    _camera_position_inputs[axis]->SetContent(std::format("{:.2f}", position[axis]), false);
                if (_camera_rotation_inputs[axis] != nullptr && !_camera_rotation_inputs[axis]->IsEditing() &&
                    !_camera_rotation_inputs[axis]->IsDragAdjusting())
                    _camera_rotation_inputs[axis]->SetContent(std::format("{:.2f}", rotation[axis]), false);
            }
        }

        void SceneView::UpdateSuperResolutionStatus()
        {
            Camera *camera = Camera::sCurrent;
            if (camera == nullptr || _camera_upsampling_dropdown == nullptr) return;
            const auto mode = camera->SuperResolutionMode();
            const i32 selected = mode == Render::ESuperResolutionMode::kFsr ? 3 : mode == Render::ESuperResolutionMode::kDlss ? 2
                    : static_cast<i32>(camera->UpsamplingFilter());
            _camera_upsampling_dropdown->SetSelectedIndex(selected, false);
            if (_camera_aa_dropdown != nullptr) _camera_aa_dropdown->SetSelectedIndex(static_cast<i32>(camera->_anti_aliasing), false);
            SetSuperResolutionControls(selected >= 2, selected == 3);
            if (_camera_sr_status == nullptr) return;
            if (_camera_sr_quality_dropdown != nullptr)
                _camera_sr_quality_dropdown->SetSelectedIndex(static_cast<i32>(camera->SuperResolutionQuality()), false);
            const bool show_reason = mode == Render::ESuperResolutionMode::kFsr && !camera->IsFsrSRActive();
            _camera_sr_reason->SetVisible(show_reason);
            _camera_sr_reason->GetSlotAs<UI::LinearSlot>().Size({0.0f, show_reason ? 22.0f : 0.0f});
            if (show_reason) _camera_sr_reason->SetText(camera->SuperResolutionStatusReason());

            if (camera->IsDlssSRActive())
            {
                const Vector2D<u32> render_size = camera->RenderSize();
                const Vector2D<u32> output_size = camera->OutputSize();
                _camera_sr_status->SetText(std::format("Active DLSS: {}x{} -> {}x{}",
                                                       render_size.x, render_size.y, output_size.x,
                                                       output_size.y));
            }
            else if (camera->IsFsrSRActive())
            {
                const Vector2D<u32> render_size = camera->RenderSize();
                const Vector2D<u32> output_size = camera->OutputSize();
                _camera_sr_status->SetText(std::format("FSR 3.1.5 active: {}x{} -> {}x{}",
                                                       render_size.x, render_size.y, output_size.x,
                                                       output_size.y));
            }
            else
                _camera_sr_status->SetText(std::format("{} inactive; {} fallback", mode == Render::ESuperResolutionMode::kFsr ? "FSR" : "DLSS",
                        camera->ResolvedTemporalMode() == Render::EResolvedTemporalMode::kTAA ? "TAA" : "Spatial"));
        }

        void SceneView::UpdateSceneToolbarLayout()
        {
            if (_scene_toolbar_bg == nullptr)
                return;
            if (_scene_status != nullptr)
                _scene_status->GetSlotAs<UI::CanvasSlot>().Position({12.0f + _view_inset,
                    std::max(0.0f, _view_size.y - 34.0f) + _view_inset})
                    .Size({std::min(252.0f, std::max(1.0f, _view_size.x - 24.0f)), 22.0f});

            const f32 min_width = kSceneToolbarButtonWidth * 4.0f + kSceneToolbarDropdownWidth +
                                  kSceneToolbarSmallButtonWidth + kSceneToolbarButtonGap * 4.0f + 14.0f;
            const f32 available_width = std::max(min_width, _view_size.x - kSceneToolbarLeft * 2.0f);
            const f32 toolbar_width = std::min(available_width, min_width);
            _scene_toolbar_bg->GetSlotAs<UI::CanvasSlot>()
                    .Position({kSceneToolbarLeft + _view_inset, kSceneToolbarTop + _view_inset})
                    .Size({toolbar_width, kSceneToolbarHeight});
            constexpr f32 kCameraSettingsButtonWidth = 92.0f;
            constexpr f32 kCameraSettingsPanelWidth = 276.0f;
            constexpr f32 kSceneViewRightMargin = 12.0f;
            if (_btn_camera_settings != nullptr)
            {
                const f32 button_x = std::max(0.0f, _view_size.x - kCameraSettingsButtonWidth - kSceneViewRightMargin);
                _btn_camera_settings->GetSlotAs<UI::CanvasSlot>()
                        .Position({button_x + _view_inset, kSceneToolbarTop + _view_inset});
            }
            if (_camera_settings_panel != nullptr)
            {
                const f32 panel_x = std::max(0.0f, _view_size.x - kCameraSettingsPanelWidth - kSceneViewRightMargin);
                _camera_settings_panel->GetSlotAs<UI::CanvasSlot>()
                        .Position({panel_x + _view_inset, kSceneToolbarTop + 34.0f + _view_inset});
            }
            if (_sun_visibility_debug_frame != nullptr)
            {
                const f32 debug_x = std::max(0.0f, _view_size.x - kSunVisibilityDebugSize.x - kSunVisibilityDebugRightMargin);
                const f32 debug_y = std::max(0.0f, _view_size.y - kSunVisibilityDebugSize.y - kSunVisibilityDebugBottomMargin);
                _sun_visibility_debug_frame->GetSlotAs<UI::CanvasSlot>()
                    .Position({debug_x + _view_inset, debug_y + _view_inset}).Size(kSunVisibilityDebugSize);
            }
        }

        void SceneView::UpdateSunVisibilityDebug()
        {
            if (_sun_visibility_debug_frame == nullptr || _sun_visibility_debug_image == nullptr)
                return;
            Render::Texture *texture = nullptr;
            if (Camera::sCurrent != nullptr && Camera::sCurrent->_postprocess_enabled)
            {
                if (auto *renderer = Render::RenderPipeline::Get().GetRenderer(); renderer != nullptr)
                    texture = renderer->GetSunVisibilityTexture(*Camera::sCurrent);
            }
            _sun_visibility_debug_image->SetTexture(texture);
            _sun_visibility_debug_frame->SetVisible(texture != nullptr);
        }
        void SceneView::UpdateSceneToolbarBackdrop()
        {
            auto *main_target = Render::RenderPipeline::Get().GetTarget(0);
            if (_scene_toolbar_bg == nullptr || main_target == nullptr)
                return;

            const Vector4f source_rect = _source->GetArrangeRect();
            if (_dropdown_2d_orientation != nullptr)
                _dropdown_2d_orientation->SetPopupBackdrop(main_target, source_rect);
            if (_camera_aa_dropdown != nullptr)
                _camera_aa_dropdown->SetPopupBackdrop(main_target, source_rect);
            const Vector4f toolbar_rect = _scene_toolbar_bg->GetArrangeRect();
            if (source_rect.z <= 1.0f || source_rect.w <= 1.0f || toolbar_rect.z <= 1.0f || toolbar_rect.w <= 1.0f)
                return;

            UIBrush backdrop_brush;
            backdrop_brush._type = EUIBrushType::kColor;
            backdrop_brush._texture = main_target;
            backdrop_brush._tint = g_editor_ui_theme._colors._surface;
            backdrop_brush._tint.a = 0.96f;
            backdrop_brush._uv_rect = {
                    (toolbar_rect.x - source_rect.x) / source_rect.z,
                    (toolbar_rect.y - source_rect.y) / source_rect.w,
                    toolbar_rect.z / source_rect.z,
                    toolbar_rect.w / source_rect.w};

            auto &style = _scene_toolbar_bg->GetStyleOverride();
            if (!style.HasOverride(EUIControlVisualOverride::kBackground) ||
                style._background._tint != g_editor_ui_theme._colors._surface)
            {
                UIBrush surface;
                surface._type = EUIBrushType::kColor;
                surface._tint = g_editor_ui_theme._colors._surface;
                style.SetBackground(surface);
                style.SetBorderColor(g_editor_ui_theme._colors._border);
                _scene_toolbar_bg->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }

            if (_camera_settings_panel != nullptr && _camera_settings_panel->IsVisible())
            {
                const Vector4f panel_rect = _camera_settings_panel->GetArrangeRect();
                if (panel_rect.z > 1.0f && panel_rect.w > 1.0f)
                {
                    auto &panel_style = _camera_settings_panel->GetStyleOverride();
                    panel_style.SetBackground(MakeSceneToolbarBrush(g_editor_ui_theme._colors._surface));
                    panel_style.SetBorderColor(g_editor_ui_theme._colors._border);
                    _camera_settings_panel->InvalidateStyle(EStyleInvalidation::kPaintOnly);
                }
            }
        }
        void SceneView::UpdateSceneToolbarState()
        {
            const bool is_ortho = Camera::sCurrent && Camera::sCurrent->Type() == Render::ECameraType::kOrthographic;
            const bool control_down = Input::IsKeyDown(EKey::kLCONTROL) || Input::IsKeyDown(EKey::kRCONTROL) ||
                                      Input::IsKeyDown(EKey::kCONTROL);
            const bool snap_active = (_transform_gizmo && _transform_gizmo->IsSnapEnabled()) ||
                                     (IsSceneViewportFocused() && control_down);
            if (!_is_scene_toolbar_state_dirty && _is_scene_toolbar_ortho_cached == is_ortho &&
                _is_scene_toolbar_snap_cached == snap_active)
                return;
            _is_scene_toolbar_state_dirty = false;
            _is_scene_toolbar_ortho_cached = is_ortho;
            _is_scene_toolbar_snap_cached = snap_active;
            ApplySceneToolbarButtonStyle(_btn_2d, is_ortho);
            ApplySceneToolbarButtonStyle(_btn_perspective, !is_ortho);
            ApplySceneToolbarSmallButtonStyle(_btn_snap, snap_active);
        }

        bool SceneView::IsSceneViewportFocused() const
        {
            return _source != nullptr && _source->IsFocused();
        }
        void SceneView::SetSceneCamera2DOrthographic()
        {
            SetSceneCamera2DOrthographic(_scene_2d_orientation);
        }
        void SceneView::SetSceneCamera2DOrthographic(ESceneView2DOrientation orientation)
        {
            if (!Camera::sCurrent)
                return;

            if (Camera::sCurrent->Type() != Render::ECameraType::kOrthographic)
            {
                _stored_camera_type = Camera::sCurrent->Type();
                _stored_camera_position = Camera::sCurrent->Position();
                _stored_camera_rotation = Camera::sCurrent->Rotation();
                _stored_camera_size = Camera::sCurrent->Size();
                _has_stored_perspective_camera = true;
            }

            Vector3f direction;
            Vector3f up;
            GetSceneView2DCameraBasis(orientation, direction, up);
            f32 camera_size = Camera::sCurrent->Type() == Render::ECameraType::kOrthographic
                                      ? Camera::sCurrent->Size()
                                      : CalculateSceneView2DSize(Camera::sCurrent, direction);
            _scene_2d_orientation = orientation;
            Camera::sCurrent->Type(Render::ECameraType::kOrthographic);
            Camera::sCurrent->Size(camera_size);
            _canvas_camera_controller.Attach(Camera::sCurrent);
            _canvas_camera_controller.SetViewBasis(direction, up);
            _camera_controller->_is_receive_input = false;
            _camera_controller->_camera_near = Camera::sCurrent->Near();
            _camera_controller->_camera_far = Camera::sCurrent->Far();
            if (_dropdown_2d_orientation != nullptr &&
                _dropdown_2d_orientation->GetSelectedIndex() != SceneView2DOrientationToIndex(_scene_2d_orientation))
                _dropdown_2d_orientation->SetSelectedIndex(SceneView2DOrientationToIndex(_scene_2d_orientation));
            _is_scene_toolbar_state_dirty = true;
            UpdateSceneToolbarState();
        }
        void SceneView::SetSceneCameraPerspective()
        {
            if (!Camera::sCurrent)
                return;

            Camera::sCurrent->Type(_has_stored_perspective_camera ? _stored_camera_type : Render::ECameraType::kPerspective);
            if (_has_stored_perspective_camera)
            {
                Camera::sCurrent->Position(_stored_camera_position);
                Camera::sCurrent->Size(_stored_camera_size);
                _camera_controller->_is_receive_input = true;
                _camera_controller->SetTargetPosition(_stored_camera_position, true);
                _camera_controller->SetTargetRotation(_stored_camera_rotation, true);
            }
            else
            {
                Camera::sCurrent->Type(Render::ECameraType::kPerspective);
            }
            Camera::sCurrent->RecalculateMatrix(true);
            _is_scene_toolbar_state_dirty = true;
            UpdateSceneToolbarState();
        }
        bool SceneView::IsSceneCamera2D() const
        {
            return Camera::sCurrent && Camera::sCurrent->Type() == Render::ECameraType::kOrthographic;
        }

        void SceneView::UpdateCameraPreview()
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            const ECS::Entity selected_entity = Selection::FirstEntity();
            auto *camera_component = scene != nullptr && selected_entity != ECS::kInvalidEntity
                                             ? scene->GetRegister().GetComponent<ECS::CCamera>(selected_entity)
                                             : nullptr;
            if (camera_component == nullptr)
            {
                Render::RenderPipeline::Get().SetPreviewCamera(nullptr, nullptr);
                _camera_preview->SetTexture(nullptr);
                _camera_preview_frame->_visibility = UI::EVisibility::kHide;
                _camera_preview_frame->SetVisible(false);
                return;
            }

            const f32 preview_aspect = camera_component->_camera.LockAspect()
                ? std::max(camera_component->_camera.Aspect(), 0.001f) : kPreviewRTSize.x / kPreviewRTSize.y;
            const u16 kPreviewWidth = static_cast<u16>(std::max(1.f, std::min(kPreviewRTSize.x, kPreviewRTSize.y * preview_aspect)));
            const u16 kPreviewHeight = static_cast<u16>(std::max(1.f, std::min(kPreviewRTSize.y, kPreviewRTSize.x / preview_aspect)));
            const f32 kPreviewMargin = 12.0f;
            if (_camera_preview_texture == nullptr || _camera_preview_texture->Width() != kPreviewWidth ||
                _camera_preview_texture->Height() != kPreviewHeight)
                _camera_preview_texture = Render::RenderTexture::Create(kPreviewWidth, kPreviewHeight, "SceneCameraPreview");

            const Vector2f view_size = _source->GetSlotAs<UI::CanvasSlot>()._size;
            if (view_size.x <= 1.0f || view_size.y <= 1.0f)
            {
                _camera_preview_frame->_visibility = UI::EVisibility::kHide;
                _camera_preview_frame->SetVisible(false);
                return;
            }

            const f32 view_width = view_size.x;
            const f32 view_height = view_size.y;
            const f32 preview_x = std::max(0.0f, view_width - kPreviewWidth - kPreviewMargin);
            const f32 preview_y = std::max(0.0f, view_height - kPreviewHeight - kPreviewMargin);
            _camera_preview_frame->GetSlotAs<UI::CanvasSlot>()
                    .Position({preview_x + _view_inset, preview_y + _view_inset})
                    .Size({static_cast<f32>(kPreviewWidth), static_cast<f32>(kPreviewHeight)});
            Render::RenderPipeline::Get().SetPreviewCamera(&camera_component->_camera, _camera_preview_texture.get());
            _camera_preview->SetTexture(_camera_preview_texture.get());
            _camera_preview_frame->_visibility = UI::EVisibility::kVisible;
            _camera_preview_frame->SetVisible(true);
        }

        void SceneView::UpdateCameraOutputSize(f32 dt, Render::Camera *camera)
        {
            if (camera == nullptr) camera = Render::Camera::sCurrent;
            if (camera == nullptr)
                return;

            if (_pending_output_size == Vector2UInt::kZero)
            {
                auto rect = _source->GetArrangeRect();
                _view_size = {std::max(1.0f, rect.z), std::max(1.0f, rect.w)};
                _pending_output_size = CalculateSceneViewOutputSize(_view_size);
            }

            _resize_stable_time += dt;
            Vector2UInt desired_output_size = _committed_output_size;
            const bool need_grow = _pending_output_size.x > _committed_output_size.x || _pending_output_size.y > _committed_output_size.y;
            const bool need_first_commit = _committed_output_size == Vector2UInt::kZero;
            const bool can_shrink = _pending_output_size.x < _committed_output_size.x || _pending_output_size.y < _committed_output_size.y;

            if (need_first_commit || need_grow)
            {
                desired_output_size = {
                        std::max(_pending_output_size.x, _committed_output_size.x),
                        std::max(_pending_output_size.y, _committed_output_size.y)};
            }
            else if (can_shrink && _resize_stable_time >= kSceneViewResizeDebounceTime)
            {
                desired_output_size = _pending_output_size;
            }

            if (desired_output_size != _committed_output_size)
            {
                _committed_output_size = desired_output_size;
                camera->OutputSize(
                        static_cast<u16>(std::min<u32>(_committed_output_size.x, UINT16_MAX)),
                        static_cast<u16>(std::min<u32>(_committed_output_size.y, UINT16_MAX)));
            }
        }
        Vector2f SceneView::ViewToRenderPosition(const Vector2f &view_pos) const
        {
            if (_view_size.x <= 0.0f || _view_size.y <= 0.0f || _committed_output_size == Vector2UInt::kZero)
                return view_pos;
            return {
                    view_pos.x * static_cast<f32>(_committed_output_size.x) / _view_size.x,
                    view_pos.y * static_cast<f32>(_committed_output_size.y) / _view_size.y};
        }
        void SceneView::ProcessCameraInput(f32 dt)
        {
            constexpr f32 kReferenceFrameRate = 60.0f;
            if (IsSceneCamera2D())
            {
                _canvas_camera_controller.Attach(Camera::sCurrent);
                if (!Input::IsKeyDown(EKey::kRBUTTON))
                {
                    _is_camera_input_active = false;
                    _canvas_camera_controller.EndDrag();
                }
                if (Camera::sCurrent &&
                    !InputRouteState::Get().IsOwnedBy(InputChannel::kMouse, EInputOwner::kImGui) && _is_camera_input_active)
                    _canvas_camera_controller.Drag(_mouse_pos, _view_size);
                return;
            }
            Camera::sCurrent->FovH(_camera_controller->_camera_fov_h);
            Camera::sCurrent->Near(_camera_controller->_camera_near);
            Camera::sCurrent->Far(_camera_controller->_camera_far);
            if (!Input::IsKeyDown(EKey::kRBUTTON))
            {
                _is_camera_input_active = false;
                _has_camera_input_last_mouse_pos = false;
            }
            if (Camera::sCurrent &&
                !InputRouteState::Get().IsOwnedBy(InputChannel::kMouse, EInputOwner::kImGui) && _is_camera_input_active)
            {
                Vector2f target_rotation = _camera_controller->_rotation;
                auto cur_mouse_pos = Input::GetGlobalMousePosAccurate();
                if (Input::IsKeyDown(EKey::kRBUTTON) && _has_camera_input_last_mouse_pos)
                {
                    if (abs(cur_mouse_pos.x - _camera_input_last_mouse_pos.x) < 100.0f &&
                        abs(cur_mouse_pos.y - _camera_input_last_mouse_pos.y) < 100.0f)
                    {
                        float angle_offset = _camera_controller->_camera_wander_speed * _camera_controller->_camera_wander_speed;
                        target_rotation.y += (cur_mouse_pos.x - _camera_input_last_mouse_pos.x) * angle_offset;
                        target_rotation.x += (cur_mouse_pos.y - _camera_input_last_mouse_pos.y) * angle_offset;
                    }
                }
                _camera_input_last_mouse_pos = cur_mouse_pos;
                _has_camera_input_last_mouse_pos = true;
                _camera_controller->SetTargetRotation(target_rotation.x, target_rotation.y);
                _camera_controller->Accelerate(Input::IsKeyDown(EKey::kSHIFT));
                static const f32 move_distance = 1.0f;// 1 m
                f32 final_move_distance = move_distance * _camera_controller->_cur_move_speed * _camera_controller->_cur_move_speed *
                                          kReferenceFrameRate * dt;
                Vector3f move_dis{0, 0, 0};
                if (Input::IsKeyDown(EKey::kW))
                {
                    move_dis += Camera::sCurrent->Forward();
                }
                if (Input::IsKeyDown(EKey::kS))
                {
                    move_dis -= Camera::sCurrent->Forward();
                }
                if (Input::IsKeyDown(EKey::kD))
                {
                    move_dis += Camera::sCurrent->Right();
                }
                if (Input::IsKeyDown(EKey::kA))
                {
                    move_dis -= Camera::sCurrent->Right();
                }
                if (Input::IsKeyDown(EKey::kE))
                {
                    move_dis += Camera::sCurrent->Up();
                }
                if (Input::IsKeyDown(EKey::kQ))
                {
                    move_dis -= Camera::sCurrent->Up();
                }
                auto target_pos = _camera_controller->_target_pos;
                target_pos += move_dis * final_move_distance;
                //LOG_INFO("{}", target_pos.ToString());
                _camera_controller->SetTargetPosition(target_pos);
            }
            f32 lerp_factor = dt * _camera_controller->_lerp_speed_multifactor * _camera_controller->_lerp_speed_multifactor *
                              kReferenceFrameRate;
            lerp_factor = std::clamp(lerp_factor, 0.0f, 1.0f);
            _camera_controller->Interpolate(lerp_factor);
        }
        #pragma endregion

    }// namespace Editor
}
