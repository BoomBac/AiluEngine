#pragma once

#include "Editors/AssetEditor.h"
#include "Terrain/TerrainEditSession.h"
#include "Terrain/TerrainStrokeSampler.h"
#include <optional>
#include "generated/TerrainAssetEditor.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Button;
        class Text;
        class InputBlock;
        class Dropdown;
        class CheckBox;
        class VerticalBox;
        class ObjectAssetDropdown;
        class Slider;
    }
    namespace Editor
    {
        class EditorText;

        ACLASS()
        class TerrainAssetEditor final : public AssetEditor
        {
            GENERATED_BODY()
        public:
            TerrainAssetEditor();
            ~TerrainAssetEditor() override;
            void Update(f32 dt) override;
            void RequestClose() override;
            void TickBackground(f32 dt) override;
            bool BrushEnabled() const { return _brush_enabled; }
            f32 BrushRadius() const { return _brush_settings._radius; }
            bool TryGetWorkingTerrain(const Guid &guid, u64 base_revision, const TerrainData *&data) const;
            bool BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Vector2f local_position);
            void ContinueStroke(Vector2f local_position, f32 dt, bool reverse);
            void BreakStrokePath();
            void FinishStroke(Vector2f local_position, bool reverse);
            void CancelStroke();
            bool IsStrokeActive() const { return _stroke_active; }
            bool IsEditModeActive() const { return !_target_entity_guid.IsEmpty(); }
            bool EnterEditMode(SceneManagement::Scene &scene, ECS::Entity entity);
            void ExitEditMode();
            void DeactivateEditModeFromView();
            ECS::Entity ResolveEditTarget(const SceneManagement::Scene &scene) const;
            bool IsEditTarget(const SceneManagement::Scene &scene, ECS::Entity entity) const;
            const TerrainBrushSettings &BrushSettings() const { return _brush_settings; }
        void AdjustBrushSize(bool increase);
        void AdjustBrushStrength(bool increase);
        void BeginTemporarySmooth();
        void EndTemporarySmooth();
        bool PickHeightFromCursor();
        bool PickLayerFromCursor();

        protected:
            bool OnOpen() override;
            void OnClose() override;
            void OnUpdate(f32 dt) override;
            void OnAssetReloaded() override;
            void OnAssetSaved() override;

        private:
            enum class EPanelMode : u32 { kSculpt, kPaint, kGenerate, kSettings };
            bool SaveTerrain();
            void BuildControls();
            void SetPanelMode(EPanelMode mode);
            void RefreshPanelMode();
            void UpdateTargetHeader();
            void RefreshStatus();
            void RefreshLayers();
            void RefreshHistory();
            void ApplyParameters();
            void PreviewHistory();
            void CommitPreview();
            void ResetBase(TerrainData data, Guid select_layer = Guid::EmptyGuid());
            void AddLayer();
            void ImportRaw();
            TerrainOperation MakeOperation(Vector2f position, bool brush) const;
            bool ApplyBrushSamples(std::span<const TerrainStrokeSample> samples);
            void CompleteStrokePreview(bool promote);
            void Report(String message);
            void CommitSession(const String &success_message, bool stroke = false);
            bool IsEditingAllowed() const;
            void CheckSessionBoundary();
            void CommitLayerConfiguration(TerrainLayer configuration);
            void ApplyPendingLayerConfiguration();

            TerrainEditSession _terrain_session;
            TerrainOperation _operation;
        TerrainRecipe _history_recipe;
            TerrainBrushSettings _brush_settings;
            TerrainBrushSettings _active_brush_settings;
            TerrainStrokeSampler _stroke_sampler;
            UI::VerticalBox *_body = nullptr;
            UI::VerticalBox *_brush_panel = nullptr;
            UI::VerticalBox *_paint_panel = nullptr;
            UI::VerticalBox *_generate_panel = nullptr;
            UI::VerticalBox *_settings_panel = nullptr;
            UI::Button *_mode_tabs[4] = {};
            UI::Button *_edit_mode_button = nullptr;
            UI::InputBlock *_center_inputs[2] = {};
            UI::Text *_status = nullptr;
            UI::Text *_target_info = nullptr;
            UI::Text *_weights = nullptr;
            UI::Text *_history_info = nullptr;
            EditorText *_paint_hint = nullptr;
            UI::Dropdown *_layers = nullptr;
            UI::ObjectAssetDropdown *_layer_textures[3] = {};
            UI::InputBlock *_layer_name_input = nullptr;
            UI::InputBlock *_layer_config_inputs[3] = {};
            UI::Dropdown *_history = nullptr;
            UI::Dropdown *_brush_tool = nullptr;
            UI::Dropdown *_paint_layer_dropdown = nullptr;
            UI::CheckBox *_fixed_flatten = nullptr;
            UI::InputBlock *_flatten_height_input = nullptr;
            UI::Slider *_brush_size_slider = nullptr;
            UI::Slider *_brush_strength_slider = nullptr;
            UI::CheckBox *_history_enabled = nullptr;
            Guid _layer = Guid::EmptyGuid();
            TerrainLayer _pending_layer_config;
            Guid _stroke_asset_guid = Guid::EmptyGuid();
            Guid _stamp_source = Guid::EmptyGuid();
            String _import_uri;
            String _message;
            ObjectId _context_scene_id = kInvalidObjectId;
            ObjectId _target_scene_id = kInvalidObjectId;
            Guid _target_entity_guid = Guid::EmptyGuid();
            u64 _session_generation = 0u;
            u64 _stroke_generation = 0u;
            u64 _stroke_base_revision = 0u;
            u64 _stroke_preview_sequence = 0u;
            ObjectId _stroke_scene_id = kInvalidObjectId;
            ECS::Entity _stroke_entity = ECS::kInvalidEntity;
            u64 _observed_revision = 0u;
            i32 _selected_history = -1;
            i32 _import_encoding = 0;
            u32 _last_ui_enable_mask = ~0u;
            bool _brush_enabled = false;
            EPanelMode _panel_mode = EPanelMode::kSculpt;
            bool _stroke_active = false;
            bool _flatten_height_fixed = false;
            bool _temporary_smooth = false;
            ETerrainBrushTool _saved_brush_tool = ETerrainBrushTool::kSculpt;
            bool _stroke_preview_started = false;
            bool _preview_active = false;
            bool _layer_config_dirty = false;
            bool _pending_non_undo_confirmation = false;
            bool _refreshing = false;
        };
    }
}
