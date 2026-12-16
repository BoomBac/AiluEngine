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
#include <format>

namespace Ailu
{
    namespace Editor
    {
        void AnimatorComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *component = context.GetComponent<ECS::AnimatorComponent>();
            if (component == nullptr || context._content == nullptr)
                return;

            const ComponentEditorContext editor_context = context;
            auto *controller_dropdown = AddObjectAssetDropdownRow(context._content, "Controller",
                                                                  AnimationControllerAsset::StaticType(), component->_controller);
            controller_dropdown->_on_object_asset_selected += [editor_context](const Guid &guid, const Ref<Object> &)
            {
                if (auto *animator = editor_context.ResolveComponent<ECS::AnimatorComponent>(); animator != nullptr)
                {
                    animator->_controller = guid;
                    if (!guid.IsEmpty())
                        animator->_clip = Guid::EmptyGuid();
                    animator->_instance = kInvalidAnimationInstanceHandle;
                    editor_context.MarkSceneDirty();
                }
            };

            auto *clip_dropdown = AddObjectAssetDropdownRow(context._content, "Clip", AnimationClip::StaticType(), component->_clip);
            clip_dropdown->_on_object_asset_selected += [editor_context](const Guid &guid, const Ref<Object> &)
            {
                if (auto *animator = editor_context.ResolveComponent<ECS::AnimatorComponent>(); animator != nullptr)
                {
                    animator->_clip = guid;
                    if (!guid.IsEmpty())
                        animator->_controller = Guid::EmptyGuid();
                    animator->_instance = kInvalidAnimationInstanceHandle;
                    editor_context.MarkSceneDirty();
                }
            };

            AddFloatInputRow(context._content, "Speed", std::format("{:.3f}", component->_speed), [editor_context](f32 value)
            {
                if (auto *animator = editor_context.ResolveComponent<ECS::AnimatorComponent>(); animator != nullptr)
                {
                    animator->_speed = std::max(value, 0.0f);
                    editor_context.MarkSceneDirty();
                }
            });

            auto *play_on_awake = AddCheckBoxRow(context._content, "Play On Awake", component->_play_on_awake);
            play_on_awake->_on_click += [editor_context](bool value)
            {
                if (auto *animator = editor_context.ResolveComponent<ECS::AnimatorComponent>(); animator != nullptr)
                {
                    animator->_play_on_awake = value;
                    editor_context.MarkSceneDirty();
                }
            };

            auto *root_motion_mode = AddDropdownRow(context._content, "Root Motion",
                                                    {"Disabled", "Extract Only", "Apply", "In Place"});
            root_motion_mode->SetSelectedIndex(static_cast<i32>(component->_root_motion_mode), false);
            root_motion_mode->_on_selected_changed += [editor_context](i32 index)
            {
                if (auto *animator = editor_context.ResolveComponent<ECS::AnimatorComponent>(); animator != nullptr)
                {
                    if (index >= 0 && index <= 3)
                        animator->_root_motion_mode = static_cast<ERootMotionMode>(index);
                    editor_context.MarkSceneDirty();
                }
            };
        }
    }// namespace Editor
}// namespace Ailu
