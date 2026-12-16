#include "Framework/Common/StringUtils.h"
#include "Inspector/ComponentEditors/ScriptComponentEditor.h"
#include "Scene/Components/ScriptComponents.h"
#include "Framework/Math/Guid.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Framework/Script/ScriptSystem.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/ScriptAsset.h"
#include "UI/Container.h"
#include "UI/DragDrop.h"
#include "UI/ObjectAssetDropdown.h"
#include "Scene/Scene.h"

using namespace Ailu;
using namespace Ailu::UI;
using SceneManagement::SceneMgr;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            void MarkPropertyDirty(const ComponentEditorContext &context, ECS::ScriptPropertyData &property)
            {
                property._is_override = true;
                context.MarkSceneDirty();
            }

            ECS::ScriptPropertyData *ResolveScriptProperty(const ComponentEditorContext &context, u32 property_index)
            {
                auto *script_comp = context.ResolveComponent<ECS::ScriptComponent>();
                if (script_comp == nullptr || property_index >= script_comp->_properties.size())
                    return nullptr;
                return &script_comp->_properties[property_index];
            }

            void AddVectorPropertyRows(UIElement *parent, const ComponentEditorContext &context, u32 property_index,
                                       const ECS::ScriptPropertyData &property, int dimension)
            {
                static constexpr Array<const char *, 4> kAxisNames = {"X", "Y", "Z", "W"};
                for (int axis = 0; axis < dimension; ++axis)
                {
                    AddFloatInputRow(parent, std::format("{} {}", property._name, kAxisNames[axis]),
                                     std::format("{:.3f}", property._vector_value[axis]),
                                     [context, property_index, axis](f32 value)
                    {
                        auto *target = ResolveScriptProperty(context, property_index);
                        if (target == nullptr || target->_vector_value[axis] == value)
                            return;
                        target->_vector_value[axis] = value;
                        MarkPropertyDirty(context, *target);
                    });
                }
            }

            void AddAssetPropertyRow(UIElement *parent, const ComponentEditorContext &context, u32 property_index,
                                     const ECS::ScriptPropertyData &property)
            {
                const Type *type = ScriptAssetValue::ResolveType(property._asset_type);
                if (type == nullptr)
                {
                    const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                    AddTextInputRow(parent, property._name, guid, [context, property_index](const String &value)
                    {
                        const Guid guid(value);
                        auto *target = ResolveScriptProperty(context, property_index);
                        if (target == nullptr || target->_guid_value == guid)
                            return;
                        target->_guid_value = guid;
                        MarkPropertyDirty(context, *target);
                    });
                    return;
                }

                auto *dropdown = AddObjectAssetDropdownRow(parent, property._name, type, property._guid_value);
                dropdown->Name("ScriptProperty:" + property._name);
                dropdown->_on_object_asset_selected += [context, property_index](const Guid &guid, const Ref<Object> &)
                {
                    auto *target = ResolveScriptProperty(context, property_index);
                    if (target == nullptr || target->_guid_value == guid)
                        return;
                    target->_guid_value = guid;
                    MarkPropertyDirty(context, *target);
                };
            }
        }// namespace

        void ScriptComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::ScriptComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            const ComponentEditorContext editor_context = context;
            const auto entity = context._entity;

            auto assign_script_asset = [editor_context, entity](const Guid &script_asset)
            {
                auto *script_comp = editor_context.ResolveComponent<ECS::ScriptComponent>();
                if (script_comp == nullptr || editor_context._scene == nullptr || script_comp->_script_asset == script_asset)
                    return;
                ScriptSystem::Get().DestroyComponent(editor_context._scene, entity, *script_comp);
                script_comp->_script_asset = script_asset;
                script_comp->_properties.clear();
                editor_context.MarkSceneDirty();
                editor_context.RequestRebuild();
            };

            auto *script_dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Script Asset", ScriptAsset::StaticType(),
                comp->_script_asset);
            script_dropdown->_on_object_asset_selected += [assign_script_asset](const Guid &guid, const Ref<Object> &)
            {
                assign_script_asset(guid);
            };
            DropHandler drop_handler;
            drop_handler._can_drop = [](const DragPayload &payload)
            {
                return payload._type == EDragType::kScript && !payload._asset_guid.IsEmpty();
            };
            drop_handler._on_drop = [assign_script_asset](const DragPayload &payload, f32, f32)
            {
                const auto asset = AssetSystem::Get().Database().Find(payload._asset_guid);
                if (!asset || asset->_type != ScriptAsset::StaticType())
                    return;
                assign_script_asset(asset->_guid);
            };
            script_dropdown->SetDropHandler(std::move(drop_handler));

            //auto hint = context._content->AddChild<Text>("Select a ScriptAsset or drop one here.");
            //hint->GetSlotAs<LinearSlot>().Margin({2.0f, 0.0f, 2.0f, 2.0f});

            ScriptSystem::Get().SynchronizeComponentProperties(*comp);
            for (u32 property_index = 0u; property_index < comp->_properties.size(); ++property_index)
            {
                ECS::ScriptPropertyData &property = comp->_properties[property_index];
                if (property._is_orphan)
                    continue;

                switch (property._type)
                {
                case ECS::EScriptPropertyType::kBool:
                    AddCheckBoxRow(context._content, property._name, property._bool_value)->_on_click += [editor_context, property_index](bool value)
                    {
                        auto *target = ResolveScriptProperty(editor_context, property_index);
                        if (target == nullptr || target->_bool_value == value)
                            return;
                        target->_bool_value = value;
                        MarkPropertyDirty(editor_context, *target);
                    };
                    break;
                case ECS::EScriptPropertyType::kInt:
                    AddTextInputRow(context._content, property._name, std::to_string(property._int_value), [editor_context, property_index](const String &content)
                    {
                        if (const auto value = StringUtils::ParseInt32(content); value.has_value())
                        {
                            auto *target = ResolveScriptProperty(editor_context, property_index);
                            if (target == nullptr || target->_int_value == value.value())
                                return;
                            target->_int_value = value.value();
                            MarkPropertyDirty(editor_context, *target);
                        }
                    });
                    break;
                case ECS::EScriptPropertyType::kFloat:
                    AddFloatInputRow(context._content, property._name, std::format("{:.3f}", property._float_value), [editor_context, property_index](f32 value)
                    {
                        auto *target = ResolveScriptProperty(editor_context, property_index);
                        if (target == nullptr || target->_float_value == value)
                            return;
                        target->_float_value = value;
                        MarkPropertyDirty(editor_context, *target);
                    });
                    break;
                case ECS::EScriptPropertyType::kString:
                    AddTextInputRow(context._content, property._name, property._string_value, [editor_context, property_index](const String &value)
                    {
                        auto *target = ResolveScriptProperty(editor_context, property_index);
                        if (target == nullptr || target->_string_value == value)
                            return;
                        target->_string_value = value;
                        MarkPropertyDirty(editor_context, *target);
                    });
                    break;
                case ECS::EScriptPropertyType::kVector2: AddVectorPropertyRows(context._content, editor_context, property_index, property, 2); break;
                case ECS::EScriptPropertyType::kVector3: AddVectorPropertyRows(context._content, editor_context, property_index, property, 3); break;
                case ECS::EScriptPropertyType::kVector4:
                case ECS::EScriptPropertyType::kColor: AddVectorPropertyRows(context._content, editor_context, property_index, property, 4); break;
                case ECS::EScriptPropertyType::kEntity:
                case ECS::EScriptPropertyType::kAsset:
                {
                    if (property._type == ECS::EScriptPropertyType::kAsset)
                        AddAssetPropertyRow(context._content, editor_context, property_index, property);
                    else
                    {
                        const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                        AddTextInputRow(context._content, property._name, guid, [editor_context, property_index](const String &value)
                        {
                            const Guid guid(value);
                            auto *target = ResolveScriptProperty(editor_context, property_index);
                            if (target == nullptr || target->_guid_value == guid)
                                return;
                            target->_guid_value = guid;
                            MarkPropertyDirty(editor_context, *target);
                        });
                    }
                    break;
                }
                }
            }
        }

        void ScriptComponentEditor::Refresh(ComponentEditorContext &context)
        {
        }
    }// namespace Editor
}// namespace Ailu
