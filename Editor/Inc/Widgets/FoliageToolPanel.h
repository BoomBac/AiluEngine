#pragma once

#include "Dock/DockWindow.h"
#include "Foliage/FoliagePaintSession.h"
#include "Scene/EntityTypes.h"
#include "generated/FoliageToolPanel.gen.h"

namespace Ailu
{
    namespace UI
    {
        class Button;
        class CheckBox;
        class Dropdown;
        class InputBlock;
        class Text;
    }
    namespace Editor
    {
        ACLASS()
        class FoliageToolPanel final : public DockWindow
        {
            GENERATED_BODY()
        public:
            FoliageToolPanel();
            ~FoliageToolPanel() override;
            void Update(f32 dt) override;

            FoliagePaintSession &Session() { return _session; }
            const FoliagePaintSession &Session() const { return _session; }
            const Guid &TargetEntityGuid() const { return _target_entity_guid; }
            void RequestRefresh() { RefreshTarget(true); }

        private:
            void BuildControls();
            void RefreshTarget(bool force = false);
            void RefreshLayerEditors();
            void UpdateBrushButton();
            void SelectFoliageTargetFromSelection();
            void CreateFoliageTarget();
            void ApplyScatterBake();
            void Report(const String &message);

            FoliagePaintSession _session{};
            UI::Text *_target_info = nullptr;
            UI::Text *_layer_info = nullptr;
            UI::Text *_status = nullptr;
            UI::Button *_brush_button = nullptr;
            UI::Dropdown *_mode_dropdown = nullptr;
            UI::Dropdown *_layer_dropdown = nullptr;
            UI::CheckBox *_erase_all_layers = nullptr;
            UI::CheckBox *_layer_cast_shadow = nullptr;
            UI::InputBlock *_layer_cull_input = nullptr;
            UI::InputBlock *_layer_fade_input = nullptr;
            UI::InputBlock *_scatter_recipe_input = nullptr;
            UI::InputBlock *_scatter_density_input = nullptr;
            UI::InputBlock *_scatter_distance_input = nullptr;
            UI::InputBlock *_scatter_max_input = nullptr;
            UI::InputBlock *_scatter_slope_input = nullptr;
            ObjectId _target_scene_id = kInvalidObjectId;
            Guid _target_entity_guid = Guid::EmptyGuid();
            String _layer_signature;
            f32 _refresh_timer = 0.0f;
            bool _updating_ui = false;
        };
    }
}
