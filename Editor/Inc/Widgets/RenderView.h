#ifndef __RENDER_VIEW__
#define __RENDER_VIEW__
#include "Dock/DockWindow.h"
#include "Common/CameraControllers.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Scene/EntityTypes.h"
#include "Widgets/GameViewPreviewLayout.h"
#include "generated/RenderView.gen.h"

namespace Ailu
{
    class PropertyInfo;
    class TerrainAsset;
    struct TerrainSample;
    namespace Render
    {
        enum class ECameraType;
        class Mesh;
        class Material;
        class Camera;
        class Texture;
        class RenderTexture;
    }// namespace Render
    namespace UI
    {
        class Border;
        class Button;
        class Canvas;
        class CheckBox;
        class Dropdown;
        class HorizontalBox;
        class InputBlock;
        class Image;
        class Text;
        class VerticalBox;
        class SplitView;
        class ScrollView;
    }
    namespace SceneManagement
    {
        class Scene;
    }
    namespace Editor
    {
        ACLASS()
        class RenderView : public DockWindow
        {
            GENERATED_BODY()
        public:
            RenderView();
            void Update(f32 dt) override;
            void SetSource(Render::Texture *tex);
        protected:
            virtual void LayoutSource(Vector2f content_size);
            UI::Canvas *_view_canvas = nullptr;
            UI::Image *_source = nullptr;
            Ref<Render::Texture> _source_texture;
            bool _use_view_inset = false;
            f32 _view_inset = 0.0f;
            Vector2f _last_synced_size = Vector2f::kZero;
        };

        class TransformGizmo;
        class CloudCurveGesture;
        class TerrainAssetEditor;
        enum class ESceneView2DOrientation
        {
            kXY,
            kNegX,
            kNegY,
            kNegZ
        };

        ACLASS()
        class SceneView : public RenderView
        {
            GENERATED_BODY()
        public:
            SceneView();
            ~SceneView() override;
            void Update(f32 dt) final;
            void TickBackground(f32 dt) override;
            void SetTerrainEditor(const Ref<TerrainAssetEditor> &editor);
            bool IsTerrainEditorBound(const TerrainAssetEditor *editor) const;
            bool TryGetTerrainHoverSample(TerrainSample &sample) const;
            bool TryDeleteSelectedCloudRegion();
        private:
            bool TerrainBrushHit(Vector2f local_position, Vector2f &terrain_position, Vector3f &world_position) const;
            bool BeginCloudHandle(Vector2f mouse_pos);
            void MoveCloudHandle(Vector2f mouse_pos);
            void DrawCloudHandles();
            void BuildCloudRegionTools();
            void CloseCloudRegionTools();
            void UpdateCloudRegionTools();
            void BuildCloudPaintTools();
            void UpdateCloudPaintTools();
            void DrawCloudPaintGuides();
            void ToggleCloudPaintTopView();
            void FinishCloudPaint(bool commit);
            bool BeginCloudPaint(Vector2f mouse);
            void MoveCloudPaint(Vector2f mouse);
            struct CloudPaintState;
            Scope<CloudPaintState> _cloud_paint;
            UI::Button *_cloud_paint_button = nullptr;
            UI::Border *_cloud_paint_panel = nullptr;
            UI::Text *_cloud_paint_hint = nullptr;
            UI::Image *_cloud_paint_map = nullptr;
            UI::Text *_cloud_paint_map_label = nullptr;
            bool _cloud_paint_consumed = false;
            void SubmitCloudRegionAppearance(u32 field, const String &text);
            bool BeginCloudBounds(Vector2f mouse_pos);
            void MoveCloudBounds(Vector2f mouse_pos);
            void FinishCloudBounds(bool commit);
            struct CloudBoundsDrag;
            Scope<CloudBoundsDrag> _cloud_bounds_drag;
            UI::Button *_cloud_region_button = nullptr;
            UI::Border *_cloud_region_panel = nullptr;
            bool _cloud_region_lattice_mode = false;
            UI::InputBlock *_cloud_region_inputs[3] = {};
            ObjectId _cloud_region_panel_scene = kInvalidObjectId;
            ECS::Entity _cloud_region_panel_entity = ECS::kInvalidEntity;
            u32 _cloud_region_panel_index = 0u;
            bool _cloud_bounds_consumed = false;
            Scope<CloudCurveGesture> _cloud_gesture;
            ObjectId _cloud_press_scene = kInvalidObjectId;
            ECS::Entity _cloud_press_entity = ECS::kInvalidEntity;
            Vector3f _cloud_press_pos;
            Vector3f _cloud_press_right;
            Vector3f _cloud_press_plane_hit;
            f32 _cloud_press_axis = 0.0f;
            f32 _cloud_press_thickness = 1.0f;
            f32 _cloud_press_density_span = 1.0f;
            u32 _cloud_press_region = 0u;
            int _cloud_press_column = 0;
            int _cloud_press_point = 0;
            u8 _cloud_press_height = 0;
            u8 _cloud_press_density = 0;
            bool _cloud_press_consumed = false;
            void RequestTerrainBrushSample();
            void UpdateTerrainBrush(f32 dt);
            bool TerrainPressIsCurrent() const;
            void CancelTerrainPress();
            void CompleteTerrainPress();
            bool FoliageBrushHit(Vector2f local_position, Vector3f &world_position, Vector3f &world_normal) const;
            bool FoliagePressIsCurrent() const;
            void CancelFoliageStroke();
            void CompleteFoliageStroke();
            void UpdateFoliageBrush(f32 dt);
            bool _foliage_pointer_down = false;
            bool _foliage_stroke_started = false;
            bool _foliage_has_last_sample = false;
            Vector3f _foliage_last_sample_world = Vector3f::kZero;
            f32 _foliage_sample_timer = 0.0f;
            ObjectId _foliage_press_scene = kInvalidObjectId;
            ECS::Entity _foliage_press_entity = ECS::kInvalidEntity;
            Guid _foliage_press_guid = Guid::EmptyGuid();
            Weak<TerrainAssetEditor> _terrain_editor;
            bool _terrain_pointer_down = false;
            bool _terrain_has_last_sample = false;
            Vector2f _terrain_last_sample_position = Vector2f::kZero;
            ObjectId _terrain_press_scene = kInvalidObjectId;
            u64 _terrain_press_entity = 0u;
            Ref<const TerrainAsset> _terrain_press_snapshot;
            Guid _terrain_press_guid = Guid::EmptyGuid();
            u64 _terrain_press_revision = 0u;
            u64 _terrain_press_edit_revision = 0u;
            bool _terrain_stroke_started = false;
            struct PendingPlaceActorSpawn
            {
                String _id;
                Vector3f _position;
                SceneManagement::Scene *_scene = nullptr;
            };
            void UpdateCameraOutputSize(f32 dt, Render::Camera *camera = nullptr);
            void ProcessPendingPlaceActorSpawns();
            void BuildSceneToolbar();
            void BuildSceneCameraSettings();
            void SetSuperResolutionControls(bool enabled, bool fsr_selected);
            void UpdateSceneCameraSettings();
            void UpdateSuperResolutionStatus();
            void UpdateSceneToolbarLayout();
            void UpdateSceneToolbarBackdrop();
            void UpdateSceneToolbarState();
            void UpdateSunVisibilityDebug();
            bool IsSceneViewportFocused() const;
            void UpdateDragPreview();
            void UpdateCameraPreview();
            void SetSceneCamera2DOrthographic();
            void SetSceneCamera2DOrthographic(ESceneView2DOrientation orientation);
            void SetSceneCameraPerspective();
            void SetSceneCameraTransform(const Vector3f &position, const Quaternion &rotation);
            void UpdateSceneCameraTransformSettings();
            bool IsSceneCamera2D() const;
            Vector2f ViewToRenderPosition(const Vector2f &view_pos) const;
            void ProcessCameraInput(f32 dt);
        private:
            FirstPersonCameraController *_camera_controller;
            CanvasCameraController _canvas_camera_controller;
            Scope<TransformGizmo> _transform_gizmo;
            UI::Border *_scene_toolbar_bg = nullptr;
            UI::HorizontalBox *_scene_toolbar = nullptr;
            UI::Border *_scene_status = nullptr;
            UI::Text *_scene_status_text = nullptr;
            UI::Button *_btn_2d = nullptr;
            UI::Dropdown *_dropdown_2d_orientation = nullptr;
            UI::Button *_btn_perspective = nullptr;
            UI::Button *_btn_snap = nullptr;
            struct CloudToolUi;
            Scope<CloudToolUi> _cloud_tool_ui;
            UI::Border *_camera_toolbar_bg = nullptr;
            UI::Button *_btn_camera_settings = nullptr;
            UI::Border *_camera_settings_panel = nullptr;
            UI::InputBlock *_camera_position_inputs[3] = {};
            UI::InputBlock *_camera_rotation_inputs[3] = {};
            UI::HorizontalBox *_camera_fov_row = nullptr;
            UI::HorizontalBox *_camera_size_row = nullptr;
            UI::Dropdown *_camera_lens_projection_dropdown = nullptr;
            UI::HorizontalBox *_camera_sensor_width_row = nullptr;
            UI::HorizontalBox *_camera_sensor_height_row = nullptr;
            UI::HorizontalBox *_camera_focal_length_row = nullptr;
            UI::Dropdown *_camera_exposure_mode_dropdown = nullptr;
            UI::HorizontalBox *_camera_aperture_row = nullptr;
            UI::HorizontalBox *_camera_shutter_row = nullptr;
            UI::HorizontalBox *_camera_iso_row = nullptr;
            UI::HorizontalBox *_camera_exposure_compensation_row = nullptr;
            UI::HorizontalBox *_camera_focus_distance_row = nullptr;
            UI::InputBlock *_camera_fov_input = nullptr;
            UI::Text *_camera_vertical_fov_status = nullptr;
            UI::InputBlock *_camera_sensor_width_input = nullptr;
            UI::InputBlock *_camera_sensor_height_input = nullptr;
            UI::InputBlock *_camera_focal_length_input = nullptr;
            UI::InputBlock *_camera_aperture_input = nullptr;
            UI::InputBlock *_camera_shutter_input = nullptr;
            UI::InputBlock *_camera_iso_input = nullptr;
            UI::InputBlock *_camera_exposure_compensation_input = nullptr;
            UI::InputBlock *_camera_focus_distance_input = nullptr;
            UI::Text *_camera_ev100_status = nullptr;
            UI::Text *_camera_exposure_multiplier_status = nullptr;
            UI::InputBlock *_camera_near_input = nullptr;
            UI::InputBlock *_camera_far_input = nullptr;
            UI::InputBlock *_camera_size_input = nullptr;
            UI::Dropdown *_camera_aa_dropdown = nullptr;
            UI::InputBlock *_camera_render_scale_input = nullptr;
            UI::InputBlock *_camera_mip_bias_input = nullptr;
            UI::CheckBox *_camera_auto_mip_bias_checkbox = nullptr;
            UI::Text *_camera_mip_bias_status = nullptr;
            UI::HorizontalBox *_camera_upsampling_row = nullptr;
            UI::Dropdown *_camera_upsampling_dropdown = nullptr;
            UI::HorizontalBox *_camera_sr_row = nullptr;
            UI::Dropdown *_camera_sr_quality_dropdown = nullptr;
            UI::Text *_camera_sr_status = nullptr;
            UI::Text *_camera_sr_reason = nullptr;
            bool _camera_sr_is_fsr = false;
            UI::CheckBox *_camera_postprocess_checkbox = nullptr;
            UI::Border *_camera_preview_frame = nullptr;
            UI::Image *_camera_preview = nullptr;
            UI::Border *_sun_visibility_debug_frame = nullptr;
            UI::Text *_sun_visibility_debug_label = nullptr;
            UI::Image *_sun_visibility_debug_image = nullptr;
            Render::ECameraType _stored_camera_type;
            Vector3f _stored_camera_position = Vector3f::kZero;
            Quaternion _stored_camera_rotation = Quaternion::Identity();
            f32 _stored_camera_size = 10.0f;
            ESceneView2DOrientation _scene_2d_orientation = ESceneView2DOrientation::kXY;
            bool _has_stored_perspective_camera = false;
            bool _is_scene_toolbar_ortho_cached = false;
            bool _is_scene_toolbar_snap_cached = false;
            bool _is_scene_toolbar_state_dirty = true;
            u64 _scene_toolbar_theme_revision = 0u;

            Vector2f _mouse_pos;
            Vector<PendingPlaceActorSpawn> _pending_place_actor_spawns;
            Vector2f _view_size = Vector2f::kZero;
            Vector2UInt _pending_output_size = Vector2UInt::kZero;
            Vector2UInt _committed_output_size = Vector2UInt::kZero;
            f32 _resize_stable_time = 0.0f;
            bool _is_camera_input_active = false;
            Vector2f _camera_input_last_mouse_pos = Vector2f::kZero;
            bool _has_camera_input_last_mouse_pos = false;
            Vector3f _drag_preview_pos = Vector3f::kZero;
            Ref<Render::Mesh> _drag_preview_mesh = nullptr;
            Ref<Render::Material> _drag_preview_material = nullptr;
            Ref<Render::RenderTexture> _camera_preview_texture = nullptr;
            Ref<Render::RenderTexture> _play_mode_scene_texture = nullptr;
        };

        ACLASS()
        class GameView : public RenderView
        {
            GENERATED_BODY()
        public:
            GameView();
            ~GameView() override;
            void Update(f32 dt) final;
            void TickBackground(f32 dt) override;
        private:
            void LayoutSource(Vector2f content_size) override;
            void BuildToolbar();
            void UpdatePreviewLayout();
            void UpdateCameraOutputSize(Render::Camera &camera, f32 dt);
            void UpdateGameUIHost(bool active);
            void UpdateStatus(Render::Camera *camera);
            void CommitCustomResolution();
            void SyncToolbarControls();
            void SavePreviewSettings();
            void LoadPreviewSettings();
            GameViewPreviewSettings _preview_settings;
            GameViewPreviewLayout _preview_layout;
            Vector2f _content_size = Vector2f::kZero;
            Vector2UInt _requested_output_size = Vector2UInt::kZero;
            Vector2UInt _committed_output_size = Vector2UInt::kZero;
            Vector2UInt _displayed_output_size = Vector2UInt::kZero;
            u64 _camera_identity = 0u;
            UI::Canvas *_preview_canvas = nullptr;
            UI::Dropdown *_zoom_dropdown = nullptr;
            bool _is_panning = false;
            Vector2f _pan_last_mouse = Vector2f::kZero;
            bool _host_active = false;
            bool _resolution_error = false;
            bool _force_output_commit = true;
            f32 _resize_stable_time = 0.0f;
            UI::ScrollView *_toolbar_scroll = nullptr;
            UI::HorizontalBox *_toolbar = nullptr;
            UI::Dropdown *_resolution_dropdown = nullptr;
            UI::InputBlock *_custom_width = nullptr;
            UI::InputBlock *_custom_height = nullptr;
            UI::Text *_status_text = nullptr;
            UI::Text *_no_main_camera_text = nullptr;
        };

    }
}
#endif// !__RENDER_VIEW__
