#ifndef __OBJECT_DETAIL_H__
#define __OBJECT_DETAIL_H__
#include "Dock/DockWindow.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ReflectedPropertyPanel.h"
#include "Inspector/IComponentEditor.h"
#include "Scene/SceneLifetimeReference.h"
#include "generated/ObjectDetail.gen.h"

namespace Ailu
{
    namespace Render
    {
        class Texture2D;
    }
    namespace UI
    {
        class Image;
        class VerticalBox;
        class ScrollView;
        class InputBlock;
        class CollapsibleView;
        class Button;
        class CheckBox;
        class Text;
    }// namespace UI
    namespace Editor
    {
        struct ObjectDetailComponentEntry
        {
            const ComponentEditorInfo *_component_info = nullptr;
            UI::CollapsibleView *_block = nullptr;
            Scope<IComponentEditor> _custom_editor;
            Scope<ReflectedPropertyPanel> _reflected_panel;
        };

        ACLASS()
        class ObjectDetail : public DockWindow
        {
            GENERATED_BODY()
        public:
            struct Metrics
            {
                u64 _rebuild_count = 0u;
                u64 _refresh_count = 0u;
                u64 _streaming_section_rebuild_count = 0u;
                u64 _hidden_skip_count = 0u;
                f64 _last_rebuild_ms = 0.0;
            };

            ObjectDetail();
            ~ObjectDetail() override;
            void Update(f32 dt) final;
            const Metrics &GetMetrics() const { return _metrics; }
            void ResetMetrics() { _metrics = {}; }

        private:
            void Rebuild(ECS::Entity entity);
            void ClearComponentEntries();
            void BuildComponentEntry(const ComponentEditorInfo &info, ECS::Entity entity);
            UI::CollapsibleView *CreateComponentBlock(const ComponentEditorInfo &info, ECS::Entity entity, bool allow_remove, UI::CheckBox *&enabled_checkbox);
            ComponentEditorContext BuildContext(const ComponentEditorInfo &info, UI::CollapsibleView *block);
            std::function<bool()> MakeIsCurrentPredicate(const ComponentEditorInfo *info) const;
            void ShowAddComponentPopup(UI::UIElement *anchor);

            Ref<Render::Texture2D> _icon_atlas;
            UI::ScrollView *_root = nullptr;
            UI::VerticalBox *_vb = nullptr;
            UI::Text *_name_text = nullptr;
            UI::CheckBox *_entity_enabled_checkbox = nullptr;
            UI::CollapsibleView *_streaming_block = nullptr;
            UI::Button *_add_component_button = nullptr;
            ECS::Entity _selected_entity = ECS::kInvalidEntity;
            Vector<ECS::Entity> _selected_entities;
            Vector<ECS::ComponentTypeId> _selected_component_types;
            Vector<Guid> _selected_root_guids;
            SceneManagement::Scene *_selected_scene = nullptr;
            ObjectId _selected_scene_id;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _selected_scene_lifetime;
            u64 _scene_structure_revision = 0u;
            u64 _scene_non_streaming_structure_revision = 0u;
            u64 _streaming_authoring_revision = 0u;
            u64 _observed_theme_revision = 0u;
            u32 _selection_subscription = 0u;
            Ref<u64> _rebuild_guard = MakeRef<u64>(1u);
            Vector<UI::Button *> _single_entity_buttons;
            Vector<UI::Button *> _prefab_buttons;
            bool _needs_rebuild = true;
            bool _was_hidden = false;
            Vector<ObjectDetailComponentEntry> _component_entries;
            Metrics _metrics;
        };
    }// namespace Editor
}// namespace Ailu
#endif// !__OBJECT_DETAIL_H__
