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
#include <any>
#include <cmath>
#include <utility>

using namespace Ailu;
using namespace Ailu::UI;
using SceneManagement::SceneMgr;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using ScriptState = std::pair<Guid, Vector<ECS::ScriptPropertyData>>;

            void AddVectorPropertyRows(ComponentEditSession &session, UIElement *parent, const ComponentEditorContext &context,
                                       u32 property_index, const ECS::ScriptPropertyData &property, int dimension)
            {
                static constexpr Array<const char *, 4> kAxisNames = {"X", "Y", "Z", "W"};
                for (int axis = 0; axis < dimension; ++axis)
                {
                    AddFloatInputRow(parent, std::format("{} {}", property._name, kAxisNames[axis]),
                                     std::format("{:.3f}", property._vector_value[axis]),
                                     [&session, context, property_index, axis, name = property._name](f32 value)
                    {
                        if (!std::isfinite(value))
                            return;
                        EditComponentSnapshot<ECS::ScriptComponent>(session, context,
                            std::format("script:{}:{}[{}]", property_index, name, axis), name, true,
                            [property_index, axis, value](ECS::ScriptComponent &component) -> bool
                            {
                                if (property_index >= component._properties.size())
                                    return false;
                                auto &target = component._properties[property_index];
                                if (target._vector_value[axis] == value)
                                    return false;
                                target._vector_value[axis] = value;
                                target._is_override = true;
                                return true;
                            });
                    });
                }
            }

            void AddAssetPropertyRow(ComponentEditSession &session, UIElement *parent, const ComponentEditorContext &context,
                                     u32 property_index, const ECS::ScriptPropertyData &property)
            {
                const Type *type = ScriptAssetValue::ResolveType(property._asset_type);
                if (type == nullptr)
                {
                    const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                    AddTextInputRow(parent, property._name, guid, [&session, context, property_index, name = property._name](const String &value)
                    {
                        const Guid guid(value);
                        EditComponentSnapshot<ECS::ScriptComponent>(session, context,
                            std::format("script:{}:{}", property_index, name), name, true,
                            [property_index, guid](ECS::ScriptComponent &component) -> bool
                            {
                                if (property_index >= component._properties.size())
                                    return false;
                                auto &target = component._properties[property_index];
                                if (target._guid_value == guid)
                                    return false;
                                target._guid_value = guid;
                                target._is_override = true;
                                return true;
                            });
                    });
                    return;
                }

                auto *dropdown = AddObjectAssetDropdownRow(parent, property._name, type, property._guid_value);
                dropdown->Name("ScriptProperty:" + property._name);
                dropdown->_on_object_asset_selected += [&session, context, property_index, name = property._name](const Guid &guid, const Ref<Object> &)
                {
                    EditComponentSnapshot<ECS::ScriptComponent>(session, context,
                        std::format("script:{}:{}", property_index, name), name, false,
                        [property_index, guid](ECS::ScriptComponent &component) -> bool
                        {
                            if (property_index >= component._properties.size())
                                return false;
                            auto &target = component._properties[property_index];
                            if (target._guid_value == guid)
                                return false;
                            target._guid_value = guid;
                            target._is_override = true;
                            return true;
                        });
                };
            }
        }// namespace

        void ScriptComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::ScriptComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            _edit_session.Begin(context);
            const ComponentEditorContext editor_context = context;

            const auto assign_script_asset = [this, editor_context](const Guid &script_asset)
            {
                auto *script_comp = editor_context.ResolveComponent<ECS::ScriptComponent>();
                if (script_comp == nullptr || editor_context._scene == nullptr || script_comp->_script_asset == script_asset)
                    return;
                ScriptState before{script_comp->_script_asset, script_comp->_properties};
                ScriptSystem::Get().DestroyComponent(editor_context._scene, editor_context._entity, *script_comp);
                script_comp->_script_asset = script_asset;
                script_comp->_properties.clear();
                ScriptState after{script_comp->_script_asset, script_comp->_properties};
                const auto restore = [](SceneManagement::Scene &scene, ECS::Entity entity, const std::any &state) -> bool
                {
                    auto *component = scene.GetRegister().GetComponent<ECS::ScriptComponent>(entity);
                    const auto *value = std::any_cast<ScriptState>(&state);
                    if (component == nullptr || value == nullptr)
                        return false;
                    ScriptSystem::Get().DestroyComponent(&scene, entity, *component);
                    component->_script_asset = value->first;
                    component->_properties = value->second;
                    return true;
                };
                if (_edit_session.Submit(editor_context, "script_asset", "Script Asset", restore,
                                         std::any(std::move(before)), std::any(std::move(after)), false))
                {
                    editor_context.MarkSceneDirty();
                    editor_context.RequestRebuild();
                }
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

            ScriptSystem::Get().SynchronizeComponentProperties(*comp);
            for (u32 property_index = 0u; property_index < comp->_properties.size(); ++property_index)
            {
                ECS::ScriptPropertyData &property = comp->_properties[property_index];
                if (property._is_orphan)
                    continue;

                switch (property._type)
                {
                case ECS::EScriptPropertyType::kBool:
                    AddCheckBoxRow(context._content, property._name, property._bool_value)->_on_click +=
                        [this, editor_context, property_index, name = property._name](bool value)
                    {
                        EditComponentSnapshot<ECS::ScriptComponent>(_edit_session, editor_context,
                            std::format("script:{}:{}", property_index, name), name, false,
                            [property_index, value](ECS::ScriptComponent &component) -> bool
                            {
                                if (property_index >= component._properties.size())
                                    return false;
                                auto &target = component._properties[property_index];
                                if (target._bool_value == value)
                                    return false;
                                target._bool_value = value;
                                target._is_override = true;
                                return true;
                            });
                    };
                    break;
                case ECS::EScriptPropertyType::kInt:
                    AddTextInputRow(context._content, property._name, std::to_string(property._int_value),
                        [this, editor_context, property_index, name = property._name](const String &content)
                    {
                        if (const auto value = StringUtils::ParseInt32(content); value.has_value())
                        {
                            EditComponentSnapshot<ECS::ScriptComponent>(_edit_session, editor_context,
                                std::format("script:{}:{}", property_index, name), name, true,
                                [property_index, parsed = value.value()](ECS::ScriptComponent &component) -> bool
                                {
                                    if (property_index >= component._properties.size())
                                        return false;
                                    auto &target = component._properties[property_index];
                                    if (target._int_value == parsed)
                                        return false;
                                    target._int_value = parsed;
                                    target._is_override = true;
                                    return true;
                                });
                        }
                    });
                    break;
                case ECS::EScriptPropertyType::kFloat:
                    AddFloatInputRow(context._content, property._name, std::format("{:.3f}", property._float_value),
                        [this, editor_context, property_index, name = property._name](f32 value)
                    {
                        if (!std::isfinite(value))
                            return;
                        EditComponentSnapshot<ECS::ScriptComponent>(_edit_session, editor_context,
                            std::format("script:{}:{}", property_index, name), name, true,
                            [property_index, value](ECS::ScriptComponent &component) -> bool
                            {
                                if (property_index >= component._properties.size())
                                    return false;
                                auto &target = component._properties[property_index];
                                if (target._float_value == value)
                                    return false;
                                target._float_value = value;
                                target._is_override = true;
                                return true;
                            });
                    });
                    break;
                case ECS::EScriptPropertyType::kString:
                    AddTextInputRow(context._content, property._name, property._string_value,
                        [this, editor_context, property_index, name = property._name](const String &value)
                    {
                        EditComponentSnapshot<ECS::ScriptComponent>(_edit_session, editor_context,
                            std::format("script:{}:{}", property_index, name), name, true,
                            [property_index, value](ECS::ScriptComponent &component) -> bool
                            {
                                if (property_index >= component._properties.size())
                                    return false;
                                auto &target = component._properties[property_index];
                                if (target._string_value == value)
                                    return false;
                                target._string_value = value;
                                target._is_override = true;
                                return true;
                            });
                    });
                    break;
                case ECS::EScriptPropertyType::kVector2: AddVectorPropertyRows(_edit_session, context._content, editor_context, property_index, property, 2); break;
                case ECS::EScriptPropertyType::kVector3: AddVectorPropertyRows(_edit_session, context._content, editor_context, property_index, property, 3); break;
                case ECS::EScriptPropertyType::kVector4:
                case ECS::EScriptPropertyType::kColor: AddVectorPropertyRows(_edit_session, context._content, editor_context, property_index, property, 4); break;
                case ECS::EScriptPropertyType::kEntity:
                case ECS::EScriptPropertyType::kAsset:
                {
                    if (property._type == ECS::EScriptPropertyType::kAsset)
                        AddAssetPropertyRow(_edit_session, context._content, editor_context, property_index, property);
                    else
                    {
                        const String guid = property._guid_value == Guid::EmptyGuid() ? String{} : property._guid_value.ToString();
                        AddTextInputRow(context._content, property._name, guid,
                            [this, editor_context, property_index, name = property._name](const String &value)
                        {
                            const Guid guid(value);
                            EditComponentSnapshot<ECS::ScriptComponent>(_edit_session, editor_context,
                                std::format("script:{}:{}", property_index, name), name, true,
                                [property_index, guid](ECS::ScriptComponent &component) -> bool
                                {
                                    if (property_index >= component._properties.size())
                                        return false;
                                    auto &target = component._properties[property_index];
                                    if (target._guid_value == guid)
                                        return false;
                                    target._guid_value = guid;
                                    target._is_override = true;
                                    return true;
                                });
                        });
                    }
                    break;
                }
                }
            }
            _edit_session.BindContent(context._content);
        }

        void ScriptComponentEditor::Refresh(ComponentEditorContext &context)
        {
        }
    }// namespace Editor
}// namespace Ailu
