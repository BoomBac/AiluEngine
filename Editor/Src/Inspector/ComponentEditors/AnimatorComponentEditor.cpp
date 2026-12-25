#include "Inspector/ComponentEditors/AnimatorComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"

#include "Animation/AnimationControllerAsset.h"
#include "Animation/Clip.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Scene.h"
#include "Scene/Components/AnimationComponents.h"
#include "Framework/Math/Guid.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            struct AnimatorAssetBindingState
            {
                Guid _controller = Guid::EmptyGuid();
                Guid _clip = Guid::EmptyGuid();
            };
        }

        void AnimatorComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *component = context.GetComponent<ECS::AnimatorComponent>();
            if (component == nullptr || context._content == nullptr)
                return;

            _edit_session.Begin(context);
            const ComponentEditorContext editor_context = context;
            const auto edit_binding = [this](const ComponentEditorContext &ctx, const String &key, const String &label,
                                             const Guid &selected_guid, bool controller_selected)
            {
                ApplyComponentEdit<ECS::AnimatorComponent, AnimatorAssetBindingState>(
                    _edit_session, ctx, key, label, false,
                    [](const ECS::AnimatorComponent &c) -> AnimatorAssetBindingState { return {c._controller, c._clip}; },
                    [](ECS::AnimatorComponent &c, const AnimatorAssetBindingState &state)
                    {
                        c._controller = state._controller;
                        c._clip = state._clip;
                        c._instance = kInvalidAnimationInstanceHandle;
                    },
                    [selected_guid, controller_selected](ECS::AnimatorComponent &c)
                    {
                        if (controller_selected ? c._controller == selected_guid : c._clip == selected_guid)
                            return false;
                        if (controller_selected)
                        {
                            c._controller = selected_guid;
                            if (!selected_guid.IsEmpty())
                                c._clip = Guid::EmptyGuid();
                        }
                        else
                        {
                            c._clip = selected_guid;
                            if (!selected_guid.IsEmpty())
                                c._controller = Guid::EmptyGuid();
                        }
                        c._instance = kInvalidAnimationInstanceHandle;
                        return true;
                    });
            };
            auto *controller_dropdown = AddObjectAssetDropdownRow(context._content, "Controller",
                                                                  AnimationControllerAsset::StaticType(), component->_controller);
            controller_dropdown->_on_object_asset_selected += [editor_context, edit_binding](const Guid &guid, const Ref<Object> &)
            {
                edit_binding(editor_context, "controller", "Controller", guid, true);
            };

            auto *clip_dropdown = AddObjectAssetDropdownRow(context._content, "Clip", AnimationClip::StaticType(), component->_clip);
            clip_dropdown->_on_object_asset_selected += [editor_context, edit_binding](const Guid &guid, const Ref<Object> &)
            {
                edit_binding(editor_context, "clip", "Clip", guid, false);
            };

            AddFloatInputRow(context._content, "Speed", std::format("{:.3f}", component->_speed), [this, editor_context](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                EditComponentMember<ECS::AnimatorComponent>(_edit_session, editor_context, "speed", "Speed", true,
                    &ECS::AnimatorComponent::_speed, [value](f32 &field) { field = std::max(value, 0.0f); });
            });

            auto *play_on_awake = AddCheckBoxRow(context._content, "Play On Awake", component->_play_on_awake);
            play_on_awake->_on_click += [this, editor_context](bool value)
            {
                EditComponentMember<ECS::AnimatorComponent>(_edit_session, editor_context, "play_on_awake", "Play On Awake", false,
                    &ECS::AnimatorComponent::_play_on_awake, [value](bool &field) { field = value; });
            };

            auto *root_motion_mode = AddDropdownRow(context._content, "Root Motion",
                                                    {"Disabled", "Extract Only", "Apply", "In Place"});
            root_motion_mode->SetSelectedIndex(static_cast<i32>(component->_root_motion_mode), false);
            root_motion_mode->_on_selected_changed += [this, editor_context](i32 index)
            {
                if (index < 0 || index > 3)
                    return;
                EditComponentMember<ECS::AnimatorComponent>(_edit_session, editor_context, "root_motion_mode", "Root Motion", false,
                    &ECS::AnimatorComponent::_root_motion_mode, [index](ERootMotionMode &field)
                    {
                        field = static_cast<ERootMotionMode>(index);
                    });
            };
            _edit_session.BindContent(context._content);
        }
    }// namespace Editor
}// namespace Ailu
