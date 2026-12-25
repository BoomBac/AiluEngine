#include "Inspector/ComponentEditors/TagComponentEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Project/ProjectManager.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"

namespace Ailu::Editor
{
    void TagComponentEditor::Build(ComponentEditorContext &context)
    {
        BuildLayout(context, false);
    }

    void TagComponentEditor::BuildCompact(ComponentEditorContext &context)
    {
        BuildLayout(context, true);
    }

    void TagComponentEditor::BuildLayout(ComponentEditorContext &context, bool compact)
    {
        auto *component = context.GetComponent<ECS::TagComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        if (!ProjectManager::Get().HasOpenedProject())
            return;

        _edit_session.Begin(context);
        auto *compact_row = compact ? context._content->AddChild<UI::HorizontalBox>() : nullptr;
        if (compact_row != nullptr)
            compact_row->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto add_selector = [&](const String &label, const Vector<String> &items)
        {
            if (compact_row == nullptr) return AddDropdownRow(context._content, label, items);
            auto *group = compact_row->AddChild<UI::HorizontalBox>();
            group->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto)
                .Margin(UI::Padding(0.0f, 0.0f, label == "Tag" ? 8.0f : 0.0f, 0.0f));
            auto *text = group->AddChild<UI::Text>(label);
            ApplyEditorTextColor(text, true);
            text->FontSize(12.0f);
            text->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kAuto)
                .Size({label == "Tag" ? 30.0f : 40.0f, 0.0f});
            auto *selector = group->AddChild<UI::Dropdown>(items);
            selector->Name("Object" + label);
            selector->SetStyleId("Editor.PropertyInput");
            selector->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            return selector;
        };
        const auto &settings = ProjectManager::Get().CurrentProject().Settings();
        const Vector<String> tags = settings._tags.empty() ? Vector<String>{"Untagged"} : settings._tags;
        auto *tag_selector = add_selector("Tag", tags);
        i32 selected_tag = 0;
        for (u32 index = 0u; index < tags.size(); ++index)
        {
            if (tags[index] == component->_tag)
            {
                selected_tag = static_cast<i32>(index);
                break;
            }
        }
        tag_selector->SetSelectedIndex(selected_tag);
        const ComponentEditorContext editor_context = context;
        tag_selector->_on_selected_changed += [this, editor_context, tags](i32 index)
        {
            if (index < 0 || static_cast<u32>(index) >= tags.size())
                return;
            EditComponentMember<ECS::TagComponent>(_edit_session, editor_context, "tag", "Tag", false,
                &ECS::TagComponent::_tag, [tag = tags[index]](String &field)
                {
                    field = tag;
                });
        };

        const Vector<String> layers = settings._layers;
        if (layers.empty())
        {
            _edit_session.BindContent(context._content);
            return;
        }
        auto *layer_selector = add_selector("Layer", layers);
        i32 selected_layer = 0;
        for (u32 index = 0u; index < layers.size(); ++index)
        {
            if (component->_layer_mask == (1u << index))
            {
                selected_layer = static_cast<i32>(index);
                break;
            }
        }
        layer_selector->SetSelectedIndex(selected_layer);
        layer_selector->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index >= static_cast<i32>(ProjectSettings::kLayerCount))
                return;
            EditComponentMember<ECS::TagComponent>(_edit_session, editor_context, "layer_mask", "Layer", false,
                &ECS::TagComponent::_layer_mask, [index](u32 &field)
                {
                    field = 1u << static_cast<u32>(index);
                });
        };
        _edit_session.BindContent(context._content);
    }
}
