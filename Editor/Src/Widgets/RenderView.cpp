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
#include "Common/EditorStyle.h"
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
#include "Inspector/CloudCurveGesture.h"
#include "Inspector/CloudRegionListEdit.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/CloudCoveragePaint.h"
#include "Render/CloudCoveragePreview.h"
#include "Render/Environment.h"
#include <chrono>
#include "Assets/PrefabAsset.h"
#include "Scene/Scene.h"
#include "Assets/VolumeTextureImport.h"
#include "Scene/Components/LocalVolumetricCloudComponent.h"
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
#include "UI/ObjectAssetDropdown.h"
#include <cmath>
#include <limits>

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
            constexpr f32 kSceneToolbarHeight = 34.0f;
            constexpr f32 kSceneToolbarTop = 8.0f;
            constexpr f32 kSceneToolbarLeft = 12.0f;
            constexpr f32 kSceneToolbarButtonWidth = 50.0f;
            constexpr f32 kSceneToolbarSmallButtonWidth = 66.0f;
            constexpr f32 kSceneToolbarDropdownWidth = 56.0f;
            constexpr f32 kSceneToolbarButtonGap = 4.0f;
            constexpr f32 kCameraSettingsButtonWidth = 92.0f;
            constexpr f32 kCameraSettingsPanelWidth = 344.0f;
            constexpr f32 kCameraSettingsPanelHeight = 480.0f;
            constexpr f32 kSceneViewportToolGap = 9.0f;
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

            // Viewport overlays derive live colors from the application theme in linear space.
            // Glass opacity is presentation-only; hue remains that of the current theme.
            Color ViewportSurface() { Color c = g_editor_ui_theme._colors._surface; c.a = 1.f; return c; }
            Color ViewportTrack() { return g_editor_ui_theme._colors._surface_pressed; }
            Color ViewportBorder() { Color c = g_editor_ui_theme._colors._border; c.a = .85f; return c; }
            Color ViewportActive() { return g_editor_ui_theme._colors._accent; }
            Color ViewportText() { return g_editor_ui_theme._colors._text_primary; }
            bool IsLightViewportSurface(const Color &surface)
            {
                return surface.r*.2126f + surface.g*.7152f + surface.b*.0722f > .5f;
            }
            Color ViewportMuted()
            {
                const Color text = ViewportText(), surface = ViewportSurface();
                // Preserve label contrast over the more transparent light glass; dark is unchanged.
                const f32 surface_mix = IsLightViewportSurface(surface) ? .06f : .14f;
                return Color(std::lerp(text.r,surface.r,surface_mix),std::lerp(text.g,surface.g,surface_mix),
                             std::lerp(text.b,surface.b,surface_mix),1.f);
            }
            Color ViewportOnAccent() { return ViewportSurface(); }
            Color ViewportHover(bool active = false) { return active ? ViewportActive() : g_editor_ui_theme._colors._surface_hovered; }
            Color ViewportDisabled() { return g_editor_ui_theme._colors._text_disabled; }

            void StyleViewportCard(UI::Border *border, Color color = ViewportSurface(), f32 radius = 7.0f)
            {
                if (!border) return;
                auto &style = border->GetStyleOverride();
                style.SetBackground(MakeSceneToolbarBrush(color));
                style.SetBorderColor(color.a > 0.0f ? ViewportBorder() : Colors::kTransparent);
                style.SetBorderWidth(color.a > 0.0f ? 1.0f : 0.0f);
                style.SetCornerRadius(radius);
                border->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }

            // A single blurred source is shared by every overlay through UIRenderer's frame cache.
            // Paint the themed tint separately so the scene cannot determine text contrast.
            Color ViewportGlassTint()
            {
                Color surface = ViewportSurface();
                surface.a = IsLightViewportSurface(surface) ? .60f : .88f;
                return surface;
            }

            void RefreshViewportGlassTint(UI::Border *tint)
            {
                if (!tint) return;
                Color surface = ViewportGlassTint();
                auto &style = tint->GetStyleOverride();
                style.SetBackground(MakeSceneToolbarBrush(surface));
                style.SetBorderWidth(0.f);
                style.SetCornerRadius(6.f);
                tint->InvalidateStyle(EStyleInvalidation::kPaintOnly);
            }

            UI::Border *AddViewportGlassTint(UI::Border *frame)
            {
                auto *tint = frame->AddChild<UI::Border>();
                tint->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
                RefreshViewportGlassTint(tint);
                return tint;
            }

            void RefreshViewportGlassTheme(UI::Border *frame)
            {
                if (!frame) return;
                StyleViewportCard(frame);
                if (!frame->GetChildren().empty())
                    RefreshViewportGlassTint(dynamic_cast<UI::Border *>(frame->GetChildren().front().get()));
            }

            void UpdateViewportGlass(UI::Border *frame, Render::Texture *source, const Vector4f &source_rect, bool toolbar)
            {
                if (frame == nullptr) return;
                auto &style = frame->GetStyleOverride();
                // The first child fills the exact inner rectangle that Border draws, accounting for its outline.
                const Vector4f rect = frame->GetChildren().empty() ? frame->GetArrangeRect() :
                    frame->GetChildren().front()->GetArrangeRect();
                UIBrush next = MakeSceneToolbarBrush(ViewportSurface());
                if (frame->IsVisible() && source && source_rect.z > 1.f && source_rect.w > 1.f &&
                    rect.z > 1.f && rect.w > 1.f)
                {
                    const bool advanced = (g_editor_style._viewport_glass_mode & (toolbar ? 2u : 1u)) != 0u;
                    next._type = advanced ? (toolbar ? EUIBrushType::kBackdropGlassLens : EUIBrushType::kBackdropGlassPanel)
                                          : EUIBrushType::kBackdropBlur;
                    next._texture = source;
                    next._tint = advanced ? ViewportGlassTint() : Colors::kWhite;
                    if (next._type == EUIBrushType::kBackdropGlassLens)
                        next._lens_offset_px = std::clamp(g_editor_style._viewport_lens_offset_px, 1.5f, 8.f);
                    next._uv_rect = {(rect.x-source_rect.x)/source_rect.z,(rect.y-source_rect.y)/source_rect.w,
                                     rect.z/source_rect.z,rect.w/source_rect.w};
                }
                // Advanced material composes surface tint itself; the tint border
                // remains a layout host for unwarped text and controls.
                if (!frame->GetChildren().empty())
                {
                    if (auto *tint = dynamic_cast<UI::Border *>(frame->GetChildren().front().get()))
                    {
                        Color tint_color = ViewportGlassTint();
                        if (next._type == EUIBrushType::kBackdropGlassLens || next._type == EUIBrushType::kBackdropGlassPanel)
                            tint_color.a = 0.f;
                        auto &tint_style = tint->GetStyleOverride();
                        if (tint_style._background._tint != tint_color)
                        {
                            tint_style.SetBackground(MakeSceneToolbarBrush(tint_color));
                            tint->InvalidateStyle(EStyleInvalidation::kPaintOnly);
                        }
                    }
                }
                const auto &old = style._background;
                if (!style.HasOverride(EUIControlVisualOverride::kBackground) ||
                    old._type != next._type || old._texture != next._texture ||
                    old._uv_rect != next._uv_rect || old._tint != next._tint ||
                    old._lens_offset_px != next._lens_offset_px)
                {
                    style.SetBackground(next);
                    frame->InvalidateStyle(EStyleInvalidation::kPaintOnly);
                }
            }

            class ViewportHelpButton final : public EditorToolbarButton
            {
            public:
                ViewportHelpButton() : EditorToolbarButton("?")
                {
                    Name("SceneViewportToolHelp");
                    OnMouseClick() += [](UI::UIEvent &e) { e._is_handled = true; };
                }
            private:
                void RenderImpl(UI::UIRenderer &renderer) override
                {
                    const auto *visual = ToolbarVisual();
                    const f32 diameter = 14.f;
                    const Vector4f circle{_arrange_rect.x+(_arrange_rect.z-diameter)*.5f,
                                          _arrange_rect.y+(_arrange_rect.w-diameter)*.5f,diameter,diameter};
                    const Color ink = IsHovered() || IsPressed() ? ViewportOnAccent() : ViewportMuted();
                    if (IsHovered() || IsPressed())
                        renderer.DrawQuad(circle,_matrix,MakeSceneToolbarBrush(ViewportActive()),Vector4f(diameter*.5f));
                    renderer.DrawBorder(circle,_matrix,Vector4f(1.f),Vector4f(diameter*.5f),ink);
                    constexpr f32 font_size = 10.f;
                    auto *font = UI::TextRenderer::GetFont(UI::EUIFontRole::kBody);
                    const auto layout = UI::TextRenderer::BuildLayout("?",Vector2f::kZero,font_size,font);
                    const Vector4f bounds = UI::TextRenderer::CalculateTextVisualBounds(layout);
                    renderer.DrawTextLayout(layout,{circle.x+(diameter-bounds.z)*.5f-bounds.x,
                        circle.y+(diameter-bounds.w)*.5f-bounds.y},_matrix,font_size,ink,Vector2f::kOne,font);
                }
            };

            template<class Control>
            void StyleViewportButton(Control *button, bool active = false)
            {
                if (!button) return;
                auto &style = button->GetStyleOverride();
                const auto bg = active ? ViewportActive() : Colors::kTransparent;
                const auto border = active ? ViewportBorder() : Colors::kTransparent;
                style.SetNormal(MakeSceneToolbarButtonVisual(bg, border, active ? ViewportOnAccent() : ViewportMuted()));
                style.SetHovered(MakeSceneToolbarButtonVisual(ViewportHover(active), ViewportBorder(), active ? ViewportOnAccent() : ViewportText()));
                style.SetPressed(MakeSceneToolbarButtonVisual(ViewportActive(), ViewportBorder(), ViewportOnAccent()));
                style.SetFocused(MakeSceneToolbarButtonVisual(bg, ViewportActive(), active ? ViewportOnAccent() : ViewportText()));
                style.SetDisabled(MakeSceneToolbarButtonVisual(Colors::kTransparent, Colors::kTransparent, ViewportDisabled()));
                style.SetPadding(UI::Padding(5.0f, 0.0f, 5.0f, 0.0f));
                style.SetMinSize(Vector2f(24.0f, 24.0f));
                style.SetFontSize(12.0f);
                button->InvalidateStyle();
            }

            void StyleViewportSlider(UI::Slider *slider)
            {
                auto &style = slider->GetStyleOverride();
                auto blank = MakeSceneToolbarButtonVisual(Colors::kTransparent, Colors::kTransparent, ViewportText());
                style.SetNormal(blank); style.SetHovered(blank); style.SetPressed(blank); style.SetFocused(blank);
                style.SetTrackBackground(MakeSceneToolbarBrush(ViewportTrack()));
                style.SetTrackFill(MakeSceneToolbarBrush(ViewportActive()));
                style.SetThumb(MakeSceneToolbarBrush(ViewportMuted()));
                style.SetThumbHovered(MakeSceneToolbarBrush(ViewportText()));
                style.SetThumbPressed(MakeSceneToolbarBrush(ViewportText()));
                style.SetThumbSize({13.0f,13.0f});
                style.SetTrackThickness(6.0f);
                style.SetTrackCornerRadius(3.0f);
                style.SetThumbCornerRadius(6.5f);
                style.SetPadding(UI::Padding(2.0f));
                style.SetMinSize({32.0f,24.0f});
                slider->InvalidateStyle();
            }

            void StyleViewportInput(UI::InputBlock *input)
            {
                auto &style = input->GetStyleOverride();
                style.SetNormal(MakeSceneToolbarButtonVisual(Colors::kTransparent, Colors::kTransparent,ViewportText()));
                style.SetHovered(MakeSceneToolbarButtonVisual(ViewportTrack(),ViewportBorder(),ViewportText()));
                style.SetFocused(MakeSceneToolbarButtonVisual(ViewportTrack(),ViewportActive(),ViewportText()));
                style.SetPadding(UI::Padding(3.0f,1.0f,3.0f,1.0f));
                style.SetMinSize({40.f,24.f});
                style.SetFontSize(12.f);
                style.SetFontRole(UI::EUIFontRole::kMonospace);
                input->SetTextRightAligned(true);
                input->InvalidateStyle();
            }

            void StyleViewportCheckBox(UI::CheckBox *checkbox)
            {
                auto &style = checkbox->GetStyleOverride();
                auto blank = MakeSceneToolbarButtonVisual(Colors::kTransparent, Colors::kTransparent, ViewportText());
                style.SetNormal(blank); style.SetHovered(blank); style.SetPressed(blank);
                style.SetFocused(MakeSceneToolbarButtonVisual(Colors::kTransparent, ViewportText(), ViewportText()));
                style.SetDisabled(blank);
                style.SetChecked(MakeSceneToolbarBrush(ViewportActive()));
                style.SetCheckedHovered(MakeSceneToolbarBrush(ViewportActive()));
                style.SetCheckedPressed(MakeSceneToolbarBrush(ViewportActive()));
                style.SetDisabledMark(MakeSceneToolbarBrush(ViewportBorder()));
                style.SetMarkColor(ViewportSurface());
                style.SetPadding(UI::Padding(2.f));
                checkbox->SetSwitchAppearance(true);
                checkbox->InvalidateStyle();
            }

            void StyleViewportScroll(UI::ScrollView *scroll)
            {
                UIControlVisual transparent_scroll_visual;
                transparent_scroll_visual._background._type = EUIBrushType::kNone;
                auto &scroll_style = scroll->GetStyleOverride();
                scroll_style.SetNormal(transparent_scroll_visual);
                scroll_style.SetHovered(transparent_scroll_visual);
                scroll_style.SetFocused(transparent_scroll_visual);
                scroll_style.SetDisabled(transparent_scroll_visual);
                UIScrollBarStyle scrollbar;
                scrollbar._track = MakeSceneToolbarBrush(ViewportTrack());
                scrollbar._track_hovered = scrollbar._track;
                scrollbar._track_disabled = scrollbar._track;
                scrollbar._thumb = MakeSceneToolbarBrush(ViewportBorder());
                scrollbar._thumb_hovered = MakeSceneToolbarBrush(ViewportMuted());
                scrollbar._thumb_pressed = MakeSceneToolbarBrush(ViewportText());
                scrollbar._thumb_disabled = MakeSceneToolbarBrush(ViewportBorder());
                scrollbar._thickness = 6.f;
                scrollbar._track_corner_radius = scrollbar._thumb_corner_radius = 3.f;
                scroll_style.SetVerticalScrollbar(scrollbar);
                scroll_style.SetScrollbarSpacing(4.f);
                scroll->InvalidateStyle();
            }

            void StyleViewportToolControls(UI::UIElement *element)
            {
                if (!element) return;
                if (auto *input = dynamic_cast<UI::InputBlock *>(element)) StyleViewportInput(input);
                else if (auto *slider = dynamic_cast<UI::Slider *>(element)) StyleViewportSlider(slider);
                else if (auto *button = dynamic_cast<UI::Button *>(element)) StyleViewportButton(button);
                else if (auto *dropdown = dynamic_cast<UI::Dropdown *>(element)) StyleViewportButton(dropdown);
                else if (auto *checkbox = dynamic_cast<UI::CheckBox *>(element)) StyleViewportCheckBox(checkbox);
                else
                {
                    if (auto *scroll = dynamic_cast<UI::ScrollView *>(element)) StyleViewportScroll(scroll);
                    if (auto *border = dynamic_cast<UI::Border *>(element))
                    {
                        if (border->Name() == "SceneViewportTrack") StyleViewportCard(border,ViewportTrack(),5.f);
                        else if (border->Name() == "SceneViewportDivider") StyleViewportCard(border,ViewportBorder(),0.f);
                    }
                    if (auto *text = dynamic_cast<UI::Text *>(element))
                    {
                        const Color ink = text->Name() == "SceneCameraSettingsTitle" ? ViewportText() : ViewportMuted();
                        text->_color = ink;
                        text->GetStyleOverride().SetContentColor(ink);
                        text->InvalidateStyle();
                    }
                    for (const auto &child : element->GetChildren()) StyleViewportToolControls(child.get());
                }
            }

            void ApplySceneToolbarButtonStyle(Button *button, bool active)
            {
                StyleViewportButton(button, active);
            }

            void ApplySceneToolbarSmallButtonStyle(Button *button, bool active)
            {
                if (button == nullptr)
                    return;
                ApplySceneToolbarButtonStyle(button, active);
                auto &style = button->GetStyleOverride();
                style.SetMinSize(Vector2f(24.0f, 24.0f));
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
                return std::max(0.05f, distance_to_origin_plane * 2.0f * std::tan(camera->VerticalFov() * k2Radius * 0.5f));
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
        namespace
        {
            namespace CloudCurves = ECS::CloudStructureCurves;

            ECS::EnvironmentComponent *SelectedCloudEnvironment(SceneManagement::Scene *scene, ECS::Entity entity)
            {
                if (!scene || Application::Get()._is_playing_mode || !scene->IsValidEntity(entity) ||
                    scene->IsEntityPendingDelete(entity) || !scene->IsEntityEnabled(entity) ||
                    !scene->GetRegister().IsComponentEnabled<ECS::EnvironmentComponent>(entity))
                    return nullptr;
                auto *env = scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(entity);
                return env && env->_clouds._region_count > 0 ? env : nullptr;
            }

            constexpr int kCloudColumnCount = CloudCurves::kGrid * CloudCurves::kGrid;

            u32 ActiveCloudRegion(const ECS::EnvironmentComponent &env)
            {
                // If the selected region was removed, fall back to Region 1.
                const u32 count = std::min(env._clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions);
                return env._cloud_structure_selected_region < count ? env._cloud_structure_selected_region : 0u;
            }

            bool ValidCloudRegion(const ECS::CloudRegionSettings &r)
            {
                return std::isfinite(r._base) && std::isfinite(r._thickness) && r._thickness > 0.0f &&
                       std::isfinite(r._center_xz.x) && std::isfinite(r._center_xz.y) &&
                       std::isfinite(r._half_extent_xz.x) && std::isfinite(r._half_extent_xz.y) &&
                       r._half_extent_xz.x > 0.0f && r._half_extent_xz.y > 0.0f;
            }

            Vector3f CloudHandlePosition(const ECS::CloudRegionSettings &region, int i, f32 height)
            {
                constexpr f32 kGridToUnit = 2.0f / (CloudCurves::kGrid - 1);
                const f32 u = kGridToUnit * (i % CloudCurves::kGrid) - 1.0f;
                const f32 v = kGridToUnit * (i / CloudCurves::kGrid) - 1.0f;
                return {region._center_xz.x + u * region._half_extent_xz.x,
                        region._base + region._thickness * height,
                        region._center_xz.y + v * region._half_extent_xz.y};
            }

            Vector3f CloudProfileRight(const Camera &camera)
            {
                const auto right = camera.Right();
                const f32 length = std::hypot(right.x, right.z);
                return length > 0.001f ? Vector3f(right.x / length, 0.0f, right.z / length) : Vector3f(1, 0, 0);
            }

            f32 CloudDensitySpan(const ECS::CloudRegionSettings &region)
            {
                // A short horizontal axis next to the selected column. This is density, not XZ displacement.
                return std::min(region._half_extent_xz.x, region._half_extent_xz.y) * 0.25f;
            }

            std::array<Vector3f, 4> CloudProfilePoints(const ECS::CloudRegionSettings &region, int i,
                                                      const CloudCurves::Column &column, const Vector3f &density_axis)
            {
                const f32 lo = CloudCurves::Normal(column.base), hi = CloudCurves::Normal(column.top);
                return {CloudHandlePosition(region, i, lo),
                        CloudHandlePosition(region, i, std::lerp(lo, hi, CloudCurves::Normal(column.h1))) + density_axis * CloudCurves::Normal(column.d1),
                        CloudHandlePosition(region, i, std::lerp(lo, hi, CloudCurves::Normal(column.h2))) + density_axis * CloudCurves::Normal(column.d2),
                        CloudHandlePosition(region, i, hi)};
            }

            bool CloudProfilePlaneHit(Camera &camera, Vector2f mouse, Vector3f anchor, Vector3f right, Vector3f &hit)
            {
                const Vector3f normal{-right.z, 0.0f, right.x};
                const Vector3f ray = camera.ScreenToWorld(mouse);
                const f32 denom = DotProduct(ray, normal);
                if (std::abs(denom) < 1.0e-5f)
                    return false;
                const f32 t = DotProduct(anchor - camera.Position(), normal) / denom;
                if (!std::isfinite(t) || t <= 0.0f)
                    return false;
                hit = camera.Position() + ray * t;
                return true;
            }
        }

        namespace
        {
            using CloudRegion = ECS::CloudRegionSettings;
            constexpr std::array<f32 CloudRegion::*, 3> kCloudAppearance = {
                    &CloudRegion::_coverage, &CloudRegion::_type, &CloudRegion::_density};

            bool SameCloudRegion(const CloudRegion &a, const CloudRegion &b)
            {
                return a._center_xz == b._center_xz && a._half_extent_xz == b._half_extent_xz &&
                       a._base == b._base && a._thickness == b._thickness &&
                       a._coverage == b._coverage && a._type == b._type && a._density == b._density;
            }

            bool SaveCloudRegion(SceneManagement::Scene &scene, ECS::Entity entity, u32 index, const CloudRegion &value)
            {
                auto *env = SelectedCloudEnvironment(&scene, entity);
                const auto *id = scene.FindEntityGuid(entity);
                if (!env || !id || id->IsEmpty() || index >= std::min(env->_clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions))
                    return false;
                const auto previous = env->_clouds.Region(index);
                if (SameCloudRegion(previous, value))
                    return false;
                const auto restore = [index](SceneManagement::Scene &s, ECS::Entity e, const std::any &data)
                {
                    auto *target = s.GetRegister().GetComponent<ECS::EnvironmentComponent>(e);
                    const auto *state = std::any_cast<CloudRegion>(&data);
                    if (!target || !state || index >= target->_clouds._region_count)
                        return false;
                    target->_clouds.Region(index) = *state;
                    return true;
                };
                env->_clouds.Region(index) = value;
                if (!EditorCommandManager::Get().ExecuteCommand(MakeScope<ComponentStateCommand>(
                        scene.LifetimeReference(), *id, "Edit Cloud Region", restore, previous, value))._success)
                {
                    env->_clouds.Region(index) = previous;
                    return false;
                }
                scene.MarkEdited();
                return true;
            }

            struct CloudRegionListState
            {
                std::array<CloudRegion, ECS::EnvironmentCloudSettings::kMaxRegions> _regions;
                u32 _count = 0;
                String _curves;
                Guid _legacy_atlas = Guid::EmptyGuid();
                u32 _selected = 0;
                int _column = 12;
            };

            CloudRegionListState CaptureCloudRegionList(const ECS::EnvironmentComponent &env)
            {
                CloudRegionListState state;
                for (u32 i = 0; i < state._regions.size(); ++i)
                    state._regions[i] = env._clouds.Region(i);
                state._count = env._clouds._region_count;
                state._curves = env._cloud_structure_curves;
                state._legacy_atlas = env._cloud_structure_atlas;
                state._selected = env._cloud_structure_selected_region;
                state._column = env._cloud_structure_column;
                return state;
            }

            void RestoreCloudRegionList(ECS::EnvironmentComponent &env, const CloudRegionListState &state)
            {
                for (u32 i = 0; i < state._regions.size(); ++i)
                    env._clouds.Region(i) = state._regions[i];
                env._clouds._region_count = state._count;
                env._cloud_structure_curves = state._curves;
                env._cloud_structure_atlas = state._legacy_atlas;
                env._cloud_structure_curve_preview.clear();
                env._cloud_structure_selected_region = state._selected;
                env._cloud_structure_column = state._column;
            }

            bool RemoveCloudRegion(SceneManagement::Scene &scene, ECS::Entity entity, u32 index)
            {
                auto *env = SelectedCloudEnvironment(&scene, entity);
                const auto *id = scene.FindEntityGuid(entity);
                if (!env || !id || id->IsEmpty() || index >= std::min(env->_clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions))
                    return false;
                const auto before = CaptureCloudRegionList(*env);
                auto after = before;
                if (!EraseCloudRegionSlot(after._regions, after._curves, after._count, after._selected, index))
                    return false;
                after._column = 12;
                // The imported legacy atlas belongs to Region 1 only; never apply a deleted region's atlas to its successor.
                if (index == 0u)
                    after._legacy_atlas = Guid::EmptyGuid();
                const auto restore = [](SceneManagement::Scene &s, ECS::Entity e, const std::any &data)
                {
                    auto *target = s.GetRegister().GetComponent<ECS::EnvironmentComponent>(e);
                    const auto *state = std::any_cast<CloudRegionListState>(&data);
                    if (!target || !state)
                        return false;
                    RestoreCloudRegionList(*target, *state);
                    return true;
                };
                RestoreCloudRegionList(*env, after);
                if (!EditorCommandManager::Get().ExecuteCommand(MakeScope<ComponentStateCommand>(
                        scene.LifetimeReference(), *id, "Delete Cloud Region", restore, before, after))._success)
                {
                    RestoreCloudRegionList(*env, before);
                    return false;
                }
                scene.MarkEdited();
                return true;
            }

            constexpr int kCloudBoundsCenter = 0, kCloudBoundsBottom = 5, kCloudBoundsTop = 6;
            std::array<Vector3f, 7> CloudBoundsPoints(const CloudRegion &r)
            {
                const f32 x = r._center_xz.x, z = r._center_xz.y, y = r._base + r._thickness * 0.5f;
                return {Vector3f(x, y, z), Vector3f(x - r._half_extent_xz.x, y, z), Vector3f(x + r._half_extent_xz.x, y, z),
                        Vector3f(x, y, z - r._half_extent_xz.y), Vector3f(x, y, z + r._half_extent_xz.y),
                        Vector3f(x, r._base, z), Vector3f(x, r._base + r._thickness, z)};
            }

            template <typename Visitor>
            void VisitCloudRegionEdges(const CloudRegion &region, Visitor &&visit)
            {
                constexpr std::array<int, 4> corners = {0, CloudCurves::kGrid - 1, kCloudColumnCount - 1, kCloudColumnCount - CloudCurves::kGrid};
                for (int i = 0; i < 4; ++i)
                {
                    const int a = corners[i], b = corners[(i + 1) % 4];
                    const auto low_a = CloudHandlePosition(region, a, 0.0f), low_b = CloudHandlePosition(region, b, 0.0f);
                    const auto high_a = CloudHandlePosition(region, a, 1.0f), high_b = CloudHandlePosition(region, b, 1.0f);
                    visit(low_a, low_b);
                    visit(high_a, high_b);
                    visit(low_a, high_a);
                }
            }

            bool ProjectCloudOverlaySegment(const Camera &camera, Vector3f a, Vector3f b,
                                            Vector2f &pa, Vector2f &pb, f32 &da, f32 &db)
            {
                const f32 near_depth = std::max(camera.Near() * 1.01f, .01f);
                da = DotProduct(a - camera.Position(), camera.Forward());
                db = DotProduct(b - camera.Position(), camera.Forward());
                if (!std::isfinite(da) || !std::isfinite(db) || (da < near_depth && db < near_depth))
                    return false;
                if (da < near_depth)
                {
                    a += (b - a) * ((near_depth - da) / (db - da));
                    da = near_depth;
                }
                else if (db < near_depth)
                {
                    b += (a - b) * ((near_depth - db) / (da - db));
                    db = near_depth;
                }
                pa = camera.WorldToScreen(a);
                pb = camera.WorldToScreen(b);
                return std::isfinite(pa.x) && std::isfinite(pa.y) && std::isfinite(pb.x) && std::isfinite(pb.y);
            }

            bool PickCloudRegion(ECS::EnvironmentComponent &env, const Camera &camera, Vector2f mouse)
            {
                const bool ortho = camera.Type() == Render::ECameraType::kOrthographic;
                const auto direction = ortho ? camera.Forward() : camera.ScreenToWorld(mouse);
                const auto origin = ortho ? camera.ScreenToWorld(mouse, 1.0f) : camera.Position();
                const f32 forward = DotProduct(direction, camera.Forward());
                if (!std::isfinite(forward) || forward <= 0.0f)
                    return false;
                // Weather regions deliberately ignore the geometry far plane, just like their overlays.
                const f32 near_t = std::max(0.0f, (camera.Near() -
                    DotProduct(origin - camera.Position(), camera.Forward())) / forward);
                if (!std::isfinite(near_t))
                    return false;

                const u32 current = ActiveCloudRegion(env);
                const u32 count = std::min(env._clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions);
                u32 picked = count;
                f32 best = std::numeric_limits<f32>::infinity();
                for (u32 i = 0; i < count; ++i)
                {
                    const auto &region = env._clouds.Region(i);
                    if (!ValidCloudRegion(region))
                        continue;
                    const Vector3f low(region._center_xz.x - region._half_extent_xz.x,
                                       region._base,
                                       region._center_xz.y - region._half_extent_xz.y);
                    const Vector3f high(region._center_xz.x + region._half_extent_xz.x,
                                        region._base + region._thickness,
                                        region._center_xz.y + region._half_extent_xz.y);
                    f32 enter = -std::numeric_limits<f32>::infinity();
                    f32 exit = std::numeric_limits<f32>::infinity();
                    for (u32 axis = 0; axis < 3; ++axis)
                    {
                        if (!std::isfinite(low[axis]) || !std::isfinite(high[axis]) || !std::isfinite(origin[axis]))
                        {
                            exit = -std::numeric_limits<f32>::infinity();
                            break;
                        }
                        if (direction[axis] == 0.0f)
                        {
                            if (origin[axis] < low[axis] || origin[axis] > high[axis])
                            {
                                exit = -std::numeric_limits<f32>::infinity();
                                break;
                            }
                            continue;
                        }
                        const f32 a = (low[axis] - origin[axis]) / direction[axis];
                        const f32 b = (high[axis] - origin[axis]) / direction[axis];
                        enter = std::max(enter, std::min(a, b));
                        exit = std::min(exit, std::max(a, b));
                        if (enter > exit)
                            break;
                    }
                    if (enter > exit || exit < near_t)
                        continue;
                    // If the ray starts inside the visible box, use the exit face, not a negative entry.
                    const f32 hit = enter >= near_t && enter > 0.0f ? enter : exit;
                    if (std::isfinite(hit) && hit > 0.0f && (hit < best || (hit == best && i == current)))
                    {
                        best = hit;
                        picked = i;
                    }
                }
                if (picked == count)
                    return false;
                if (env._cloud_structure_selected_region != picked)
                {
                    env._cloud_structure_selected_region = picked;
                    env._cloud_structure_column = kCloudColumnCount / 2;
                }
                return true;
            }

            bool CloudBoundsPlanarHit(Camera &camera, Vector2f mouse, f32 y, Vector3f &hit)
            {
                const auto ray = camera.ScreenToWorld(mouse);
                if (std::abs(ray.y) < 1.0e-5f)
                    return false;
                const f32 t = (y - camera.Position().y) / ray.y;
                if (!std::isfinite(t) || t <= 0.0f)
                    return false;
                hit = camera.Position() + ray * t;
                return true;
            }
        }

        struct SceneView::CloudBoundsDrag
        {
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
            Guid _guid = Guid::EmptyGuid();
            u32 _region = 0u;
            int _handle = 0;
            CloudRegion _original;
            CloudRegion _draft;
            Vector3f _anchor;
            Vector3f _plane_hit;
            Vector3f _right;
        };

        namespace
        {
            namespace Coverage = ECS::CloudCoveragePaint;
            enum class CoverageOperation { kAdd, kCut, kRestore, kSmooth, kNoise };
            enum class CoverageTip { kSoftRound, kOrganic, kBand, kBrokenStamp, kCustomAlpha };
            using CoverageAlphaTexture = std::array<u8,Coverage::kSize*Coverage::kSize>;

            Ref<const CoverageAlphaTexture> ReadCoverageAlpha(const Render::Texture2D *texture)
            {
                if (!texture)
                    return {};
                const auto format=texture->PixelFormat();
                if (format!=EALGFormat::kALGFormatR8_UNORM &&
                    format!=EALGFormat::kALGFormatR8G8B8A8_UNORM)
                    return {};
                const auto width=static_cast<size_t>(texture->Width()), height=static_cast<size_t>(texture->Height());
                const size_t pixel_size=format==EALGFormat::kALGFormatR8_UNORM ? 1u : 4u;
                if (!width || !height || height>std::numeric_limits<size_t>::max()/width/pixel_size)
                    return {};
                const auto bytes=texture->TryGetCpuMipData(0);
                if (bytes.size()<width*height*pixel_size)
                    return {};
                auto result=MakeRef<CoverageAlphaTexture>();
                for (int y=0;y<Coverage::kSize;++y)
                for (int x=0;x<Coverage::kSize;++x)
                {
                    Color sample=Colors::kBlack;
                    if (!texture->TryGetPixelBilinear(float(x)/(Coverage::kSize-1),
                                                      float(y)/(Coverage::kSize-1),sample))
                        return {};
                    (*result)[y*Coverage::kSize+x]=Coverage::Quantize(sample.r);
                }
                return result;
            }

            float CoverageSoftAlpha(float distance, float falloff)
            {
                if (distance >= 1.0f)
                    return 0.0f;
                const float t = std::clamp((1.0f-distance)/std::max(falloff,.001f),0.0f,1.0f);
                return t*t*(3.0f-2.0f*t);
            }

            // All tips provide the same grayscale alpha in normalized stamp space.
            // The cluster, stroke guide and rasterizer share the same bounded support.
            float CoverageTipAlpha(CoverageTip tip, float x, float z, float falloff,
                                   const CoverageAlphaTexture *custom)
            {
                if (std::abs(x) >= 1.0f || std::abs(z) >= 1.0f)
                    return 0.0f;
                if (tip == CoverageTip::kCustomAlpha)
                {
                    if (!custom)
                        return 0.0f;
                    constexpr int size=Coverage::kSize;
                    const float u=(x*.5f+.5f)*(size-1), v=(z*.5f+.5f)*(size-1);
                    const int x0=int(u), y0=int(v), x1=std::min(x0+1,size-1), y1=std::min(y0+1,size-1);
                    const auto r=[&](int i,int j) { return float((*custom)[j*size+i]); };
                    return std::lerp(std::lerp(r(x0,y0),r(x1,y0),u-x0),
                                     std::lerp(r(x0,y1),r(x1,y1),u-x0),v-y0)/255.0f;
                }
                if (tip == CoverageTip::kSoftRound)
                    return CoverageSoftAlpha(std::hypot(x,z),falloff);
                if (tip == CoverageTip::kBand)
                {
                    const float bend = .10f*std::sin(3.0f*x);
                    const float width = .42f+.07f*std::cos(5.0f*x+.5f);
                    return CoverageSoftAlpha(std::hypot(x,(z-bend)/width),falloff);
                }
                const auto lobe = [=](float cx, float cz, float rx, float rz)
                {
                    const float u=(x-cx)/rx, v=(z-cz)/rz;
                    const float relief=.075f*std::sin(4.8f*x+3.6f*z)+.055f*std::cos(7.2f*z-2.0f*x);
                    return CoverageSoftAlpha(std::hypot(u,v)*(1.0f+relief),falloff);
                };
                if (tip == CoverageTip::kBrokenStamp)
                    return std::max({lobe(-.46f,-.24f,.30f,.34f),
                                     .86f*lobe(.40f,.22f,.38f,.29f),
                                     .62f*lobe(.35f,-.51f,.23f,.20f),
                                     .53f*lobe(-.22f,.52f,.22f,.19f)});
                return std::max({lobe(-.10f,-.05f,.70f,.60f),
                                 .96f*lobe(.43f,-.15f,.43f,.37f),
                                 .92f*lobe(.19f,.39f,.44f,.42f),
                                 .76f*lobe(-.47f,.29f,.36f,.33f)});
            }

            Coverage::Pixel ApplyCoverageAlpha(const Coverage::Grid &base, int x, int y,
                                               CoverageOperation operation, float alpha,
                                               float world_x, float world_z, float cell)
            {
                const auto old = base[y*Coverage::kSize+x];
                const float w0=old._weight/255.0f, p0=w0*(old._target/255.0f);
                float w=w0, p=p0;
                switch (operation)
                {
                case CoverageOperation::kAdd:
                case CoverageOperation::kCut:
                    w=std::lerp(w0,1.0f,alpha);
                    p=std::lerp(p0,operation == CoverageOperation::kAdd ? 1.0f : 0.0f,alpha);
                    break;
                case CoverageOperation::kRestore:
                    // Keep the target bits for a pure reveal, as in the old eraser.
                    return {old._target,Coverage::Quantize(w0*(1.0f-alpha))};
                case CoverageOperation::kSmooth:
                {
                    // Blur both affine terms from the immutable stroke base, not the NOAA image.
                    float ws=0.0f, ps=0.0f;
                    for(int j=-1;j<=1;++j)
                    for(int i=-1;i<=1;++i)
                    {
                        const int px=std::clamp(x+i,0,Coverage::kSize-1), py=std::clamp(y+j,0,Coverage::kSize-1);
                        const auto n=base[py*Coverage::kSize+px];
                        const float k=float((i==0?2:1)*(j==0?2:1))/16.0f;
                        const float nw=n._weight/255.0f;
                        ws+=k*nw; ps+=k*nw*(n._target/255.0f);
                    }
                    w=std::lerp(w0,ws,alpha); p=std::lerp(p0,ps,alpha);
                    break;
                }
                case CoverageOperation::kNoise:
                {
                    // Break up existing painted overrides. World-anchored, no new
                    // paint on bare source, and no high-frequency per-texel randomness.
                    const float scale=.76f/std::max(cell,1.0f);
                    const float n=.68f*std::sin((world_x+.47f*world_z)*scale)
                                 +.32f*std::sin((world_z-.61f*world_x)*scale*.73f+1.7f);
                    return {old._target,Coverage::Quantize(w0*(1.0f-.45f*alpha*(.5f+.5f*n)))};
                }
                }
                return {w>0.0f ? Coverage::Quantize(p/w) : old._target,Coverage::Quantize(w)};
            }

            struct CoverageDomain
            {
                Vector2f _origin;
                f32 _extent;
                Vector2f Uv(Vector3f p) const { return {(p.x - _origin.x) / _extent, (p.z - _origin.y) / _extent}; }
            };

            CoverageDomain CloudCoverageDomain(const ECS::EnvironmentComponent &env)
            {
                const auto safe = [](f32 v, f32 fallback) { return std::isfinite(v) ? v : fallback; };
                return {{safe(env._cloud_coverage_origin.x, 0), safe(env._cloud_coverage_origin.y, 0)},
                        std::clamp(safe(env._cloud_coverage_size, 33333.333f), 1000.0f, 200000.0f)};
            }

            ECS::EnvironmentComponent *PaintableEnvironment(SceneManagement::Scene *scene, ECS::Entity entity)
            {
                auto *env = SelectedCloudEnvironment(scene, entity);
                if (!env)
                    return nullptr;
                // Match EnvironmentSystem's active component selection. Editing another component would not preview.
                for (auto other : scene->GetRegister().EntityView<ECS::EnvironmentComponent>())
                    if (other < entity && scene->GetRegister().IsComponentEnabled<ECS::EnvironmentComponent>(other))
                        return nullptr;
                return env;
            }

            bool CoverageInsideRegion(const CloudRegion &region, f32 x, f32 z)
            {
                const f32 u = (x - region._center_xz.x) / region._half_extent_xz.x;
                const f32 v = (z - region._center_xz.y) / region._half_extent_xz.y;
                return u * u + v * v <= 1.0f;
            }

            bool CoveragePlaneHit(const Camera &camera, Vector2f mouse, f32 y, Vector3f &hit)
            {
                const bool ortho = camera.Type() == Render::ECameraType::kOrthographic;
                const auto ray = ortho ? camera.Forward() : camera.ScreenToWorld(mouse);
                const auto origin = ortho ? camera.ScreenToWorld(mouse, 1.0f) : camera.Position();
                if (std::abs(ray.y) < 0.0125f)
                    return false;
                const f32 t = (y - origin.y) / ray.y;
                if (!std::isfinite(t) || t < 0.0f)
                    return false;
                hit = origin + ray * t;
                return std::isfinite(hit.x) && std::isfinite(hit.z);
            }

            bool SaveCoveragePaint(SceneManagement::Scene &scene, ECS::Entity entity, const String &value)
            {
                auto *env = PaintableEnvironment(&scene, entity);
                const auto *id = scene.FindEntityGuid(entity);
                if (!env || !id || id->IsEmpty() || env->_cloud_coverage_paint == value)
                    return false;
                const auto before = env->_cloud_coverage_paint;
                auto restore = [](SceneManagement::Scene &s, ECS::Entity e, const std::any &value)
                {
                    auto *target = s.GetRegister().GetComponent<ECS::EnvironmentComponent>(e);
                    const auto *data = std::any_cast<String>(&value);
                    if (!target || !data)
                        return false;
                    target->_cloud_coverage_paint = *data;
                    return true;
                };
                env->_cloud_coverage_paint = value;
                if (!EditorCommandManager::Get().ExecuteCommand(MakeScope<ComponentStateCommand>(
                        scene.LifetimeReference(), *id, "Paint Cloud Coverage", restore, before, value))._success)
                {
                    env->_cloud_coverage_paint = before;
                    return false;
                }
                scene.MarkEdited();
                return true;
            }

            Ref<Render::Texture2D> MakeCoverageStrokeMap(const String &encoded, int mode = 0)
            {
                const auto doc = Coverage::RasterizeDocument(Coverage::DecodeDocument(encoded));
                const auto &grid = mode==1 ? doc._types : doc._coverage;
                constexpr auto size = static_cast<u16>(Coverage::kSize);
                Vector<u8> pixels(grid.size() * 4u);
                for (size_t i = 0; i < grid.size(); ++i)
                {
                    if(mode==2)
                    {
                        const float x=Coverage::DecodeVelocity(doc._flow[i]._x), z=Coverage::DecodeVelocity(doc._flow[i]._z);
                        pixels[i*4u]=Coverage::Quantize(.5f+.5f*x);
                        pixels[i*4u+1]=Coverage::Quantize(std::min(1.f,std::hypot(x,z)));
                        pixels[i*4u+2]=Coverage::Quantize(.5f+.5f*z);
                        pixels[i*4u+3]=255u;
                        continue;
                    }
                    const f32 weight = grid[i]._weight / 255.0f, target = grid[i]._target / 255.0f;
                    pixels[i * 4u] = Coverage::Quantize(.08f + .87f * weight * (1.0f - target));
                    pixels[i * 4u + 1] = Coverage::Quantize(.08f + .64f * weight * target);
                    pixels[i * 4u + 2] = Coverage::Quantize(.10f + .85f * weight * target);
                    pixels[i * 4u + 3] = 255u;
                }
                auto result = Render::Texture2D::Create(size, size, Render::ETextureFormat::kRGBA8UNorm);
                result->Name("Cloud Coverage Overrides Preview");
                result->SetPixelData(pixels.data(), 0);
                result->Apply();
                return result;
            }
        }

        struct SceneView::CloudPaintState
        {
            enum class Preview { kClouds, kComposite, kSource, kOverrides, kTypes, kFlow };
            struct Stroke
            {
                std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
                Guid _entity = Guid::EmptyGuid();
                u32 _region_index = 0u;
                CloudRegion _region;
                CoverageDomain _domain{};
                Coverage::Grid _base{}, _grid{};
                Coverage::PaintDocument _doc;
                Coverage::FlowGrid _flow_base{};
                float _flow_direction=0.f,_flow_amount=1.f;
                bool _flow_along_stroke=false;
                int _author_mode = 0;
                float _type_target=.5f, _stamp_aspect=1.f, _stamp_rotation=0.f;
                bool _object_initialized=false;
                int _object_index=-1;
                Vector2f _object_offset{};
                String Encode() const
                {
                    auto doc=_doc;
                    if (_author_mode==0) doc._coverage=_grid;
                    else if (_author_mode==1) doc._types=_grid;
                    return Coverage::EncodeDocument(doc);
                }
                std::array<float, Coverage::kSize * Coverage::kSize> _alpha{};
                String _before;
                Render::CloudCoveragePreview _published;
                CoverageOperation _operation = CoverageOperation::kAdd;
                CoverageTip _tip = CoverageTip::kSoftRound;
                Ref<const CoverageAlphaTexture> _custom;
                f32 _radius_m = 0.0f, _strength = 1.0f, _falloff = 0.4f;
                Vector3f _last_hit{};
                Vector2f _axis{1.0f,0.0f};
                double _carry_m = 0.0;
                bool _has_last = false, _stamped = false, _dirty = false;
                std::chrono::steady_clock::time_point _next_publish{};
            };
            std::optional<Stroke> _stroke;
            CoverageOperation _operation = CoverageOperation::kAdd;
            CoverageTip _tip = CoverageTip::kSoftRound;
            Ref<const CoverageAlphaTexture> _custom;
            bool _custom_rejected=false;
            Preview _preview = Preview::kClouds;
            int _author_mode=0; // coverage, type, place, move, transform, delete stamp, flow brush
            float _flow_direction=0.f,_flow_amount=1.f;
            bool _flow_along_stroke=false;
            UI::InputBlock *_erosion_input=nullptr,*_flow_speed_input=nullptr;
            String _settings_payload;
            Coverage::FlowGrid _settings_flow{};
            u8 _settings_speed=Coverage::kDefaultFlowSpeed;
            bool _settings_has_flow=false;
            float _type_target=.5f, _stamp_aspect=1.f, _stamp_rotation=0.f;
            f32 _radius_m = 1600.0f, _strength = 0.8f, _falloff = 0.4f;
            bool _top_view = false;
            Vector3f _return_position{};
            Quaternion _return_rotation{};
            Render::ECameraType _return_projection = Render::ECameraType::kPerspective;
            f32 _return_size = 10.0f;
            Ref<Render::Texture2D> _map_visible, _map_pending;
            Preview _map_mode = Preview::kClouds;
            Guid _map_source = Guid::EmptyGuid();
            u64 _map_revision = 0u;
            Coverage::SourceRemap _map_remap{};
            String _map_paint;
            std::chrono::steady_clock::time_point _next_map{};
        };

        // Reusable viewport-tool shell. Future editing tools supply the title, help and mode bodies;
        // the shell owns disclosure/exit and segmented control geometry.
        struct SceneViewportToolCard
        {
            UI::Border *frame = nullptr, *tab_frame = nullptr;
            UI::Canvas *canvas = nullptr;
            UI::HorizontalBox *tabs = nullptr;
            UI::Button *header = nullptr, *help = nullptr, *exit = nullptr;
            void Build(UI::Canvas *parent, const String &title, const String &tooltip)
            {
                frame = parent->AddChild<UI::Border>();
                frame->Name("SceneViewportContextTool");
                frame->SetVisible(false);
                StyleViewportCard(frame);
                auto *glass_tint = AddViewportGlassTint(frame);
                canvas = glass_tint->AddChild<UI::Canvas>();
                canvas->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill);
                header = canvas->AddChild<EditorIconButton>(EEditorIcon::ChevronDown,title,14.f);
                help = canvas->AddChild<ViewportHelpButton>();
                help->SetTooltip(tooltip);
                exit = canvas->AddChild<EditorIconButton>(EEditorIcon::Close,"Esc",12.f);
                exit->SetTooltip("Exit editing tool (Esc)");
                exit->SetVisible(false);
                for (auto *button : {header,help,exit}) StyleViewportButton(button);
                tab_frame = canvas->AddChild<UI::Border>();
                tab_frame->Name("SceneViewportTrack");
                StyleViewportCard(tab_frame,ViewportTrack(),5.f);
                tab_frame->SetPadding(UI::Padding(2.f));
                tab_frame->SetVisible(false);
                tabs = tab_frame->AddChild<UI::HorizontalBox>();
                tabs->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill);
            }
            void Layout(f32 x, f32 y, f32 width, f32 height)
            {
                const auto title_layout = UI::TextRenderer::BuildLayout(header->GetText(),Vector2f::kZero,12.f,
                    UI::TextRenderer::GetFont(UI::EUIFontRole::kBody));
                const f32 desired = UI::TextRenderer::CalculateTextVisualBounds(title_layout).z + 29.f;
                constexpr f32 header_inset = 8.f, help_gap = 2.f, help_width = 20.f;
                const bool expanded = exit->IsVisible();
                // A collapsed tool is a compact button, not an empty full-width card.
                const f32 compact_width = desired + 2.f*header_inset + help_gap + help_width;
                if (!expanded) width = std::min(width,compact_width);
                frame->GetSlotAs<UI::CanvasSlot>().Position({x,y}).Size({width,height});
                const f32 required_width = compact_width + (expanded ? 59.f : 0.f);
                const bool show_help = width >= required_width;
                const f32 title_width = std::min(desired,width-2.f*header_inset-(expanded ? 59.f : 0.f));
                header->GetSlotAs<UI::CanvasSlot>().Position({header_inset,4.f}).Size({title_width,27.f});
                help->SetVisible(show_help);
                help->GetSlotAs<UI::CanvasSlot>().Position({header_inset+help_gap+title_width,4.f}).Size({help_width,27.f});
                exit->GetSlotAs<UI::CanvasSlot>().Position({width-59.f,5.f}).Size({50.f,25.f});
                tab_frame->GetSlotAs<UI::CanvasSlot>().Position({10.f,43.f}).Size({width-20.f,30.f});
            }
        };

        struct SceneView::CloudToolUi : SceneViewportToolCard
        {
            UI::Button *box = nullptr, *lattice = nullptr;
            std::array<UI::Slider*,3> sliders{};
            std::array<UI::Text*,4> labels{};
            ObjectId scene_id = kInvalidObjectId;
            ECS::Entity entity = ECS::kInvalidEntity;
            u32 history_subscription = 0;
            int last_mode = -1;
            struct Drag
            {
                std::weak_ptr<SceneManagement::SceneLifetimeReference> scene;
                Guid guid = Guid::EmptyGuid();
                u32 index = 0, field = 0;
                CloudRegion before, draft;
            };
            std::optional<Drag> drag;

            static f32 SliderValue(u32 field, f32 value)
            {
                value = std::clamp(value, 0.f, 1.f);
                return field == 2 ? std::sqrt(value) : value;
            }

            void Finish(SceneView &view, bool commit)
            {
                if (!drag) return;
                const auto working = std::move(*drag);
                drag.reset();
                const auto lifetime = working.scene.lock();
                auto *scene = lifetime ? lifetime->_scene : nullptr;
                if (!scene) return;
                const auto e = scene->FindEntity(working.guid);
                auto *env = scene->IsValidEntity(e) && !scene->IsEntityPendingDelete(e)
                    ? scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(e) : nullptr;
                if (!env || working.index >= std::min(env->_clouds._region_count,ECS::EnvironmentCloudSettings::kMaxRegions) ||
                    !SameCloudRegion(env->_clouds.Region(working.index), working.draft)) return;
                env->_clouds.Region(working.index) = working.before;
                if (commit && SceneMgr::Get().ActiveScene() == scene && Selection::FirstEntity() == e &&
                    view._cloud_region_panel->IsVisible() && ActiveCloudRegion(*env) == working.index)
                    SaveCloudRegion(*scene, e, working.index, working.draft);
            }

            void Change(SceneView &view, u32 field, f32 position)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                const auto e = Selection::FirstEntity();
                auto *env = SelectedCloudEnvironment(scene,e);
                if (!env || !view._cloud_region_panel->IsVisible() || scene->ID() != view._cloud_region_panel_scene ||
                    e != view._cloud_region_panel_entity || ActiveCloudRegion(*env) != view._cloud_region_panel_index) return;
                const u32 index = view._cloud_region_panel_index;
                const f32 value = field == 2 ? position * position : position;
                if (!drag)
                {
                    view.FinishCloudBounds(false);
                    if (view._cloud_gesture) view._cloud_gesture->Finish(false);
                }
                if (!sliders[field]->IsPressed())
                {
                    Finish(view,false);
                    auto next = env->_clouds.Region(index);
                    next.*kCloudAppearance[field] = value;
                    SaveCloudRegion(*scene,e,index,next);
                    return;
                }
                if (!drag)
                {
                    const auto *guid = scene->FindEntityGuid(e);
                    if (!guid || guid->IsEmpty()) return;
                    const auto before = env->_clouds.Region(index);
                    drag.emplace(Drag{scene->LifetimeReference(),*guid,index,field,before,before});
                }
                if (drag->field != field || drag->index != index || drag->guid != scene->GetEntityGuid(e) ||
                    !SameCloudRegion(env->_clouds.Region(index),drag->draft)) { Finish(view,false); return; }
                drag->draft.*kCloudAppearance[field] = value;
                env->_clouds.Region(index) = drag->draft;
                view._cloud_region_inputs[field]->SetContent(std::format("{:.3f}",value), false);
            }

            void StyleMode(SceneView &view)
            {
                const bool region = view._cloud_region_panel && view._cloud_region_panel->IsVisible();
                const bool paint = view._cloud_paint_panel && view._cloud_paint_panel->IsVisible();
                const int mode = region ? 1 : paint ? 2 : 0;
                if (mode == last_mode) return;
                last_mode = mode;
                tab_frame->SetVisible(mode != 0);
                exit->SetVisible(mode != 0);
                StyleViewportButton(view._cloud_region_button,region);
                StyleViewportButton(view._cloud_paint_button,paint);
                view.UpdateSceneToolbarLayout();
            }

            void OpenRegion(SceneView &view)
            {
                auto *env = SelectedCloudEnvironment(SceneMgr::Get().ActiveScene(),Selection::FirstEntity());
                if (!env || (view.IsSceneCamera2D() && (!view._cloud_paint || !view._cloud_paint->_top_view))) return;
                if (view._cloud_region_panel->IsVisible()) return;
                view.FinishCloudPaint(false);
                if (view._cloud_paint && view._cloud_paint->_top_view) view.ToggleCloudPaintTopView();
                view._cloud_paint_panel->SetVisible(false);
                view._cloud_region_panel->SetVisible(true);
                view._cloud_region_panel_scene = kInvalidObjectId;
                view.UpdateCloudRegionTools();
                StyleMode(view);
            }
            void OpenPaint(SceneView &view)
            {
                if (!PaintableEnvironment(SceneMgr::Get().ActiveScene(),Selection::FirstEntity()) || view._cloud_paint_panel->IsVisible()) return;
                Finish(view,false);
                view.FinishCloudBounds(false);
                if (view._cloud_gesture) view._cloud_gesture->Finish(false);
                view._cloud_region_panel->SetVisible(false);
                view._cloud_paint_panel->SetVisible(true);
                StyleMode(view);
            }

            void Refresh(SceneView &view)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                const auto selected = Selection::FirstEntity();
                const auto *env = SelectedCloudEnvironment(scene,selected);
                const ObjectId id = scene ? scene->ID() : kInvalidObjectId;
                if (scene_id != id || entity != selected || !env)
                {
                    if (view._cloud_region_panel->IsVisible() || view._cloud_paint_panel->IsVisible()) view.CloseCloudRegionTools();
                    scene_id = id;
                    entity = selected;
                }
                const bool show = env && (!view.IsSceneCamera2D() || PaintableEnvironment(scene,selected));
                frame->SetVisible(show);
                view._cloud_region_button->SetInteractiveEnabled(env && (!view.IsSceneCamera2D() || view._cloud_paint->_top_view));
                view._cloud_paint_button->SetInteractiveEnabled(PaintableEnvironment(scene,selected) != nullptr);
                if (drag && (!view._cloud_region_panel->IsVisible() || Input::IsKeyDownAccurate(EKey::kESCAPE) ||
                    UI::UIManager::Get()->_capture_target != sliders[drag->field])) Finish(view,false);
                StyleMode(view);
            }
        };

        bool SceneView::BeginCloudPaint(Vector2f mouse)
        {
            _cloud_paint_consumed = false;
            if (!_cloud_paint || !_cloud_paint_panel || !_cloud_paint_panel->IsVisible() || !Camera::sCurrent ||
                _is_camera_input_active)
                return false;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            const auto *env = PaintableEnvironment(scene, entity);
            if (!env || _cloud_paint->_stroke ||
                ((_cloud_paint->_author_mode < 2 || _cloud_paint->_author_mode==6) && _cloud_paint->_tip == CoverageTip::kCustomAlpha && !_cloud_paint->_custom))
                return true; // In paint mode, do not fall through to object selection.
            const auto *id = scene->FindEntityGuid(entity);
            if (!id || id->IsEmpty() || Render::ReadCloudCoveragePreview(*scene, *id))
                return true;
            const u32 index = ActiveCloudRegion(*env);
            const auto &region = env->_clouds.Region(index);
            if (!ValidCloudRegion(region))
                return true;
            auto &stroke = _cloud_paint->_stroke.emplace();
            stroke._scene = scene->LifetimeReference();
            stroke._entity = *id;
            stroke._region_index = index;
            stroke._region = region;
            stroke._domain = CloudCoverageDomain(*env);
            stroke._doc=Coverage::DecodeDocument(env->_cloud_coverage_paint);
            stroke._flow_base=stroke._doc._flow;
            stroke._flow_direction=_cloud_paint->_flow_direction;
            stroke._flow_amount=_cloud_paint->_flow_amount;
            stroke._flow_along_stroke=_cloud_paint->_flow_along_stroke;
            stroke._author_mode=_cloud_paint->_author_mode;
            stroke._type_target=_cloud_paint->_type_target;
            stroke._stamp_aspect=_cloud_paint->_stamp_aspect;
            stroke._stamp_rotation=_cloud_paint->_stamp_rotation;
            stroke._base=stroke._grid=stroke._author_mode==1 ? stroke._doc._types : stroke._doc._coverage;
            stroke._before = env->_cloud_coverage_paint;
            stroke._operation = _cloud_paint->_operation;
            stroke._tip = _cloud_paint->_tip;
            stroke._custom = _cloud_paint->_custom;
            stroke._radius_m = std::clamp(_cloud_paint->_radius_m, stroke._domain._extent / Coverage::kSize, stroke._domain._extent * .5f);
            stroke._strength = _cloud_paint->_strength;
            stroke._falloff = _cloud_paint->_falloff;
            _cloud_paint_consumed = true;
            MoveCloudPaint(mouse);
            return true;
        }

        void SceneView::MoveCloudPaint(Vector2f mouse)
        {
            if (!_cloud_paint || !_cloud_paint->_stroke)
                return;
            auto &stroke = *_cloud_paint->_stroke;
            const auto owner = stroke._scene.lock();
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            auto *env = PaintableEnvironment(scene, entity);
            const auto domain = env ? CloudCoverageDomain(*env) : CoverageDomain{};
            if (!owner || owner->_scene != scene || !env || scene->FindEntity(stroke._entity) != entity || !Camera::sCurrent ||
                ActiveCloudRegion(*env) != stroke._region_index || !SameCloudRegion(env->_clouds.Region(stroke._region_index), stroke._region) ||
                env->_cloud_coverage_paint != stroke._before || Render::ReadCloudCoveragePreview(*scene, stroke._entity) != stroke._published ||
                domain._origin != stroke._domain._origin || domain._extent != stroke._domain._extent)
            {
                FinishCloudPaint(false);
                return;
            }
            const auto publish = [&]()
            {
                const auto now = std::chrono::steady_clock::now();
                if (stroke._dirty && now >= stroke._next_publish)
                {
                    auto encoded = stroke.Encode();
                    if (!stroke._published || *stroke._published != encoded)
                    {
                        auto preview = MakeRef<const String>(std::move(encoded));
                        if (!Render::ReplaceCloudCoveragePreview(*scene, stroke._entity, stroke._published, preview))
                        {
                            FinishCloudPaint(false);
                            return;
                        }
                        stroke._published = std::move(preview);
                    }
                    stroke._next_publish = now + std::chrono::milliseconds(75);
                    stroke._dirty = false;
                }

            };
            // Stamps stay editable; rasterization happens in Environment.
            if (stroke._author_mode>=2 && stroke._author_mode<=5)
            {
                Vector3f hit;
                if (!CoveragePlaneHit(*Camera::sCurrent,mouse,stroke._region._base,hit)) return;
                const auto uv=domain.Uv(hit);
                if (uv.x<0 || uv.x>1 || uv.y<0 || uv.y>1 ||
                    !CoverageInsideRegion(stroke._region,hit.x,hit.z)) return;
                auto &objects=stroke._doc._objects;
                auto set_transform=[&](Coverage::ShapeObject &o)
                {
                    o._rx=std::clamp(stroke._radius_m/domain._extent,1.f/Coverage::kSize,.5f);
                    o._rz=std::clamp(o._rx*stroke._stamp_aspect,1.f/Coverage::kSize,.5f);
                    o._rotation=stroke._stamp_rotation;
                };
                if (!stroke._object_initialized)
                {
                    stroke._object_initialized=true;
                    if (stroke._author_mode==2)
                    {
                        if (objects.size()>=Coverage::kMaxShapeObjects) return;
                        Coverage::ShapeObject o;
                        o._u=uv.x; o._v=uv.y; set_transform(o);
                        o._strength=stroke._strength; o._falloff=stroke._falloff;
                        o._type=stroke._type_target;
                        o._coverage=stroke._operation==CoverageOperation::kCut ? 0.f : 1.f;
                        o._channels=stroke._operation==CoverageOperation::kCut ? 1u : 3u;
                        objects.push_back(o);
                        stroke._object_index=static_cast<int>(objects.size()-1);
                        stroke._dirty=true;
                    }
                    else
                    {
                        for (int i=int(objects.size())-1;i>=0;--i)
                            if (Coverage::ObjectDistance(objects[i],uv.x,uv.y)<1.f)
                            {
                                stroke._object_index=i;
                                break;
                            }
                        if (stroke._object_index<0) return;
                        auto &o=objects[stroke._object_index];
                        stroke._object_offset={o._u-uv.x,o._v-uv.y};
                        if (stroke._author_mode==4)
                        {
                            set_transform(o);
                            stroke._dirty=true;
                        }
                        else if (stroke._author_mode==5)
                        {
                            objects.erase(objects.begin()+stroke._object_index);
                            stroke._object_index=-1;
                            stroke._dirty=true;
                        }
                    }
                }
                if ((stroke._author_mode==2 || stroke._author_mode==3) && stroke._object_index>=0)
                {
                    auto &o=objects[stroke._object_index];
                    const float u=std::clamp(uv.x+stroke._object_offset.x,0.f,1.f);
                    const float v=std::clamp(uv.y+stroke._object_offset.y,0.f,1.f);
                    stroke._dirty |= o._u!=u || o._v!=v;
                    o._u=u; o._v=v;
                }
                publish();
                return;
            }
            const auto stamp = [&](Vector3f point)
            {
                static constexpr int size=Coverage::kSize;
                const float cell=domain._extent/size;
                const auto uv=domain.Uv(point);
                // A rotated [-1,1]^2 tip fits this disk. Per-tip alpha bounds
                // and the selected region mask still decide each affected texel.
                const float r=1.415f*stroke._radius_m/domain._extent;
                const auto begin=[r](float t){ return std::clamp(int(std::floor((t-r)*size)),0,size); };
                const auto end=[r](float t){ return std::clamp(int(std::ceil((t+r)*size)),0,size); };
                for (int y=begin(uv.y);y<end(uv.y);++y)
                for (int x=begin(uv.x);x<end(uv.x);++x)
                {
                    const float wx=domain._origin.x+(x+.5f)*cell, wz=domain._origin.y+(y+.5f)*cell;
                    if (!CoverageInsideRegion(stroke._region,wx,wz))
                        continue;
                    const float dx=(wx-point.x)/stroke._radius_m, dz=(wz-point.z)/stroke._radius_m;
                    const float tx=dx*stroke._axis.x+dz*stroke._axis.y;
                    const float tz=dz*stroke._axis.x-dx*stroke._axis.y;
                    const float a=stroke._strength*CoverageTipAlpha(stroke._tip,tx,tz,stroke._falloff,stroke._custom.get());
                    const int index=y*size+x;
                    if (a<=stroke._alpha[index])
                        continue;
                    stroke._alpha[index]=a;
                    if(stroke._author_mode==6)
                    {
                        Coverage::FlowVector target{};
                        if(stroke._operation==CoverageOperation::kAdd)
                        {
                            const float angle=stroke._flow_direction*Math::kTwoPi;
                            const Vector2f axis=stroke._flow_along_stroke && stroke._has_last ? stroke._axis :
                                Vector2f{std::cos(angle),std::sin(angle)};
                            target={axis.x*stroke._flow_amount,axis.y*stroke._flow_amount};
                        }
                        else if(stroke._operation==CoverageOperation::kSmooth)
                        {
                            for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i)
                            {
                                const auto f=stroke._flow_base[std::clamp(y+j,0,size-1)*size+std::clamp(x+i,0,size-1)];
                                target.x+=Coverage::DecodeVelocity(f._x)/9.f;
                                target.z+=Coverage::DecodeVelocity(f._z)/9.f;
                            }
                        }
                        auto &current=stroke._doc._flow[index];
                        const auto next=Coverage::BlendFlowPixel(stroke._flow_base[index],target,a);
                        stroke._dirty |= !(current==next);
                        current=next;
                        continue;
                    }
                    auto pixel=ApplyCoverageAlpha(stroke._base,x,y,stroke._operation,a,wx,wz,cell);
                    if (stroke._author_mode==1 && stroke._operation==CoverageOperation::kAdd)
                    {
                        pixel=stroke._base[index];
                        Coverage::CompositePixel(pixel,stroke._type_target,a);
                    }
                    auto &current=stroke._grid[index];
                    stroke._dirty |= current._target!=pixel._target || current._weight!=pixel._weight;
                    current=pixel;
                }
            };
            Vector3f hit;
            const bool plane_hit=CoveragePlaneHit(*Camera::sCurrent,mouse,stroke._region._base,hit);
            const auto uv=plane_hit ? domain.Uv(hit) : Vector2f{};
            const bool valid=plane_hit && uv.x>=0 && uv.x<=1 && uv.y>=0 && uv.y<=1 &&
                CoverageInsideRegion(stroke._region,hit.x,hit.z);
            if (!valid)
            {
                stroke._has_last=false;
                stroke._carry_m=0.0;
            }
            else if (stroke._tip == CoverageTip::kBrokenStamp)
            {
                // One broken cluster per click, never a trail of repeated decals.
                if (!stroke._stamped)
                {
                    stamp(hit);
                    stroke._stamped=true;
                }
            }
            else if (!stroke._has_last)
            {
                stroke._axis={1.0f,0.0f};
                stamp(hit);
                stroke._last_hit=hit;
                stroke._has_last=true;
            }
            else
            {
                const auto delta=hit-stroke._last_hit;
                const double distance=std::hypot(double(delta.x),double(delta.z));
                if (distance>0.0)
                {
                    const double spacing=.24*stroke._radius_m;
                    if (stroke._tip == CoverageTip::kBand || (stroke._author_mode==6 && stroke._flow_along_stroke))
                        stroke._axis={float(delta.x/distance),float(delta.z/distance)};
                    // Integrate the raw hit polyline by world-space arc length.
                    // The domain and the one-texel minimum radius bound the loop.
                    double t=spacing-stroke._carry_m;
                    while (t<=distance)
                    {
                        stamp(stroke._last_hit+delta*float(t/distance));
                        t+=spacing;
                    }
                    stroke._carry_m=std::clamp(spacing-(t-distance),0.0,spacing);
                    stroke._last_hit=hit;
                }
            }
            publish();
        }

        void SceneView::FinishCloudPaint(bool commit)
        {
            if (!_cloud_paint || !_cloud_paint->_stroke)
                return;
            auto stroke = std::move(*_cloud_paint->_stroke);
            _cloud_paint->_stroke.reset();
            const auto owner = stroke._scene.lock();
            auto *scene = owner ? owner->_scene : nullptr;
            if (!scene)
                return;
            const auto entity = scene->FindEntity(stroke._entity);
            auto *env = scene->IsValidEntity(entity) && !scene->IsEntityPendingDelete(entity) ?
                scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(entity) : nullptr;
            if (stroke._published && !Render::ReplaceCloudCoveragePreview(*scene, stroke._entity, stroke._published, nullptr))
                return;
            if (!env)
                return;
            if (commit && env->_cloud_coverage_paint == stroke._before &&
                ActiveCloudRegion(*env) == stroke._region_index && PaintableEnvironment(scene, entity))
                SaveCoveragePaint(*scene, entity, stroke.Encode());
        }

        void SceneView::ToggleCloudPaintTopView()
        {
            if (!Camera::sCurrent)
                return;
            auto &state = *_cloud_paint;
            FinishCloudPaint(false);
            auto &camera = *Camera::sCurrent;
            if (state._top_view)
            {
                camera.Type(state._return_projection);
                camera.Size(state._return_size);
                SetSceneCameraTransform(state._return_position, state._return_rotation);
                state._top_view = false;
            }
            else
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                const auto *env = PaintableEnvironment(scene, Selection::FirstEntity());
                if (!env)
                    return;
                const auto &region = env->_clouds.Region(ActiveCloudRegion(*env));
                if (!ValidCloudRegion(region))
                    return;
                state._return_position = camera.Position();
                state._return_rotation = camera.Rotation();
                state._return_projection = camera.Type();
                state._return_size = camera.Size();
                const f32 framing = std::max(region._half_extent_xz.x, region._half_extent_xz.y);
                camera.Type(Render::ECameraType::kPerspective);
                _camera_controller->SnapTo({region._center_xz.x, region._base + region._thickness + 1.5f * framing,
                                             region._center_xz.y - .015f * framing}, 89.0f, 0.0f);
                state._top_view = true;
            }
            camera.RecalculateMatrix(true);
            _is_scene_toolbar_state_dirty = true;
            UpdateSceneToolbarState();
        }

        void SceneView::BuildCloudPaintTools()
        {
            _cloud_paint = MakeScope<CloudPaintState>();
            _cloud_paint_button = _cloud_tool_ui->tabs->AddChild<UI::Button>("Coverage Paint");
            _cloud_paint_button->Name("SceneCloudCoveragePaint");
            _cloud_paint_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.f);
            StyleViewportButton(_cloud_paint_button);
            _cloud_paint_panel = _cloud_tool_ui->canvas->AddChild<UI::Border>();
            _cloud_paint_panel->Name("SceneCloudCoverageTools");
            _cloud_paint_panel->SetVisible(false);
            StyleViewportCard(_cloud_paint_panel,Colors::kTransparent,0.f);
            _cloud_paint_panel->SetPadding(UI::Padding(5.0f));
            _cloud_paint_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                _cloud_tool_ui->OpenPaint(*this);
                e._is_handled = true;
            };
            auto *content = _cloud_paint_panel->AddChild<UI::VerticalBox>();
            auto *author = AddDropdownRow(content, "Authoring", {"Coverage Brush", "Cloud Type Brush", "Place Stamp", "Move Stamp", "Scale / Rotate Stamp", "Delete Stamp", "Local Flow Brush"});
            author->SetSelectedIndex(0, false);
            author->_on_selected_changed += [this](i32 i)
            {
                if (i>=0 && i<=6) { FinishCloudPaint(false); _cloud_paint->_author_mode=i; }
            };
            AddFloatSliderRow(content, "Type (Slab / Tower)", 0.f, 1.f, .5f,
                [this](f32 v){_cloud_paint->_type_target=v;});
            AddFloatSliderRow(content, "Stamp Aspect", .25f, 2.f, 1.f,
                [this](f32 v){_cloud_paint->_stamp_aspect=v;});
            AddFloatSliderRow(content, "Stamp Rotation", 0.f, 360.f, 0.f,
                [this](f32 v){_cloud_paint->_stamp_rotation=v/360.f;});
            auto *erosion=AddFloatInputRow(content,"Edge Erosion (-1 Legacy)","-1",{});
            _cloud_paint->_erosion_input=erosion;
            erosion->_on_submit += [this,erosion](const String &value)
            {
                const auto parsed=StringUtils::ParseFloat(value);
                if(!parsed||!std::isfinite(*parsed))return;
                FinishCloudPaint(false);
                auto *scene=SceneMgr::Get().ActiveScene();
                const auto entity=Selection::FirstEntity();
                const auto *env=PaintableEnvironment(scene,entity);
                if(!env)return;
                auto doc=Coverage::DecodeDocument(env->_cloud_coverage_paint);
                doc._erosion_code=*parsed<0.f?0u:static_cast<u8>(1u+std::lround(std::clamp(*parsed,0.f,1.f)*254.f));
                SaveCoveragePaint(*scene,entity,Coverage::EncodeDocument(doc));
                erosion->SetContent(doc._erosion_code?std::format("{:.3f}",(doc._erosion_code-1)/254.f):"-1",false);
            };
            auto *speed=AddFloatInputRow(content,"Local Flow Max (m/s)","8",{});
            _cloud_paint->_flow_speed_input=speed;
            speed->_on_submit += [this,speed](const String &value)
            {
                const auto parsed=StringUtils::ParseFloat(value);
                if(!parsed||!std::isfinite(*parsed))return;
                FinishCloudPaint(false);
                auto *scene=SceneMgr::Get().ActiveScene();
                const auto entity=Selection::FirstEntity();
                const auto *env=PaintableEnvironment(scene,entity);
                if(!env)return;
                auto doc=Coverage::DecodeDocument(env->_cloud_coverage_paint);
                doc._flow_speed=static_cast<u8>(std::lround(std::clamp(*parsed,0.f,63.75f)*4.f));
                SaveCoveragePaint(*scene,entity,Coverage::EncodeDocument(doc));
                speed->SetContent(std::format("{:.2f}",doc._flow_speed*.25f),false);
            };
            auto *flow_mode=AddDropdownRow(content,"Flow Direction Mode",{"Fixed Angle","Along Stroke"});
            flow_mode->SetSelectedIndex(0,false);
            flow_mode->_on_selected_changed += [this](i32 i){_cloud_paint->_flow_along_stroke=i==1;};
            AddFloatSliderRow(content,"Flow Direction",0.f,360.f,0.f,[this](f32 v){_cloud_paint->_flow_direction=v/360.f;});
            AddFloatSliderRow(content,"Flow Amount",0.f,1.f,1.f,[this](f32 v){_cloud_paint->_flow_amount=v;});
            auto *brush = AddDropdownRow(content, "Operation", {"Add Clouds", "Cut Hole", "Restore Source", "Smooth Paint", "Break Up Paint"});
            brush->SetSelectedIndex(0, false);
            brush->_on_selected_changed += [this](i32 i)
            {
                if (i >= 0 && i <= 4)
                    _cloud_paint->_operation = static_cast<CoverageOperation>(i);
            };
            auto *tip = AddDropdownRow(content, "Tip", {"Soft Round", "Organic Cloud", "Cloud Band", "Broken Stamp", "Custom Alpha (R)"});
            tip->SetSelectedIndex(0, false);
            tip->_on_selected_changed += [this](i32 i)
            {
                if (i >= 0 && i <= 4)
                    _cloud_paint->_tip = static_cast<CoverageTip>(i);
            };
            auto *custom=AddObjectAssetDropdownRow(content,"Alpha Texture (R)",Render::Texture2D::StaticType());
            custom->_on_object_asset_selected += [this](const Guid &guid,const Ref<Object> &asset)
            {
                // The picker resolves the explicitly selected asset once. Retain
                // only the editor-owned CPU mask; never load or read a texture in a dab.
                const auto texture=std::dynamic_pointer_cast<Render::Texture2D>(asset);
                _cloud_paint->_custom=ReadCoverageAlpha(texture.get());
                _cloud_paint->_custom_rejected=!guid.IsEmpty() && !_cloud_paint->_custom;
            };
            auto *radius = AddFloatInputRow(content, "Radius (m)", "1600", {});
            radius->_on_submit += [this, radius](const String &input)
            {
                if (const auto v = StringUtils::ParseFloat(input); v && std::isfinite(*v))
                    _cloud_paint->_radius_m = std::clamp(*v, 16.0f, 100000.0f);
                radius->SetContent(std::format("{:.0f}", _cloud_paint->_radius_m), false);
            };
            AddFloatSliderRow(content, "Strength", 0.05f, 1.0f, .8f, [this](f32 v) { _cloud_paint->_strength = v; });
            AddFloatSliderRow(content, "Falloff", 0.0f, 1.0f, .4f, [this](f32 v) { _cloud_paint->_falloff = v; });
            auto *layer = AddDropdownRow(content, "Map Preview", {"Off (Live Clouds)", "Composite (No Wind)", "Raw Source", "Paint Overrides", "Type Overrides", "Flow Vectors"});
            layer->SetSelectedIndex(0, false);
            layer->_on_selected_changed += [this](i32 i)
            {
                if (i >= 0 && i <= 5)
                    _cloud_paint->_preview = static_cast<CloudPaintState::Preview>(i);
            };
            AddButtonRow(content, "View", "Top / Return")->OnMouseClick() += [this](UI::UIEvent &event)
            {
                ToggleCloudPaintTopView();
                event._is_handled = true;
            };
            _cloud_paint_hint = content->AddChild<UI::Text>("");
            _cloud_paint_hint->SetAutoWrap(true);
            StyleViewportToolControls(content);

            _cloud_paint_map = _view_canvas->AddChild<UI::Image>();
            _cloud_paint_map->SetWantsMouseEvents(false);
            _cloud_paint_map->SetInteractiveEnabled(false);
            _cloud_paint_map->SetVisible(false);
            _cloud_paint_map_label = _view_canvas->AddChild<UI::Text>("");
            _cloud_paint_map_label->SetWantsMouseEvents(false);
            _cloud_paint_map_label->SetVisible(false);
            StyleEditorText(_cloud_paint_map_label, true);
        }

        void SceneView::UpdateCloudPaintTools()
        {
            if (!_cloud_paint)
                return;
            auto &state = *_cloud_paint;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto *env = PaintableEnvironment(scene, Selection::FirstEntity());
            if (!env && _cloud_paint_panel->IsVisible())
            {
                if (state._top_view)
                    ToggleCloudPaintTopView();
                _cloud_paint_panel->SetVisible(false);
            }
            if (!env || !_cloud_paint_panel->IsVisible())
            {
                FinishCloudPaint(false);
                if (_cloud_paint_map->IsVisible())
                    _cloud_paint_map->SetVisible(false);
                if (_cloud_paint_map_label->IsVisible())
                    _cloud_paint_map_label->SetVisible(false);
                return;
            }

            const auto domain = CloudCoverageDomain(*env);
            const f32 cell = domain._extent / Coverage::kSize;
            const f32 radius = std::clamp(state._radius_m, cell, domain._extent * .5f);
            const char *tip_help="LMB paint; Esc cancels. Tilt down or use Top.";
            if (state._tip == CoverageTip::kBrokenStamp)
                tip_help="LMB stamps one cluster; Esc cancels.";
            else if (state._tip == CoverageTip::kCustomAlpha)
                tip_help=state._custom ? "Texture R supplies falloff. LMB paint; Esc cancels."
                    : state._custom_rejected ? "Unsupported alpha texture. Use readable linear R8/RGBA8."
                                             : "Select a linear R8/RGBA8 alpha texture.";
            if(state._settings_payload!=env->_cloud_coverage_paint)
            {
                state._settings_payload=env->_cloud_coverage_paint;
                const auto doc=Coverage::DecodeDocument(state._settings_payload);
                state._settings_flow=doc._flow;
                state._settings_speed=doc._flow_speed;
                state._settings_has_flow=Coverage::HasFlow(doc._flow);
                if(state._erosion_input)state._erosion_input->SetContent(doc._erosion_code?std::format("{:.3f}",(doc._erosion_code-1)/254.f):"-1",false);
                if(state._flow_speed_input)state._flow_speed_input->SetContent(std::format("{:.2f}",doc._flow_speed*.25f),false);
            }
            if(state._author_mode==6)
                tip_help="Draw signed local velocity. Add paints direction; Cut/Restore clears; Smooth averages. Speed 0 freezes.";
            else if(state._author_mode==2)tip_help="Place stamp: Add/Cut, drag center; Radius/Aspect/Rotation shape it.";
            else if(state._author_mode==3)tip_help="Pick stamp interior and drag. Esc cancels.";
            else if(state._author_mode==4)tip_help="Set Radius/Aspect/Rotation, then click a stamp.";
            else if(state._author_mode==5)tip_help="Click stamp to delete; Undo restores.";
            String help = std::format("Region {} | radius {:.0f} m | {:.0f} m/texel\n{}",
                ActiveCloudRegion(*env) + 1u, radius, cell, tip_help);
            if(state._settings_has_flow&&state._settings_speed)
                help+="\nNonrigid local flow: Tile and cached HO fall back; ordinary cloud lighting stays active.";
            if (_cloud_paint_hint->GetText() != help)
                _cloud_paint_hint->SetText(help);
            if (state._stroke)
            {
                if (!_source || UI::UIManager::Get()->_capture_target != _source || _is_camera_input_active ||
                    Input::IsKeyDownAccurate(EKey::kESCAPE))
                    FinishCloudPaint(false);
                else
                    MoveCloudPaint(ViewToRenderPosition(_mouse_pos));
            }
            if (state._preview == CloudPaintState::Preview::kClouds)
            {
                if (_cloud_paint_map->IsVisible())
                    _cloud_paint_map->SetVisible(false);
                if (_cloud_paint_map_label->IsVisible())
                    _cloud_paint_map_label->SetVisible(false);
                return;
            }
            const auto guid = env->_cloud_coverage_mode == 2u ? env->_cloud_coverage_texture : Guid::EmptyGuid();
            const auto handle = AssetSystem::Get().GetHandle<Render::Texture2D>(guid);
            const auto source = handle.ResolveMutableSnapshot();
            const u64 revision = handle.GetRevision();
            const auto *id = scene->FindEntityGuid(Selection::FirstEntity());
            const auto preview = id ? Render::ReadCloudCoveragePreview(*scene, *id) : nullptr;
            const auto &paint = preview ? *preview : env->_cloud_coverage_paint;
            const auto remap = Coverage::NormalizeSourceRemap(env->_clouds._coverage_remap_mode,
                env->_clouds._coverage_remap_min, env->_clouds._coverage_remap_max);
            if (state._map_pending && state._map_pending->IsReady())
            {
                state._map_visible = std::exchange(state._map_pending, {});
                _cloud_paint_map->SetTexture(state._map_visible.get());
            }
            const bool dirty = (!state._map_visible && !state._map_pending) || state._preview != state._map_mode || guid != state._map_source ||
                revision != state._map_revision || paint != state._map_paint || remap != state._map_remap;
            const auto now = std::chrono::steady_clock::now();
            if (dirty && now >= state._next_map)
            {
                state._map_pending = (state._preview == CloudPaintState::Preview::kOverrides || state._preview == CloudPaintState::Preview::kTypes || state._preview==CloudPaintState::Preview::kFlow)
                    ? MakeCoverageStrokeMap(paint,state._preview==CloudPaintState::Preview::kFlow?2:state._preview==CloudPaintState::Preview::kTypes?1:0)
                    : Render::BakeCloudCoverage(source.get(), state._preview == CloudPaintState::Preview::kComposite ? paint : String{},
                        state._preview == CloudPaintState::Preview::kComposite ? remap : Coverage::SourceRemap{});
                state._map_mode = state._preview;
                state._map_source = guid;
                state._map_revision = revision;
                state._map_paint = paint;
                state._map_remap = remap;
                state._next_map = now + std::chrono::milliseconds(125);
            }
            if (!_cloud_paint_map->IsVisible())
                _cloud_paint_map->SetVisible(true);
            if (!_cloud_paint_map_label->IsVisible())
                _cloud_paint_map_label->SetVisible(true);
            const char *caption = state._preview==CloudPaintState::Preview::kFlow ? "R/B: signed X/Z, G: speed" : state._preview == CloudPaintState::Preview::kTypes ? "Red: slab / cyan: tower" : state._preview == CloudPaintState::Preview::kOverrides ? "Cyan: add / red: cut" :
                state._preview == CloudPaintState::Preview::kComposite ? "Composite at zero wind" : "Raw source (read-only)";
            if (_cloud_paint_map_label->GetText() != caption)
                _cloud_paint_map_label->SetText(caption);
        }

        void SceneView::DrawCloudPaintGuides()
        {
            if (!_cloud_paint_panel || !_cloud_paint_panel->IsVisible() || !Camera::sCurrent)
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto *env = PaintableEnvironment(scene, Selection::FirstEntity());
            if (!env)
                return;
            const auto &region = env->_clouds.Region(ActiveCloudRegion(*env));
            if (!ValidCloudRegion(region))
                return;
            const auto domain = CloudCoverageDomain(*env);
            const auto &camera = *Camera::sCurrent;
            const auto color = g_editor_ui_theme._colors._accent;
            const f32 screen_h = static_cast<f32>(camera.OutputSize().y);
            const auto line = [&](Vector3f a, Vector3f b, const Color &c)
            {
                const f32 near_depth = std::max(.01f, camera.Near() * 1.01f);
                const f32 da = DotProduct(a - camera.Position(), camera.Forward());
                const f32 db = DotProduct(b - camera.Position(), camera.Forward());
                if (da < near_depth && db < near_depth)
                    return;
                if (da < near_depth)
                    a += (b - a) * ((near_depth - da) / (db - da));
                else if (db < near_depth)
                    b += (a - b) * ((near_depth - db) / (da - db));
                const auto pa = camera.WorldToScreen(a), pb = camera.WorldToScreen(b);
                if (std::isfinite(pa.x) && std::isfinite(pa.y) && std::isfinite(pb.x) && std::isfinite(pb.y))
                    Render::Gizmo::DrawLine(Vector2f(pa.x, screen_h - pa.y), Vector2f(pb.x, screen_h - pb.y), c);
            };
            const auto p = [&](f32 x, f32 z) { return Vector3f(x, region._base, z); };
            const f32 x = domain._origin.x, z = domain._origin.y, size = domain._extent;
            const std::array<Vector3f, 4> rect = {p(x,z), p(x+size,z), p(x+size,z+size), p(x,z+size)};
            for (int i = 0; i < 4; ++i)
                line(rect[i], rect[(i + 1) % 4], Color(.85f, .85f, .85f, .55f));
            const auto ring = [&](f32 cx, f32 cz, f32 rx, f32 rz, const Color &c)
            {
                auto last = p(cx + rx, cz);
                for (int i = 1; i <= 48; ++i)
                {
                    const f32 a = Math::kTwoPi * i / 48.0f;
                    const auto next = p(cx + rx * std::cos(a), cz + rz * std::sin(a));
                    line(last, next, c);
                    last = next;
                }
            };
            ring(region._center_xz.x, region._center_xz.y, region._half_extent_xz.x, region._half_extent_xz.y, color);
            if(_cloud_paint->_author_mode==6)
            {
                const auto &state=*_cloud_paint;
                const auto &grid=state._stroke?state._stroke->_doc._flow:state._settings_flow;
                const float cell=size/Coverage::kSize;
                for(int j=2;j<Coverage::kSize;j+=4)for(int i=2;i<Coverage::kSize;i+=4)
                {
                    const auto f=grid[j*Coverage::kSize+i];
                    const float vx=Coverage::DecodeVelocity(f._x),vz=Coverage::DecodeVelocity(f._z);
                    const float wx=x+(i+.5f)*cell,wz=z+(j+.5f)*cell;
                    if(std::hypot(vx,vz)<.03f||!CoverageInsideRegion(region,wx,wz))continue;
                    const auto a=p(wx,wz),b=p(wx+3.f*cell*vx,wz+3.f*cell*vz);
                    const auto tint=Color(.25f,.9f,1.f,.8f);
                    line(a,b,tint);
                    line(b,p(b.x-cell*(.8f*vx+.4f*vz),b.z-cell*(.8f*vz-.4f*vx)),tint);
                    line(b,p(b.x-cell*(.8f*vx-.4f*vz),b.z-cell*(.8f*vz+.4f*vx)),tint);
                }
            }
            if (_cloud_paint->_author_mode>=2 && _cloud_paint->_author_mode<=5)
            {
                const auto doc=_cloud_paint->_stroke ? _cloud_paint->_stroke->_doc :
                    Coverage::DecodeDocument(env->_cloud_coverage_paint);
                for (size_t j=0;j<doc._objects.size();++j)
                {
                    const auto &o=doc._objects[j];
                    const float a=o._rotation*Math::kTwoPi, c=std::cos(a), sn=std::sin(a);
                    const auto pos=[&](float t)
                    {
                        const float u=o._rx*std::cos(t), v=o._rz*std::sin(t);
                        return p(x+size*(o._u+u*c-v*sn),z+size*(o._v+u*sn+v*c));
                    };
                    const bool selected=_cloud_paint->_stroke && _cloud_paint->_stroke->_object_index==int(j);
                    const auto tint=selected ? Colors::kYellow : o._coverage<.5f ? Color(1.f,.35f,.15f,1.f) : color;
                    auto last=pos(0.f);
                    for (int i=1;i<=48;++i)
                    {
                        auto next=pos(Math::kTwoPi*i/48.f);
                        line(last,next,tint);
                        last=next;
                    }
                    line(p(x+size*o._u,z+size*o._v),pos(0.f),tint);
                }
                return;
            }
            Vector3f hit;
            if (_mouse_pos.x >= 0 && _mouse_pos.y >= 0 && _mouse_pos.x < _view_size.x && _mouse_pos.y < _view_size.y &&
                CoveragePlaneHit(camera, ViewToRenderPosition(_mouse_pos), region._base, hit))
            {
                const auto uv = domain.Uv(hit);
                const bool valid = uv.x >= 0 && uv.x <= 1 && uv.y >= 0 && uv.y <= 1 && CoverageInsideRegion(region, hit.x, hit.z);
                const auto &state=*_cloud_paint;
                const auto *stroke=state._stroke ? &*state._stroke : nullptr;
                const auto tip=stroke ? stroke->_tip : state._tip;
                const auto op=stroke ? stroke->_operation : state._operation;
                const auto *custom=stroke ? stroke->_custom.get() : state._custom.get();
                const float falloff=stroke ? stroke->_falloff : state._falloff;
                const float radius=stroke ? stroke->_radius_m :
                    std::clamp(state._radius_m,size/Coverage::kSize,size*.5f);
                const Vector2f axis=stroke ? stroke->_axis : Vector2f{1.0f,0.0f};
                const bool stamped=stroke && tip==CoverageTip::kBrokenStamp && stroke->_stamped;
                const auto tint=(!valid || stamped) ? Colors::kGray :
                    op==CoverageOperation::kCut ? Color(1.0f,.3f,.12f,1.0f) : Colors::kYellow;
                // Trace the same grayscale tip used for the current stroke.
                // Clip the guide against the same map and region as rasterization.
                constexpr int grid=24;
                std::array<float,(grid+1)*(grid+1)> a{};
                const auto world=[&](float x,float y)
                {
                    const float u=(2.0f*x/grid-1.0f)*radius, v=(2.0f*y/grid-1.0f)*radius;
                    return p(hit.x+u*axis.x-v*axis.y,hit.z+u*axis.y+v*axis.x);
                };
                for (int y=0;y<=grid;++y)
                for (int x=0;x<=grid;++x)
                {
                    const auto q=world(float(x),float(y));
                    const auto t=domain.Uv(q);
                    if (valid && (t.x<0 || t.x>1 || t.y<0 || t.y>1 || !CoverageInsideRegion(region,q.x,q.z)))
                        continue;
                    a[y*(grid+1)+x]=CoverageTipAlpha(tip,2.0f*x/grid-1.0f,2.0f*y/grid-1.0f,falloff,custom);
                }
                constexpr float iso=.15f;
                constexpr std::array<int,4> dx{0,1,1,0},dy{0,0,1,1};
                for (int y=0;y<grid;++y)
                for (int x=0;x<grid;++x)
                {
                    std::array<Vector3f,4> crossing{};
                    int count=0;
                    for (int i=0;i<4;++i)
                    {
                        const int j=(i+1)%4;
                        const float v0=a[(y+dy[i])*(grid+1)+x+dx[i]];
                        const float v1=a[(y+dy[j])*(grid+1)+x+dx[j]];
                        if ((v0>=iso)==(v1>=iso))
                            continue;
                        const float t=(iso-v0)/(v1-v0);
                        crossing[count++]=world(x+std::lerp(float(dx[i]),float(dx[j]),t),
                                                y+std::lerp(float(dy[i]),float(dy[j]),t));
                    }
                    for (int i=1;i<count;i+=2)
                        line(crossing[i-1],crossing[i],tint);
                }
            }
        }

        SceneView::~SceneView()
        {
            if (_cloud_tool_ui)
            {
                _cloud_tool_ui->Finish(*this,false);
                if (_cloud_tool_ui->history_subscription)
                    EditorCommandManager::Get().BeforeHistoryChange().Unsubscribe(_cloud_tool_ui->history_subscription);
            }
            FinishCloudPaint(false);
            FinishCloudBounds(false);
        }

        bool SceneView::BeginCloudBounds(Vector2f mouse_pos)
        {
            _cloud_bounds_consumed = false;
            if (!_cloud_region_panel || !_cloud_region_panel->IsVisible() || !Camera::sCurrent || IsSceneCamera2D() || _is_camera_input_active)
                return false;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            const auto *env = SelectedCloudEnvironment(scene, entity);
            if (!env)
                return false;
            const u32 index = ActiveCloudRegion(*env);
            const auto &region = env->_clouds.Region(index);
            const auto *guid = scene->FindEntityGuid(entity);
            if (!guid || guid->IsEmpty() || !ValidCloudRegion(region))
                return false;
            auto &camera = *Camera::sCurrent;
            const auto points = CloudBoundsPoints(region);
            int handle = -1;
            f32 best = 144.0f;
            for (int i = 0; i < static_cast<int>(points.size()); ++i)
            {
                if (DotProduct(points[i] - camera.Position(), camera.Forward()) <= camera.Near())
                    continue;
                const auto delta = camera.WorldToScreen(points[i]) - mouse_pos;
                const f32 d = delta.x * delta.x + delta.y * delta.y;
                if (d < best)
                {
                    best = d;
                    handle = i;
                }
            }
            if (handle < 0)
                return false;
            const auto anchor = points[handle], right = CloudProfileRight(camera);
            Vector3f hit;
            const bool vertical = handle >= kCloudBoundsBottom;
            if (!(vertical ? CloudProfilePlaneHit(camera, mouse_pos, anchor, right, hit)
                           : CloudBoundsPlanarHit(camera, mouse_pos, anchor.y, hit)))
                return false;
            _cloud_bounds_drag = MakeScope<CloudBoundsDrag>();
            auto &drag = *_cloud_bounds_drag;
            drag._scene = scene->LifetimeReference();
            drag._guid = *guid;
            drag._region = index;
            drag._handle = handle;
            drag._original = drag._draft = region;
            drag._anchor = anchor;
            drag._plane_hit = hit;
            drag._right = right;
            _cloud_bounds_consumed = true;
            return true;
        }

        void SceneView::MoveCloudBounds(Vector2f mouse_pos)
        {
            if (!_cloud_bounds_drag)
                return;
            const auto &drag = *_cloud_bounds_drag;
            const auto lifetime = drag._scene.lock();
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            auto *env = SelectedCloudEnvironment(scene, entity);
            if (!lifetime || lifetime->_scene != scene || !env || scene->FindEntity(drag._guid) != entity ||
                ActiveCloudRegion(*env) != drag._region || !Camera::sCurrent || IsSceneCamera2D() ||
                !SameCloudRegion(env->_clouds.Region(drag._region), drag._draft))
            {
                FinishCloudBounds(false);
                return;
            }
            auto &camera = *Camera::sCurrent;
            const bool vertical = drag._handle >= kCloudBoundsBottom;
            Vector3f hit;
            if (!(vertical ? CloudProfilePlaneHit(camera, mouse_pos, drag._anchor, drag._right, hit)
                           : CloudBoundsPlanarHit(camera, mouse_pos, drag._anchor.y, hit)))
                return;
            const auto delta = hit - drag._plane_hit;
            auto next = drag._original;
            if (drag._handle == kCloudBoundsCenter)
            {
                next._center_xz.x = std::clamp(next._center_xz.x + delta.x, -100000.0f, 100000.0f);
                next._center_xz.y = std::clamp(next._center_xz.y + delta.z, -100000.0f, 100000.0f);
            }
            else if (drag._handle == kCloudBoundsTop)
            {
                next._thickness = std::clamp(next._thickness + delta.y, 100.0f, 8000.0f);
            }
            else if (drag._handle == kCloudBoundsBottom)
            {
                const f32 top = next._base + next._thickness;
                const f32 low = std::max(100.0f, top - 8000.0f), high = std::min(12000.0f, top - 100.0f);
                if (low > high)
                    return;
                next._base = std::clamp(next._base + delta.y, low, high);
                next._thickness = top - next._base;
            }
            else
            {
                // Move one face, holding the opposite face fixed.
                const bool x_axis = drag._handle <= 2;
                const f32 sign = drag._handle % 2 ? -1.0f : 1.0f;
                auto &center = x_axis ? next._center_xz.x : next._center_xz.y;
                auto &extent = x_axis ? next._half_extent_xz.x : next._half_extent_xz.y;
                const f32 opposite = center - sign * extent;
                const f32 f = x_axis ? delta.x : delta.z;
                const f32 lower = std::max(200.0f, sign * (-sign * 100000.0f - opposite));
                const f32 upper = std::min(25000.0f, sign * (sign * 100000.0f - opposite));
                if (lower > upper)
                    return;
                extent = std::clamp(extent + 0.5f * sign * f, lower, upper);
                center = opposite + sign * extent;
            }
            env->_clouds.Region(drag._region) = next;
            _cloud_bounds_drag->_draft = next;
        }

        void SceneView::FinishCloudBounds(bool commit)
        {
            auto drag = std::move(_cloud_bounds_drag);
            if (!drag)
                return;
            const auto s = drag->_scene.lock();
            auto *scene = s ? s->_scene : nullptr;
            if (!scene)
                return;
            const auto entity = scene->FindEntity(drag->_guid);
            auto *env = scene->IsValidEntity(entity) && !scene->IsEntityPendingDelete(entity)
                ? scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(entity) : nullptr;
            if (!env)
                return;
            auto &region = env->_clouds.Region(drag->_region);
            if (!SameCloudRegion(region, drag->_draft))
                return;
            region = drag->_original;
            if (commit && SelectedCloudEnvironment(scene, entity) && ActiveCloudRegion(*env) == drag->_region)
                SaveCloudRegion(*scene, entity, drag->_region, drag->_draft);
        }


        bool SceneView::BeginCloudHandle(Vector2f mouse_pos)
        {
            _cloud_press_consumed = false;
            if (IsSceneCamera2D() || !Camera::sCurrent || _is_camera_input_active)
                return false;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            auto *env = SelectedCloudEnvironment(scene, entity);
            if (!env)
                return false;
            const u32 region_index = ActiveCloudRegion(*env);
            const auto &region = env->_clouds.Region(region_index);
            if (!ValidCloudRegion(region))
                return false;

            auto &camera = *Camera::sCurrent;
            const auto grid = CloudCurveGesture::EditingGrid(env->_cloud_structure_curves, region_index);
            const int selected = std::clamp(env->_cloud_structure_column, 0, kCloudColumnCount - 1);
            const Vector3f right = CloudProfileRight(camera);
            const f32 density_span = CloudDensitySpan(region);
            int column = -1;
            int point = -1;
            Vector3f pos;
            f32 best = 100.0f;
            f32 best_depth = 0.0f;
            for (int i = 0; i < kCloudColumnCount; ++i)
            {
                const auto points = CloudProfilePoints(region, i, grid[i], right * density_span);
                for (int j = 0; j < 4; ++j)
                {
                    if ((j == 1 || j == 2) && i != selected)
                        continue;
                    const f32 depth = DotProduct(points[j] - camera.Position(), camera.Forward());
                    if (depth <= camera.Near())
                        continue;
                    const auto delta = camera.WorldToScreen(points[j]) - mouse_pos;
                    const f32 d = delta.x * delta.x + delta.y * delta.y;
                    if (d < best || (column >= 0 && d == best && depth < best_depth))
                    {
                        best = d;
                        best_depth = depth;
                        column = i;
                        point = j;
                        pos = points[j];
                    }
                }
            }
            if (column < 0)
                return false;
            if ((point == 1 || point == 2) &&
                !CloudProfilePlaneHit(camera, mouse_pos, pos, right, _cloud_press_plane_hit))
                return false;
            if (!_cloud_gesture)
                _cloud_gesture = MakeScope<CloudCurveGesture>();
            if (!_cloud_gesture->Begin(*scene, entity, region_index))
                return false;
            env->_cloud_structure_selected_region = region_index;
            env->_cloud_structure_column = column;
            _cloud_press_region = region_index;
            _cloud_press_scene = scene->ID();
            _cloud_press_entity = entity;
            _cloud_press_pos = pos;
            _cloud_press_right = right;
            _cloud_press_column = column;
            _cloud_press_point = point;
            _cloud_press_thickness = region._thickness;
            _cloud_press_density_span = density_span;
            const auto &c = grid[column];
            _cloud_press_height = point == 0 ? c.base : point == 3 ? c.top : point == 1 ? c.h1 : c.h2;
            _cloud_press_density = point == 1 ? c.d1 : c.d2;
            _cloud_press_axis = TransformGizmo::ProjectTranslationAxis(camera, mouse_pos, pos, Vector3f::kUp);
            _cloud_press_consumed = true;
            return true;
        }

        void SceneView::MoveCloudHandle(Vector2f mouse_pos)
        {
            if (!_cloud_gesture || !_cloud_gesture->Active())
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            const auto *env = SelectedCloudEnvironment(scene, entity);
            if (!scene || scene->ID() != _cloud_press_scene || entity != _cloud_press_entity ||
                !env || ActiveCloudRegion(*env) != _cloud_press_region ||
                !ValidCloudRegion(env->_clouds.Region(_cloud_press_region)) || !Camera::sCurrent || IsSceneCamera2D())
            {
                _cloud_gesture->Finish(false);
                return;
            }
            auto &c = _cloud_gesture->Draft()[_cloud_press_column];
            const f32 height = CloudCurves::Normal(_cloud_press_height);
            if (_cloud_press_point == 0 || _cloud_press_point == 3)
            {
                const f32 delta = TransformGizmo::ProjectTranslationAxis(*Camera::sCurrent, mouse_pos, _cloud_press_pos, Vector3f::kUp)
                                  - _cloud_press_axis;
                if (!std::isfinite(delta))
                    return;
                const auto y = CloudCurves::Quantize(height + delta / _cloud_press_thickness);
                if (_cloud_press_point == 3)
                    c.top = std::max<int>(y, c.base + CloudCurves::kMinimumSpan);
                else
                    c.base = std::min<int>(y, c.top - CloudCurves::kMinimumSpan);
            }
            else
            {
                Vector3f hit;
                if (!CloudProfilePlaneHit(*Camera::sCurrent, mouse_pos, _cloud_press_pos, _cloud_press_right, hit))
                    return;
                const Vector3f delta = hit - _cloud_press_plane_hit;
                const f32 span = _cloud_press_thickness * CloudCurves::Normal(c.top - c.base);
                const auto h = CloudCurves::Quantize(height + delta.y / span);
                const auto d = CloudCurves::Quantize(CloudCurves::Normal(_cloud_press_density) +
                    DotProduct(delta, _cloud_press_right) / _cloud_press_density_span);
                if (_cloud_press_point == 1)
                {
                    c.h1 = std::min(h, c.h2);
                    c.d1 = d;
                }
                else
                {
                    c.h2 = std::max(h, c.h1);
                    c.d2 = d;
                }
            }
            _cloud_gesture->Preview();
        }

        void SceneView::DrawCloudHandles()
        {
            if (IsSceneCamera2D() || !Camera::sCurrent || !_cloud_region_panel || !_cloud_region_panel->IsVisible())
                return;
            const auto *env = SelectedCloudEnvironment(SceneMgr::Get().ActiveScene(), Selection::FirstEntity());
            if (!env)
                return;
            const u32 region_index = ActiveCloudRegion(*env);
            const auto &region = env->_clouds.Region(region_index);
            const auto &camera = *Camera::sCurrent;
            const auto color = g_editor_ui_theme._colors._accent;
            // Weather volumes can be kilometers beyond the SceneView's geometry far plane.
            // Project their world-space lattice into the existing overlay Gizmo pass.
            const f32 screen_height = static_cast<f32>(camera.OutputSize().y);
            const f32 near_depth = std::max(camera.Near() * 1.01f, .01f);
            const auto depth = [&](const Vector3f &p) { return DotProduct(p - camera.Position(), camera.Forward()); };
            const auto project = [&](const Vector3f &p)
            {
                const auto xy = camera.WorldToScreen(p);
                return Vector2f(xy.x, screen_height - xy.y);
            };
            const auto line = [&](Vector3f a, Vector3f b, const Color &c)
            {
                Vector2f pa, pb;
                f32 da, db;
                if (ProjectCloudOverlaySegment(camera, a, b, pa, pb, da, db))
                    Render::Gizmo::DrawLine(Vector2f(pa.x, screen_height - pa.y), Vector2f(pb.x, screen_height - pb.y), c);
            };
            if (!_cloud_paint_panel || !_cloud_paint_panel->IsVisible())
            {
                const Color inactive(color.x, color.y, color.z, .35f);
                const u32 count = std::min(env->_clouds._region_count, ECS::EnvironmentCloudSettings::kMaxRegions);
                for (u32 i = 0; i < count; ++i)
                {
                    const auto &candidate = env->_clouds.Region(i);
                    if (i != region_index && ValidCloudRegion(candidate))
                        VisitCloudRegionEdges(candidate, [&](Vector3f a, Vector3f b) { line(a, b, inactive); });
                }
            }
            if (!ValidCloudRegion(region))
                return;
            VisitCloudRegionEdges(region, [&](Vector3f a, Vector3f b) { line(a, b, color); });
            auto grid = CloudCurveGesture::EditingGrid(env->_cloud_structure_curves, region_index);
            if (_cloud_gesture && _cloud_gesture->Active() && _cloud_press_region == region_index)
                grid = _cloud_gesture->Draft();
            const int selected = std::clamp(env->_cloud_structure_column, 0, kCloudColumnCount - 1);
            const auto mark = [&](const Vector3f &position, const Color &c, f32 scale)
            {
                if (depth(position) < near_depth)
                    return;
                const auto p = project(position);
                const f32 r = 5.0f * scale;
                if (std::isfinite(p.x) && std::isfinite(p.y))
                {
                    Render::Gizmo::DrawRect(p - Vector2f(r, r), p + Vector2f(r, r), c);
                    if (scale > 1.0f)
                    {
                        Render::Gizmo::DrawLine(p - Vector2f(r, 0), p + Vector2f(r, 0), c);
                        Render::Gizmo::DrawLine(p - Vector2f(0, r), p + Vector2f(0, r), c);
                    }
                }
            };
            if (!_cloud_region_lattice_mode)
            {
                const auto points = CloudBoundsPoints(region);
                for (int i = 0; i < static_cast<int>(points.size()); ++i)
                {
                    if (i != kCloudBoundsCenter)
                        line(points[kCloudBoundsCenter], points[i], color);
                    mark(points[i], i >= kCloudBoundsBottom ? Colors::kYellow : color, 1.5f);
                }
                return;
            }
            const Color lower(.18f, .79f, .98f, .55f), upper(.95f, .96f, 1.0f, .55f);
            const auto draw_surface = [&](bool top, const Color &grid_color)
            {
                const auto point = [&](int i)
                {
                    return CloudHandlePosition(region, i, CloudCurves::Normal(top ? grid[i].top : grid[i].base));
                };
                for (int i = 0; i < kCloudColumnCount; ++i)
                {
                    const auto p = point(i);
                    if (i % CloudCurves::kGrid + 1 < CloudCurves::kGrid)
                        line(p, point(i + 1), grid_color);
                    if (i + CloudCurves::kGrid < kCloudColumnCount)
                        line(p, point(i + CloudCurves::kGrid), grid_color);
                    mark(p, i == selected ? Colors::kYellow : grid_color, i == selected ? 1.25f : .65f);
                }
            };
            draw_surface(false, lower);
            draw_surface(true, upper);

            const Vector3f right = (_cloud_gesture && _cloud_gesture->Active()) ? _cloud_press_right : CloudProfileRight(camera);
            const auto points = CloudProfilePoints(region, selected, grid[selected], right * CloudDensitySpan(region));
            line(points[0], points[3], Colors::kYellow);
            for (int i = 0; i < 3; ++i)
                line(points[i], points[i + 1], color);
            auto last = points[0];
            for (int i = 1; i <= 16; ++i)
            {
                const f32 t = f32(i) / 16.0f;
                const auto lerp = [t](const Vector3f &a, const Vector3f &b) { return a + (b - a) * t; };
                const auto q0 = lerp(points[0], points[1]), q1 = lerp(points[1], points[2]), q2 = lerp(points[2], points[3]);
                const auto next = lerp(lerp(q0, q1), lerp(q1, q2));
                line(last, next, Colors::kYellow);
                last = next;
            }
            mark(points[1], Colors::kYellow, 1.1f);
            mark(points[2], Colors::kYellow, 1.1f);
        }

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
                    if (_cloud_paint_panel && _cloud_paint_panel->IsVisible())
                    {
                        _mouse_pos = local_pos;
                        BeginCloudPaint(render_pos);
                        _cloud_paint_consumed = true;
                        e._is_handled = true;
                        return;
                    }
                    const bool region_mode = _cloud_region_panel && _cloud_region_panel->IsVisible();
                    if (region_mode && (_cloud_region_lattice_mode ? BeginCloudHandle(render_pos) : BeginCloudBounds(render_pos)))
                    {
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
                    if (_cloud_paint_consumed)
                    {
                        const auto rect = e._current_target->GetArrangeRect();
                        MoveCloudPaint(ViewToRenderPosition(e._mouse_position - rect.xy));
                        FinishCloudPaint(true);
                        _cloud_paint_consumed = false;
                        e._is_handled = true;
                        return;
                    }
                    if (_cloud_bounds_consumed)
                    {
                        const auto rect = e._current_target->GetArrangeRect();
                        MoveCloudBounds(ViewToRenderPosition(e._mouse_position - rect.xy));
                        FinishCloudBounds(true);
                        _cloud_bounds_consumed = false;
                        e._is_handled = true;
                        return;
                    }
                    if (_cloud_press_consumed)
                    {
                        const auto rect = e._current_target->GetArrangeRect();
                        MoveCloudHandle(ViewToRenderPosition(e._mouse_position - rect.xy));
                        if (_cloud_gesture)
                            _cloud_gesture->Finish(true);
                        _cloud_press_consumed = false;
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
                        if (_cloud_region_panel && _cloud_region_panel->IsVisible() && !IsSceneCamera2D() &&
                            !_is_camera_input_active && Camera::sCurrent && (!_cloud_paint_panel || !_cloud_paint_panel->IsVisible()))
                        {
                            auto *env = SelectedCloudEnvironment(SceneMgr::Get().ActiveScene(), Selection::FirstEntity());
                            if (env && PickCloudRegion(*env, *Camera::sCurrent, render_pos))
                            {
                                e._is_handled = true;
                                return;
                            }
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
                if (e._key_code == EKey::kESCAPE && !text_input_active && IsSceneViewportFocused() &&
                    ((_cloud_region_panel && _cloud_region_panel->IsVisible()) || (_cloud_paint_panel && _cloud_paint_panel->IsVisible())))
                {
                    CloseCloudRegionTools();
                    e._is_handled = true;
                    return;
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
                RefreshViewportGlassTheme(_scene_toolbar_bg);
                RefreshViewportGlassTheme(_camera_toolbar_bg);
                RefreshViewportGlassTheme(_camera_settings_panel);
                StyleViewportToolControls(_scene_toolbar);
                StyleViewportToolControls(_camera_settings_panel);
                ApplySceneToolbarButtonStyle(_btn_camera_settings, _camera_settings_panel != nullptr && _camera_settings_panel->IsVisible());
                if (_cloud_tool_ui)
                {
                    RefreshViewportGlassTheme(_cloud_tool_ui->frame);
                    StyleViewportToolControls(_cloud_tool_ui->canvas);
                    StyleViewportButton(_cloud_tool_ui->box,!_cloud_region_lattice_mode);
                    StyleViewportButton(_cloud_tool_ui->lattice,_cloud_region_lattice_mode);
                    _cloud_tool_ui->last_mode = -1;
                    _cloud_tool_ui->StyleMode(*this);
                }
                ApplySunVisibilityDebugStyle(_sun_visibility_debug_frame, _sun_visibility_debug_label);
                _is_scene_toolbar_state_dirty = true;
            }
            UpdateTerrainBrush(dt);
            UpdateFoliageBrush(dt);
            if (Application::Get()._is_playing_mode)
            {
                if (_cloud_tool_ui && _cloud_tool_ui->frame->IsVisible())
                {
                    CloseCloudRegionTools();
                    _cloud_tool_ui->frame->SetVisible(false);
                }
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
                UpdateSceneToolbarBackdrop();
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
            UpdateCloudRegionTools();
            if (_cloud_bounds_drag)
            {
                if (Input::IsKeyDownAccurate(EKey::kESCAPE) ||
                    UI::UIManager::Get()->_capture_target != _source || _is_camera_input_active ||
                    !_cloud_region_panel || !_cloud_region_panel->IsVisible())
                    FinishCloudBounds(false);
                else
                    MoveCloudBounds(ViewToRenderPosition(_mouse_pos));
            }
            if (_cloud_gesture && _cloud_gesture->Active())
            {
                if (Input::IsKeyDownAccurate(EKey::kESCAPE) ||
                    UI::UIManager::Get()->_capture_target != _source || _is_camera_input_active)
                    _cloud_gesture->Finish(false);
                else
                    MoveCloudHandle(ViewToRenderPosition(_mouse_pos));
            }
            UpdateCloudPaintTools();
            if (_cloud_tool_ui) _cloud_tool_ui->Refresh(*this);
            if (_cloud_paint_panel && _cloud_paint_panel->IsVisible())
                DrawCloudPaintGuides();
            else
            {
                _transform_gizmo->Update(dt, ViewToRenderPosition(_mouse_pos),Camera::sCurrent);
                DrawCloudHandles();
                if (const auto *scene = SceneMgr::Get().ActiveScene())
                {
                    const auto entity = Selection::FirstEntity();
                    const auto &registry = scene->GetRegister();
                    const auto *cloud = registry.GetComponent<ECS::LocalVolumetricCloudComponent>(entity);
                    const auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
                    if (cloud && transform && !cloud->_density_texture.IsEmpty())
                    {
                        const auto density = AssetSystem::Get().GetHandle<Render::Texture3D>(cloud->_density_texture).Resolve();
                        const auto *metadata = density ? density->GetVolumeMetadata() : nullptr;
                        std::array<Vector4f, 3> rows;
                        std::array<Vector3f, 8> corners;
                        if (metadata && BuildVolumeTexturePlacement(*metadata, transform->GetWorldMatrix(), rows, &corners))
                        {
                            for (u32 i = 0u; i != 8u; ++i)
                                for (u32 bit = 1u; bit != 8u; bit <<= 1u)
                                    if (!(i & bit))
                                        Render::Gizmo::DrawLine(corners[i], corners[i | bit], Color(0.38f, 0.85f, 1.0f, 1.0f));
                        }
                    }
                }
                _transform_gizmo->Draw();
            }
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
            if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false);
            FinishCloudPaint(false);
            FinishCloudBounds(false);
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
            StyleViewportCard(_scene_toolbar_bg);
            _scene_toolbar_bg->GetSlotAs<UI::CanvasSlot>().Position({kSceneToolbarLeft, kSceneToolbarTop});

            auto *toolbar_tint = AddViewportGlassTint(_scene_toolbar_bg);
            _scene_toolbar = toolbar_tint->AddChild<UI::HorizontalBox>();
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
            StyleViewportButton(_dropdown_2d_orientation);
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

            auto *snap_separator = _scene_toolbar->AddChild<UI::Border>();
            snap_separator->Name("SceneViewportDivider");
            StyleViewportCard(snap_separator,ViewportBorder(),0.f);
            snap_separator->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed,UI::ESizePolicy::kFill)
                .Size({1.f,24.f}).Margin(UI::Padding(1.f,3.f,7.f,3.f));
            _btn_snap = _scene_toolbar->AddChild<EditorIconButton>(EEditorIcon::Grid, "Snap",13.f);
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

            BuildSceneCameraSettings();
            BuildCloudRegionTools();
            BuildCloudPaintTools();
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

        void SceneView::BuildCloudRegionTools()
        {
            _cloud_tool_ui = MakeScope<CloudToolUi>();
            auto &tool = *_cloud_tool_ui;
            tool.Build(_view_canvas,"Cloud Region","Click inside a region to select. Drag Box or Lattice handles. Delete removes the region; Ctrl+Z restores it. Coverage Paint uses the same active region.");
            tool.header->Name("SceneCloudRegionTools");
            tool.header->SetTooltip("Open or close Cloud Region tools");
            tool.header->OnMouseClick() += [this](UI::UIEvent &e)
            {
                if (_cloud_region_panel->IsVisible() || _cloud_paint_panel->IsVisible()) CloseCloudRegionTools();
                else if (!IsSceneCamera2D()) _cloud_tool_ui->OpenRegion(*this);
                else _cloud_tool_ui->OpenPaint(*this);
                e._is_handled = true;
            };
            tool.exit->OnMouseClick() += [this](UI::UIEvent &e) { CloseCloudRegionTools(); e._is_handled = true; };
            _cloud_region_button = tool.tabs->AddChild<UI::Button>("Region 1");
            _cloud_region_button->Name("SceneCloudRegionTab");
            _cloud_region_button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.f);
            _cloud_region_button->OnMouseClick() += [this](UI::UIEvent &e)
            {
                _cloud_tool_ui->OpenRegion(*this);
                e._is_handled = true;
            };
            StyleViewportButton(_cloud_region_button);

            _cloud_region_panel = tool.canvas->AddChild<UI::Border>();
            _cloud_region_panel->Name("SceneCloudRegionProperties");
            StyleViewportCard(_cloud_region_panel,Colors::kTransparent,0.f);
            _cloud_region_panel->SetPadding(UI::Padding(2.f));
            _cloud_region_panel->SetVisible(false);
            auto *content = _cloud_region_panel->AddChild<UI::VerticalBox>();
            content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            const char *labels[] = {"Coverage", "Cloud Type", "Density"};
            auto make_row = [content,&tool,row_index=0u](const char *text) mutable
            {
                auto *row = content->AddChild<UI::HorizontalBox>();
                row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFixed).Size({0.f,30.f});
                auto *label = row->AddChild<UI::Text>(text);
                tool.labels[row_index++] = label;
                label->FontSize(12.f);
                label->GetStyleOverride().SetContentColor(ViewportMuted());
                label->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed,UI::ESizePolicy::kFill).Size({91.f,30.f});
                return row;
            };
            for (u32 i = 0; i < std::size(_cloud_region_inputs); ++i)
            {
                auto *row = make_row(labels[i]);
                auto *slider = row->AddChild<UI::Slider>(0.f,1.f,0.f);
                slider->Name("SceneCloudRegionSlider" + std::to_string(i));
                slider->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill).FillRate(1.f);
                StyleViewportSlider(slider);
                if (i == 2) slider->SetTooltip("Density uses a quadratic slider for finer control near zero. The numeric value is exact.");
                auto *input = row->AddChild<UI::InputBlock>("0.000");
                input->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed,UI::ESizePolicy::kFill).Size({55.f,30.f});
                input->Name("SceneCloudRegionValue" + std::to_string(i));
                StyleViewportInput(input);
                input->_on_submit += [this, i](String value) { SubmitCloudRegionAppearance(i, value); };
                _cloud_region_inputs[i] = input;
                tool.sliders[i] = slider;
                slider->_on_value_change += [this,i](f32 value) { _cloud_tool_ui->Change(*this,i,value); };
                slider->OnMouseUp() += [this,i](UI::UIEvent &e)
                {
                    if (e._key_code == EKey::kLBUTTON && _cloud_tool_ui->drag && _cloud_tool_ui->drag->field == i) _cloud_tool_ui->Finish(*this,true);
                };
            }
            auto *separator = content->AddChild<UI::Border>();
            separator->Name("SceneViewportDivider");
            StyleViewportCard(separator,ViewportBorder(),0.f);
            separator->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFixed).Size({0.f,1.f}).Margin(UI::Padding(0.f,5.f,0.f,5.f));
            auto *controls = make_row("Controls");
            auto *seg = controls->AddChild<UI::Border>();
            seg->Name("SceneViewportTrack");
            StyleViewportCard(seg,ViewportTrack(),5.f);
            seg->SetPadding(UI::Padding(2.f));
            seg->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill).FillRate(1.f);
            auto *mode_row = seg->AddChild<UI::HorizontalBox>();
            mode_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill);
            tool.box = mode_row->AddChild<UI::Button>("Box");
            tool.lattice = mode_row->AddChild<UI::Button>("Lattice");
            for (auto *button : {tool.box,tool.lattice}) button->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill,UI::ESizePolicy::kFill).FillRate(1.f);
            auto set_mode = [this](bool lattice,UI::UIEvent &event)
            {
                _cloud_tool_ui->Finish(*this,false);
                FinishCloudBounds(false);
                if (_cloud_gesture) _cloud_gesture->Finish(false);
                _cloud_region_lattice_mode = lattice;
                StyleViewportButton(_cloud_tool_ui->box,!lattice);
                StyleViewportButton(_cloud_tool_ui->lattice,lattice);
                event._is_handled = true;
            };
            tool.box->OnMouseClick() += [set_mode](UI::UIEvent &e) { set_mode(false,e); };
            tool.lattice->OnMouseClick() += [set_mode](UI::UIEvent &e) { set_mode(true,e); };
            StyleViewportButton(tool.box,!_cloud_region_lattice_mode);
            StyleViewportButton(tool.lattice,_cloud_region_lattice_mode);
            tool.frame->OnKeyDown() += [this](UI::UIEvent &e)
            {
                const auto *input = dynamic_cast<const UI::InputBlock *>(UI::UIManager::Get()->GetFocusedElement());
                if (e._key_code == EKey::kESCAPE && !(input && input->IsEditing()))
                { CloseCloudRegionTools(); e._is_handled = true; }
            };
            tool.history_subscription = EditorCommandManager::Get().BeforeHistoryChange().Subscribe(
                [this]() { if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false); });
        }

        bool SceneView::TryDeleteSelectedCloudRegion()
        {
            if (_cloud_paint_panel && _cloud_paint_panel->IsVisible())
                return true; // paint mode never deletes the Environment entity
            if (!_cloud_region_panel || !_cloud_region_panel->IsVisible())
                return false;
            // Never fall through to deleting the Environment entity while the tool is active.
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            auto *env = SelectedCloudEnvironment(scene, entity);
            if (!env || IsSceneCamera2D() || _cloud_region_panel_scene != scene->ID() ||
                _cloud_region_panel_entity != entity)
                return true;
            if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false);
            FinishCloudPaint(false);
            FinishCloudBounds(false);
            if (_cloud_gesture)
                _cloud_gesture->Finish(false);
            _cloud_bounds_consumed = false;
            _cloud_press_consumed = false;
            if (RemoveCloudRegion(*scene, entity, ActiveCloudRegion(*env)))
            {
                // Refresh even if the replacement occupies the same index.
                _cloud_region_panel_index = ECS::EnvironmentCloudSettings::kMaxRegions;
                UpdateCloudRegionTools();
            }
            return true;
        }

        void SceneView::CloseCloudRegionTools()
        {
            if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false);
            FinishCloudPaint(false);
            FinishCloudBounds(false);
            if (_cloud_gesture) _cloud_gesture->Finish(false);
            if (_cloud_paint && _cloud_paint->_top_view) ToggleCloudPaintTopView();
            if (_cloud_region_panel) _cloud_region_panel->SetVisible(false);
            if (_cloud_paint_panel) _cloud_paint_panel->SetVisible(false);
            if (_cloud_tool_ui) _cloud_tool_ui->StyleMode(*this);
        }

        void SceneView::UpdateCloudRegionTools()
        {
            if (!_cloud_region_button || !_cloud_region_panel)
                return;
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            const auto *env = SelectedCloudEnvironment(scene, entity);
            const bool available = env && !IsSceneCamera2D();
            if (!available)
            {
                _cloud_region_panel_scene = kInvalidObjectId;
                if (_cloud_region_panel->IsVisible())
                    CloseCloudRegionTools();
                return;
            }
            if (_cloud_region_panel->IsVisible() && _cloud_region_panel_scene != kInvalidObjectId &&
                (_cloud_region_panel_scene != scene->ID() || _cloud_region_panel_entity != entity))
                CloseCloudRegionTools();
            const u32 index = ActiveCloudRegion(*env);
            const String label = std::format("Region {}", index + 1u);
            if (_cloud_region_button->GetText() != label)
                _cloud_region_button->SetText(label);
            const bool changed = _cloud_region_panel_scene != scene->ID() || _cloud_region_panel_entity != entity ||
                                 _cloud_region_panel_index != index;
            if (changed)
            {
                if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false);
                _cloud_region_panel_scene = kInvalidObjectId;
                for (auto *input : _cloud_region_inputs)
                    UI::UIManager::Get()->ClearFocus(input);
                _cloud_region_panel_scene = scene->ID();
                _cloud_region_panel_entity = entity;
                _cloud_region_panel_index = index;
            }
            const auto &region = env->_clouds.Region(index);
            for (u32 i = 0; i < std::size(_cloud_region_inputs); ++i)
            {
                const f32 value = region.*kCloudAppearance[i];
                if (auto *input = _cloud_region_inputs[i]; changed || (!input->IsEditing() && !input->IsDragAdjusting()))
                    input->SetContent(std::format("{:.3f}", value), false);
                if (auto *slider = _cloud_tool_ui->sliders[i]; slider && !slider->IsPressed())
                    slider->SetValue(CloudToolUi::SliderValue(i,value),false);
            }
        }

        void SceneView::SubmitCloudRegionAppearance(u32 field, const String &text)
        {
            auto *scene = SceneMgr::Get().ActiveScene();
            const auto entity = Selection::FirstEntity();
            const auto *env = SelectedCloudEnvironment(scene, entity);
            if (!env || !_cloud_region_panel->IsVisible() || scene->ID() != _cloud_region_panel_scene ||
                entity != _cloud_region_panel_entity || ActiveCloudRegion(*env) != _cloud_region_panel_index ||
                field >= kCloudAppearance.size())
                return;
            const auto value = StringUtils::ParseFloat(text);
            if (!value || !std::isfinite(*value))
                return;
            if (_cloud_tool_ui) _cloud_tool_ui->Finish(*this,false);
            FinishCloudBounds(false);
            if (_cloud_gesture) _cloud_gesture->Finish(false);
            auto next = env->_clouds.Region(_cloud_region_panel_index);
            next.*kCloudAppearance[field] = std::clamp(*value, 0.0f, 1.0f);
            SaveCloudRegion(*scene, entity, _cloud_region_panel_index, next);
        }

        void SceneView::BuildSceneCameraSettings()
        {
            _camera_toolbar_bg = _view_canvas->AddChild<UI::Border>();
            _camera_toolbar_bg->Name("SceneCameraToolbar");
            StyleViewportCard(_camera_toolbar_bg);
            auto *toolbar_tint = AddViewportGlassTint(_camera_toolbar_bg);
            auto *toolbar = toolbar_tint->AddChild<UI::HorizontalBox>();
            toolbar->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            toolbar->SetPadding(UI::Padding(6.f, 3.f, 6.f, 3.f));
            _btn_camera_settings = toolbar->AddChild<EditorIconButton>(EEditorIcon::Camera, "Camera", 13.f);
            _btn_camera_settings->Name("SceneCameraSettings");
            _btn_camera_settings->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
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
            _camera_settings_panel->Name("SceneCameraSettingsPanel");
            StyleViewportCard(_camera_settings_panel);
            auto *glass_tint = AddViewportGlassTint(_camera_settings_panel);
            auto *settings_scroll = glass_tint->AddChild<UI::ScrollView>();
            settings_scroll->GetSlotAs<UI::LinearSlot>()
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill);
            StyleViewportScroll(settings_scroll);
            auto *content = settings_scroll->AddChild<UI::VerticalBox>();
            content->SetPadding(UI::Padding(10.0f, 8.0f, 10.0f, 8.0f));
            content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto *title = content->AddChild<UI::Text>("Scene Camera");
            title->Name("SceneCameraSettingsTitle");
            title->FontSize(13.0f);
            title->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 24.0f});
            auto add_vector_row = [content](const String &label, UI::InputBlock **inputs)
            {
                auto *row = content->AddChild<UI::HorizontalBox>();
                row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFixed).Size({0.0f, 28.0f});
                auto *field_label = row->AddChild<UI::Text>(label);
                field_label->FontSize(12.f);
                field_label->SetTooltip(label);
                field_label->GetSlotAs<UI::LinearSlot>()
                        .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFill).Size({66.0f, 0.0f});
                for (u32 axis = 0; axis < 3; ++axis)
                {
                    auto *input = row->AddChild<UI::InputBlock>("0.00");
                    input->GetSlotAs<UI::LinearSlot>()
                            .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kFill).FillRate(1.0f).Margin(UI::Padding(2.f, 2.f, 2.f, 2.f));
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
                auto *field_label = row->AddChild<UI::Text>(label);
                field_label->FontSize(12.f);
                field_label->SetTooltip(label);
                field_label->GetSlotAs<UI::LinearSlot>()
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
                        camera->VerticalFov(std::clamp(parsed.value(), 1.0f, 179.0f));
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
            _camera_exposure_compensation_input = add_float_row("Exposure Comp. (EV)", "0.00",
                    &_camera_exposure_compensation_row);
            _camera_focus_distance_input = add_float_row(
                    "Focus Distance (m)", "10.00", &_camera_focus_distance_row);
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

            StyleViewportToolControls(content);
            title->GetStyleOverride().SetContentColor(ViewportText());
            title->InvalidateStyle();
            for (auto *status : {_camera_ev100_status, _camera_exposure_multiplier_status, _camera_mip_bias_status})
            {
                status->FontSize(11.f);
                status->SetAutoWrap(true);
                status->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            }
            _camera_focus_distance_input->SetTooltip("Focus distance in metres, used by depth of field");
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
            StyleViewportToolControls(_camera_sr_row);
            StyleViewportToolControls(_camera_sr_status);
            StyleViewportToolControls(_camera_sr_reason);
            _camera_sr_status->FontSize(11.f);
            _camera_sr_status->SetAutoWrap(true);
            _camera_sr_reason->FontSize(11.f);
            _camera_sr_reason->SetAutoWrap(true);
        }

        void SceneView::UpdateSceneCameraSettings()
        {
            Camera *camera = Camera::sCurrent;
            if (camera == nullptr)
                return;

            UpdateSceneCameraTransformSettings();
            if (_camera_fov_input != nullptr)
                _camera_fov_input->SetContent(std::format("{:.2f}", camera->VerticalFov()), false);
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
                _camera_vertical_fov_status->SetText(std::format("Vertical FOV: {:.2f} deg", camera->VerticalFov()));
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
            if (_cloud_tool_ui && _cloud_paint_panel)
            {
                auto &tool = *_cloud_tool_ui;
                const f32 x = kSceneToolbarLeft + _view_inset;
                const f32 y = kSceneToolbarTop + _view_inset + kSceneToolbarHeight + 9.0f;
                const f32 width = std::min(316.f,std::max(178.f,_view_size.x - kSceneToolbarLeft * 2.f));
                const bool region = _cloud_region_panel->IsVisible(), paint = _cloud_paint_panel->IsVisible();
                const f32 height = region ? 221.f : paint ? 381.f : 36.f;
                tool.Layout(x,y,width,height);
                for (auto *label : tool.labels)
                    if (label) label->GetSlotAs<UI::LinearSlot>().Size({std::clamp(width*.29f,52.f,91.f),30.f});
                for (auto *input : _cloud_region_inputs)
                    if (input) input->GetSlotAs<UI::LinearSlot>().Size({width<260.f?44.f:55.f,30.f});
                _cloud_region_panel->GetSlotAs<UI::CanvasSlot>().Position({12.f,81.f}).Size({width-24.f,138.f});
                _cloud_paint_panel->GetSlotAs<UI::CanvasSlot>().Position({10.f,81.f}).Size({width-20.f,294.f});
                const f32 side = std::clamp(_view_size.y * .30f, 64.0f, 215.0f);
                const f32 right = std::max(x, _view_size.x + _view_inset - side - 10.0f);
                const f32 bottom = std::max(y + 36.f, _view_size.y + _view_inset - side - 38.0f);
                _cloud_paint_map->GetSlotAs<UI::CanvasSlot>().Position({right,bottom}).Size({side,side});
                _cloud_paint_map_label->GetSlotAs<UI::CanvasSlot>().Position({right,bottom + side}).Size({side,24.0f});
            }
            if (_scene_toolbar_bg == nullptr)
                return;
            if (_scene_status != nullptr)
                _scene_status->GetSlotAs<UI::CanvasSlot>().Position({12.0f + _view_inset,
                    std::max(0.0f, _view_size.y - 34.0f) + _view_inset})
                    .Size({std::min(252.0f, std::max(1.0f, _view_size.x - 24.0f)), 22.0f});

            const f32 toolbar_width = kSceneToolbarButtonWidth * 2.f + kSceneToolbarDropdownWidth +
                                      kSceneToolbarSmallButtonWidth + kSceneToolbarButtonGap * 3.f + 21.f;
            _scene_toolbar_bg->GetSlotAs<UI::CanvasSlot>()
                    .Position({kSceneToolbarLeft + _view_inset, kSceneToolbarTop + _view_inset})
                    .Size({toolbar_width, kSceneToolbarHeight});
            const f32 right_margin = std::min(kSceneToolbarLeft, _view_size.x * .05f);
            if (_camera_toolbar_bg != nullptr)
            {
                const f32 width = std::min(kCameraSettingsButtonWidth, std::max(1.f, _view_size.x - 2.f * right_margin));
                const f32 button_x = std::max(0.0f, _view_size.x - width - right_margin);
                _camera_toolbar_bg->GetSlotAs<UI::CanvasSlot>()
                    .Position({button_x + _view_inset, kSceneToolbarTop + _view_inset})
                    .Size({width, kSceneToolbarHeight});
            }
            if (_camera_settings_panel != nullptr)
            {
                const f32 width = std::min(kCameraSettingsPanelWidth, std::max(1.f, _view_size.x - 2.f * right_margin));
                const f32 panel_x = std::max(0.0f, _view_size.x - width - right_margin);
                const f32 panel_y = kSceneToolbarTop + kSceneToolbarHeight + kSceneViewportToolGap;
                const f32 height = std::min(kCameraSettingsPanelHeight, std::max(1.f, _view_size.y - panel_y - kSceneToolbarLeft));
                _camera_settings_panel->GetSlotAs<UI::CanvasSlot>()
                    .Position({panel_x + _view_inset, panel_y + _view_inset})
                    .Size({width, height});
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
            // Sample the actual view texture (including play-mode preview), not the UI backbuffer.
            // RenderView retains the source; if it is missing, the card falls back to a solid fill.
            auto *main_target = _source_texture.get();
            if (_scene_toolbar_bg == nullptr || _source == nullptr)
                return;
            const Vector4f source_rect = _source->GetArrangeRect();
            UpdateViewportGlass(_scene_toolbar_bg,main_target,source_rect,true);
            if (_cloud_tool_ui)
                UpdateViewportGlass(_cloud_tool_ui->frame,main_target,source_rect,!_cloud_tool_ui->exit->IsVisible());
            UpdateViewportGlass(_camera_toolbar_bg,main_target,source_rect,true);
            UpdateViewportGlass(_camera_settings_panel,main_target,source_rect,false);
            // Make every camera dropdown use the same viewport source. Clearing a
            // missing source also prevents a stale pointer after render target replacement.
            for (auto *dropdown : {_dropdown_2d_orientation, _camera_aa_dropdown,
                                   _camera_lens_projection_dropdown, _camera_exposure_mode_dropdown,
                                   _camera_upsampling_dropdown, _camera_sr_quality_dropdown})
                if (dropdown) dropdown->SetPopupBackdrop(main_target, source_rect);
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
            Camera::sCurrent->VerticalFov(_camera_controller->_camera_vertical_fov_degrees);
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
