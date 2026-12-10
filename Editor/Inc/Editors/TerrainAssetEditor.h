#pragma once

#include "Editors/AssetEditor.h"
#include "Terrain/TerrainEditSession.h"
#include <optional>
#include "generated/TerrainAssetEditor.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Text;
        class InputBlock;
        class Dropdown;
        class CheckBox;
        class VerticalBox;
        class ObjectAssetDropdown;
    }
    namespace Editor
    {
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
            f32 BrushRadius() const { return _operation._region._radius; }
            bool TryGetWorkingTerrain(const Guid &guid, u64 base_revision, const TerrainData *&data) const;
            bool BeginStroke(SceneManagement::Scene &scene, ECS::Entity entity, Vector2f local_position);
            void ContinueStroke(Vector2f local_position);
            void BreakStrokePath() { _stroke_break = true; _stroke_distance = 0.0f; }
            void FinishStroke();
            void CancelStroke();
            bool IsStrokeActive() const { return _stroke_active; }
            void SetBrushEnabled(bool enabled);

        protected:
            bool OnOpen() override;
            void OnClose() override;
            void OnUpdate(f32 dt) override;
            void OnAssetReloaded() override;
            void OnAssetSaved() override;

        private:
            bool SaveTerrain();
            void BuildControls();
            void RefreshStatus();
            void RefreshLayers();
            void RefreshHistory();
            void ApplyParameters();
            void PreviewHistory();
            void CommitPreview();
            void ResetBase(TerrainData data);
            void AddLayer();
            void ImportRaw();
            TerrainOperation MakeOperation(Vector2f position, bool brush) const;
            TerrainOperation MakeStrokeOperation(Vector2f position) const;
            bool ApplyStrokeSamples(std::span<const TerrainOperation> operations);
            void CompleteStrokePreview(bool promote);
            void Report(String message);
            void CommitSession(const String &success_message, bool stroke = false);
            bool IsEditingAllowed() const;
            void CheckSessionBoundary();
            void ProcessPendingBase();

            TerrainEditSession _terrain_session;
            TerrainOperation _operation;
        TerrainRecipe _history_recipe;
            TerrainOperation _stroke_operation_template;
            u32 _stroke_operation_count = 0u;
            UI::VerticalBox *_body = nullptr;
            UI::InputBlock *_center_inputs[2] = {};
            UI::Text *_status = nullptr;
            UI::Text *_weights = nullptr;
            UI::Text *_history_info = nullptr;
            UI::Dropdown *_layers = nullptr;
            UI::ObjectAssetDropdown *_layer_textures[3] = {};
            UI::Dropdown *_history = nullptr;
            UI::CheckBox *_brush_checkbox = nullptr;
            UI::CheckBox *_history_enabled = nullptr;
            Guid _layer = Guid::EmptyGuid();
            Guid _stroke_asset_guid = Guid::EmptyGuid();
            Guid _stamp_source = Guid::EmptyGuid();
            std::optional<TerrainData> _pending_base;
            u64 _pending_base_revision = 0u;
            Guid _pending_base_guid = Guid::EmptyGuid();
            String _import_uri;
            String _message;
            ObjectId _context_scene_id = kInvalidObjectId;
            u64 _session_generation = 0u;
            u64 _stroke_generation = 0u;
            u64 _stroke_base_revision = 0u;
            u64 _stroke_preview_sequence = 0u;
            ObjectId _stroke_scene_id = kInvalidObjectId;
            ECS::Entity _stroke_entity = ECS::kInvalidEntity;
            Vector2f _stroke_last = Vector2f::kZero;
            f32 _stroke_distance = 0.0f;
            f32 _stroke_spacing = 1.0f;
            u64 _observed_revision = 0u;
            i32 _selected_history = -1;
            i32 _import_encoding = 0;
            u32 _last_ui_enable_mask = ~0u;
            bool _brush_enabled = false;
            bool _stroke_active = false;
            bool _stroke_break = false;
            bool _stroke_preview_started = false;
            bool _preview_active = false;
            bool _pending_non_undo_confirmation = false;
            bool _refreshing = false;
        };
    }
}
