#include "Inspector/ComponentEditors/ScriptComponentEditor.h"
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
            void MarkPropertyDirty(ECS::ScriptPropertyData &property)
            {
                property._is_override = true;
                SceneMgr::Get().MarkCurSceneDirty();
            }

            void AddVectorPropertyRows(UIElement *parent, ECS::ScriptPropertyData &property, int dimension)
            {
                static constexpr Array<const char *, 4> kAxisNames = {"X", "Y", "Z", "W"};
                for (int axis = 0; axis < dimension; ++axis)
                {
                    AddFloatInputRow(parent, std::format("{} {}", property._name, kAxisNames[axis]),
                                     std::format("{:.3f}", property._vector_value[axis]), [&property, axis](f32 value)
                    {
                        if (property._vector_value[axis] == value) return;
                        property._vector_value[axis] = value;
                        MarkPropertyDirty(property);
                    });
                }
            }

            void AddAssetPropertyRow(UIElement *parent, ECS::ScriptPropertyData &property)
            {
                const Type *type = ScriptAssetValue::ResolveType(property._asset_type);
                if (type == nullptr)
                {
                    const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                    AddTextInputRow(parent, property._name, guid, [&property](const String &value)
                    {
                        const Guid guid(value);
                        if (property._guid_value == guid) return;
                        property._guid_value = guid;
                        MarkPropertyDirty(property);
                    });
                    return;
                }

                auto *dropdown = AddObjectAssetDropdownRow(parent, property._name, type, property._guid_value);
                dropdown->Name("ScriptProperty:" + property._name);
                dropdown->_on_object_asset_selected += [&property](const Guid &guid, const Ref<Object> &)
                {
                    if (property._guid_value == guid) return;
                    property._guid_value = guid;
                    MarkPropertyDirty(property);
                };
            }
        }// namespace

        void ScriptComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::ScriptComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            auto entity = context._entity;

            auto assign_script_asset = [entity, request_rebuild = context._request_rebuild](const Guid &script_asset)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                if (scene == nullptr)
                    return;
                auto &r = scene->GetRegister();
                auto *script_comp = r.GetComponent<ECS::ScriptComponent>(entity);
                if (script_comp == nullptr || script_comp->_script_asset == script_asset)
                    return;
                ScriptSystem::Get().DestroyComponent(scene, entity, *script_comp);
                script_comp->_script_asset = script_asset;
                script_comp->_properties.clear();
                SceneMgr::Get().MarkCurSceneDirty();
                if (request_rebuild)
                    request_rebuild();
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
            for (ECS::ScriptPropertyData &property : comp->_properties)
            {
                if (property._is_orphan)
                    continue;

                switch (property._type)
                {
                case ECS::EScriptPropertyType::kBool:
                    AddCheckBoxRow(context._content, property._name, property._bool_value)->_on_click += [&property](bool value)
                    {
                        if (property._bool_value == value) return;
                        property._bool_value = value;
                        MarkPropertyDirty(property);
                    };
                    break;
                case ECS::EScriptPropertyType::kInt:
                    AddTextInputRow(context._content, property._name, std::to_string(property._int_value), [&property](const String &content)
                    {
                        if (const auto value = StringUtils::ParseInt32(content); value.has_value())
                        {
                            if (property._int_value == value.value()) return;
                            property._int_value = value.value();
                            MarkPropertyDirty(property);
                        }
                    });
                    break;
                case ECS::EScriptPropertyType::kFloat:
                    AddFloatInputRow(context._content, property._name, std::format("{:.3f}", property._float_value), [&property](f32 value)
                    {
                        if (property._float_value == value) return;
                        property._float_value = value;
                        MarkPropertyDirty(property);
                    });
                    break;
                case ECS::EScriptPropertyType::kString:
                    AddTextInputRow(context._content, property._name, property._string_value, [&property](const String &value)
                    {
                        if (property._string_value == value) return;
                        property._string_value = value;
                        MarkPropertyDirty(property);
                    });
                    break;
                case ECS::EScriptPropertyType::kVector2: AddVectorPropertyRows(context._content, property, 2); break;
                case ECS::EScriptPropertyType::kVector3: AddVectorPropertyRows(context._content, property, 3); break;
                case ECS::EScriptPropertyType::kVector4:
                case ECS::EScriptPropertyType::kColor: AddVectorPropertyRows(context._content, property, 4); break;
                case ECS::EScriptPropertyType::kEntity:
                case ECS::EScriptPropertyType::kAsset:
                {
                    if (property._type == ECS::EScriptPropertyType::kAsset)
                        AddAssetPropertyRow(context._content, property);
                    else
                    {
                        const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                        AddTextInputRow(context._content, property._name, guid, [&property](const String &value)
                        {
                            const Guid guid(value);
                            if (property._guid_value == guid) return;
                            property._guid_value = guid;
                            MarkPropertyDirty(property);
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
