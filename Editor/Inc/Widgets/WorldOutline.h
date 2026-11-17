#pragma once
#ifndef __WORLD_OUTLINE_H__
#define __WORLD_OUTLINE_H__
#include "Dock/DockWindow.h"
#include "Scene/Scene.h"
#include <unordered_set>
#include "generated/WorldOutline.gen.h"

namespace Ailu
{
    namespace UI
    {
        class TreeView;
        class Text;
        class Button;
        class InputBlock;
        class ObjectAssetDropdown;
    }
    namespace Editor
    {
        ACLASS()
        class WorldOutline : public DockWindow
        {
            GENERATED_BODY()
        public:
            WorldOutline();
            ~WorldOutline() override;
            void Update(f32 dt) override;

        private:
            void BuildUI();
            void BindTreeEvents();
            void SyncSelectionFromEngine();
            void ShowEntityContextMenu(ECS::Entity entity, Vector2f position);
            void BeginEntityRename(ECS::Entity entity);
            void FocusCameraOnEntity(ECS::Entity entity);
            void OnDropAction(UI::TreeView* source, u64 source_item, u64 target_item);
            void UpdateSceneTitle(SceneManagement::Scene *scene);
            void SyncGameUIAuthoring(SceneManagement::Scene *scene);
            void ExitTemporaryPrefabScene();

            UI::TreeView* _tree_view = nullptr;
            UI::InputBlock* _search_input = nullptr;
            UI::Text* _scene_title = nullptr;
            UI::ObjectAssetDropdown* _game_ui_asset_dropdown = nullptr;
            UI::Button* _back_button = nullptr;
            UI::Button* _add_button = nullptr;

            class SceneTreeDataSource;
            Scope<SceneTreeDataSource> _data_source;
            Vector<Ref<Render::Texture2D>> _icon_atlases;

            SceneManagement::Scene* _observed_scene = nullptr;
            u64 _observed_structure_revision = 0;
            u64 _observed_edit_revision = 0;
            u64 _observed_selection_revision = 0;
            u64 _observed_theme_revision = 0;
            String _search_text;
            std::unordered_set<u64> _expanded_items_before_search;
            bool _has_expansion_snapshot = false;
        };
    }// namespace Editor
}// namespace Ailu
#endif// !__WORLD_OUTLINE_H__
