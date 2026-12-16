#pragma once
#ifndef __WORLD_OUTLINE_H__
#define __WORLD_OUTLINE_H__
#include "Dock/DockWindow.h"
#include "Scene/Scene.h"
#include "Framework/Math/Vector.hpp"
#include <unordered_set>
#include "generated/WorldOutline.gen.h"

namespace Ailu
{
    namespace Render
    {
        class Texture2D;
    }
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
        using Math::Vector2f;
        ACLASS()
        class WorldOutline : public DockWindow
        {
            GENERATED_BODY()
        public:
            struct Metrics
            {
                u64 _full_refresh_count = 0u;
                u64 _incremental_apply_count = 0u;
                u64 _presentation_refresh_count = 0u;
                u64 _streaming_batches_seen = 0u;
                u64 _coalesced_skip_count = 0u;
                u64 _throttled_flush_count = 0u;
                u64 _settle_flush_count = 0u;
                u64 _hidden_skip_count = 0u;
            };

            WorldOutline();
            ~WorldOutline() override;
            void Update(f32 dt) override;
            UI::TreeView *GetTreeView() const { return _tree_view; }
            const Metrics &GetMetrics() const { return _metrics; }

        private:
            void BuildUI();
            void BindTreeEvents();
            void SyncSelectionFromEngine();
            void FlushTreeChanges(SceneManagement::Scene *scene, bool structure_changed, bool edited);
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
            ObjectId _observed_scene_id;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _observed_scene_lifetime;
            u64 _observed_structure_revision = 0;
            u64 _observed_non_streaming_structure_revision = 0;
            u64 _observed_edit_revision = 0;
            u64 _observed_selection_revision = 0;
            u64 _observed_theme_revision = 0;
            f32 _streaming_refresh_elapsed = 0.0f;
            bool _pending_streaming_refresh = false;
            bool _was_hidden = false;
            String _last_scene_title_text;
            bool _last_scene_title_has_scene = false;
            bool _last_is_temporary_prefab = false;
            bool _last_can_edit_game_ui = false;
            String _search_text;
            std::unordered_set<u64> _expanded_items_before_search;
            bool _has_expansion_snapshot = false;
            Metrics _metrics;
        };
    }// namespace Editor
}// namespace Ailu
#endif// !__WORLD_OUTLINE_H__
