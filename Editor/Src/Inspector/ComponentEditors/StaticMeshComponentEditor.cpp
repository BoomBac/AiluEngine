#include "Framework/Common/Log.h"
#include "Framework/Common/StringUtils.h"
#include "Render/Shader.h"
#include "Inspector/ComponentEditors/StaticMeshComponentEditor.h"
#include "Render/ShaderNameRegistry.h"
#include "Assets/AssetEditor.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "UI/ObjectAssetDropdown.h"
#include "Common/Selection.h"
#include "Framework/Common/AssetSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Scene/Components/MeshComponents.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/2D/Sprite.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/UIFramework.h"
#include "UI/TextRenderer.h"

#include <algorithm>
#include <any>
#include <cmath>
#include <format>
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
            template<typename TMesh>
            struct MeshSelectionState
            {
                Ref<TMesh> _mesh;
                Guid _guid = Guid::EmptyGuid();
            };

            struct MeshMaterialSlotsState
            {
                Vector<Ref<Render::Material>> _mats;
                Vector<Guid> _guids;
            };

            template<typename TValue, typename TRead, typename TWrite, typename TMutate>
            bool EditMaterialValue(ComponentEditSession &session, const ComponentEditorContext &context,
                                   const String &key, const String &label, bool continuous,
                                   const Ref<Render::Material> &material, const Guid &asset_guid, bool can_mark_dirty,
                                   TRead read, TWrite write, TMutate &&mutate)
            {
                if (material == nullptr || (context._is_current && !context._is_current()))
                    return false;
                TValue before = read(*material);
                if (!mutate(*material))
                    return false;
                TValue after = read(*material);
                if constexpr (kComparableComponentState<TValue>)
                {
                    if (before == after)
                        return false;
                }
                auto restore = [material, write, asset_guid, can_mark_dirty](
                    SceneManagement::Scene &, ECS::Entity, const std::any &state) -> bool
                {
                    const auto *value = std::any_cast<TValue>(&state);
                    if (material == nullptr || value == nullptr)
                        return false;
                    write(*material, *value);
                    if (can_mark_dirty)
                        AssetSystem::Get().Authoring().MarkModified(asset_guid);
                    return true;
                };
                const bool submitted = session.Submit(context, key, label, std::move(restore), std::any(std::move(before)),
                                                      std::any(std::move(after)), continuous, false);
                if (submitted && can_mark_dirty)
                    AssetSystem::Get().Authoring().MarkModified(asset_guid);
                return submitted;
            }

            class MaterialColorButton final : public Button
            {
            public:
                void Update(f32 dt) override
                {
                    Button::Update(dt);
                    auto *text = ChildAt(0)->As<Text>();
                    const String &full_text = GetTooltip();
                    const f32 text_width = TextRenderer::CalculateTextSize(full_text, text->FontSize(), TextRenderer::GetFont(text->FontRole())).x;
                    const String display_text = text_width <= GetContentRect().z ? full_text : String{};
                    if (GetText() != display_text)
                        SetText(display_text, false);
                }
            };

            Render::Material *GetSelectedMaterial(const ComponentEditorContext &context)
            {
                if (context._scene == nullptr || context._component_info == nullptr)
                    return nullptr;

                const u32 subindex = Selection::GetSelectedSubIndex(context._entity);
                if (context._component_info->_component_type == ECS::CSkeletonMesh::StaticComponentTypeId())
                {
                    auto *component = context.GetComponent<ECS::CSkeletonMesh>();
                    return component != nullptr && subindex < component->_p_mats.size() ? component->_p_mats[subindex].get() : nullptr;
                }

                auto *component = context.GetComponent<ECS::StaticMeshComponent>();
                return component != nullptr && subindex < component->_p_mats.size() ? component->_p_mats[subindex].get() : nullptr;
            }
            void RefreshMaterialProperty(Render::Material *material, Render::ShaderPropertyId property_id,
                                         InputBlock *input, Slider *slider, Button *color_button,
                                         ObjectAssetDropdown *texture_dropdown)
            {
                if (material == nullptr)
                    return;
                auto *property = material->GetShaderProperty(property_id);
                if (property == nullptr)
                    return;

                if (property->_type == Render::EShaderPropertyType::kFloat ||
                    property->_type == Render::EShaderPropertyType::kRange)
                {
                    const f32 value = property->GetValue<f32>();
                    if (slider != nullptr)
                    {
                        slider->_range = {property->_default_value.x, property->_default_value.y};
                        slider->SetValue(value, false);
                    }
                    if (input != nullptr)
                        input->SetContent(std::format("{:.2f}", value), false);
                }
                else if (property->_type == Render::EShaderPropertyType::kColor)
                {
                    const Vector4f color = property->GetValue<Vector4f>();
                    if (color_button != nullptr)
                    {
                        color_button->SetText(FormatColorButtonText(color, true), false);
                        UpdateEditorColorButton(color_button, color);
                    }
                }
                else if (property->_type == Render::EShaderPropertyType::kTexture2D && texture_dropdown != nullptr)
                {
                    auto *texture = reinterpret_cast<Render::Texture *>(property->_value_ptr);
                    const Guid guid = texture == nullptr ? Guid::EmptyGuid() : AssetSystem::Get().GetAssetGuid(texture);
                    texture_dropdown->SetSelectedGuid(guid, false);
                    texture_dropdown->SetUnregisteredSelectionLabel(texture != nullptr && guid.IsEmpty()
                        ? std::format("Runtime: {}", texture->Name()) : String{});
                }
            }

            void CreateMaterialPropWidget(UIElement *root, Render::ShaderPropertyInfo &prop,
                                          const Ref<Render::Material> &material, const Guid &asset_guid,
                                          bool can_mark_dirty, u32 slot_index, ComponentEditSession &session,
                                          const ComponentEditorContext &context,
                                          Vector<MaterialPropertyBinding> &bindings)
            {
                Render::Material *obj = material.get();
                HorizontalBox *value_box = nullptr;
                Editor::AddPropertyRow(root, prop._prop_name, &value_box);
                const String value_name = prop._value_name;
                const Render::ShaderPropertyId property_id = prop._property_id == Render::kInvalidShaderPropertyId ?
                    Render::ShaderPropertyRegistry::Get().Intern(value_name) : prop._property_id;
                auto subscribe = [&bindings, obj, property_id](InputBlock *input, Slider *slider, Button *color_button,
                                                                ObjectAssetDropdown *texture_dropdown)
                {
                    auto &binding = bindings.emplace_back();
                    binding._material = obj;
                    binding._snapshot = std::dynamic_pointer_cast<Render::Material>(obj->SharedFromThis());
                    binding._property_id = property_id;
                    binding._input = input;
                    binding._slider = slider;
                    binding._color_button = color_button;
                    binding._texture_dropdown = texture_dropdown;
                    binding._subscription = obj->_on_property_changed.Subscribe(property_id,
                        [obj, property_id, input, slider, color_button, texture_dropdown]
                    {
                        RefreshMaterialProperty(obj, property_id, input, slider, color_button, texture_dropdown);
                    });
                    RefreshMaterialProperty(obj, property_id, input, slider, color_button, texture_dropdown);
                };
                const auto read_float = [property_id](const Render::Material &m) -> f32
                {
                    const auto *property = const_cast<Render::Material &>(m).GetShaderProperty(property_id);
                    return property != nullptr ? property->GetValue<f32>() : 0.0f;
                };
                const auto write_float = [property_id](Render::Material &m, const f32 &value)
                {
                    m.SetFloat(property_id, value);
                };

                if (prop._type == Render::EShaderPropertyType::kRange)
                {
                    auto slider = value_box->AddChild<Slider>();
                    slider->GetSlotAs<LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(EAlignment::kRight)
                            .SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).FillRate(3.0f);
                    slider->_range = {prop._default_value[0], prop._default_value[1]};
                    slider->SetValue(prop.GetValue<f32>());
                    auto input = value_box->AddChild<InputBlock>();
                    input->GetSlotAs<LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(EAlignment::kRight)
                            .SizePolicy(ESizePolicy::kFixed, ESizePolicy::kAuto).Size({kPropNumberWidth, 0.0f});
                    input->SetContent(std::format("{:.2f}", prop.GetValue<f32>()));
                    const String key = std::format("material:{}:{}:value", slot_index, property_id);
                    input->_on_content_changed += [property_id, material, asset_guid, can_mark_dirty, key,
                                                    prop_name = prop._prop_name, session = &session, context,
                                                    slider, read_float, write_float](String content)
                    {
                        if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                        {
                            const f32 raw = opt.value();
                            const bool edited = EditMaterialValue<f32>(*session, context, key, prop_name, true,
                                material, asset_guid, can_mark_dirty, read_float, write_float,
                                [property_id, raw](Render::Material &m) -> bool
                                {
                                    auto *property = m.GetShaderProperty(property_id);
                                    if (property == nullptr)
                                        return false;
                                    const f32 next = std::clamp(raw, property->_default_value.x, property->_default_value.y);
                                    if (property->GetValue<f32>() == next)
                                        return false;
                                    m.SetFloat(property_id, next);
                                    return true;
                                });
                            if (edited)
                                slider->SetValue(raw, false);
                        }
                    };
                    slider->_on_value_change += [property_id, material, asset_guid, can_mark_dirty, key,
                                                prop_name = prop._prop_name, session = &session, context,
                                                input, read_float, write_float](f32 v)
                    {
                        const bool edited = EditMaterialValue<f32>(*session, context, key, prop_name, true,
                            material, asset_guid, can_mark_dirty, read_float, write_float,
                            [property_id, v](Render::Material &m) -> bool
                            {
                                auto *property = m.GetShaderProperty(property_id);
                                if (property == nullptr)
                                    return false;
                                const f32 next = std::clamp(v, property->_default_value.x, property->_default_value.y);
                                if (property->GetValue<f32>() == next)
                                    return false;
                                m.SetFloat(property_id, next);
                                return true;
                            });
                        if (edited)
                            input->SetContent(std::format("{:.2f}", v), false);
                    };
                    subscribe(input, slider, nullptr, nullptr);
                }
                else if (prop._type == Render::EShaderPropertyType::kFloat)
                {
                    auto input = value_box->AddChild<InputBlock>();
                    input->GetSlotAs<LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(EAlignment::kRight)
                            .SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).FillRate(1.0f);
                    input->SetContent(std::format("{:.2f}", prop.GetValue<f32>()));
                    const String key = std::format("material:{}:{}:value", slot_index, property_id);
                    input->_on_content_changed += [property_id, material, asset_guid, can_mark_dirty, key,
                                                    prop_name = prop._prop_name, session = &session, context,
                                                    read_float, write_float](String content)
                    {
                        if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                        {
                            const f32 raw = opt.value();
                            if (!std::isfinite(raw))
                                return;
                            EditMaterialValue<f32>(*session, context, key, prop_name, true,
                                material, asset_guid, can_mark_dirty, read_float, write_float,
                                [property_id, raw](Render::Material &m) -> bool
                                {
                                    auto *property = m.GetShaderProperty(property_id);
                                    if (property == nullptr || property->GetValue<f32>() == raw)
                                        return false;
                                    m.SetFloat(property_id, raw);
                                    return true;
                                });
                        }
                    };
                    subscribe(input, nullptr, nullptr, nullptr);
                }
                else if (prop._type == Render::EShaderPropertyType::kColor)
                {
                    auto btn = value_box->AddChild<MaterialColorButton>();
                    btn->GetSlotAs<LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(EAlignment::kRight)
                            .SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).FillRate(1.0f);
                    UpdateEditorColorButton(btn, prop.GetValue<Vector4f>());
                    btn->SetText(FormatColorButtonText(prop.GetValue<Vector4f>(), true));
                    const String key = std::format("material:{}:{}:value", slot_index, property_id);
                    btn->OnMouseClick() += [property_id, material, asset_guid, can_mark_dirty, key,
                                            prop_name = prop._prop_name, session = &session, context](UIEvent &e)
                    {
                        if (context._is_current && !context._is_current())
                            return;
                        auto *property = material->GetShaderProperty(property_id);
                        if (property == nullptr)
                            return;
                        ShowEditorColorPicker(e._current_target, Color(property->GetValue<Vector4f>()),
                            std::format("ColorPicker_{}", property_id),
                            [property_id, material, asset_guid, can_mark_dirty, key, prop_name, session, context](Color color)
                        {
                            if (context._is_current && !context._is_current())
                                return;
                            const Vector4f next(color);
                            EditMaterialValue<Vector4f>(*session, context, key, prop_name, true,
                                material, asset_guid, can_mark_dirty,
                                [property_id](const Render::Material &m) -> Vector4f
                                {
                                    const auto *p = const_cast<Render::Material &>(m).GetShaderProperty(property_id);
                                    return p != nullptr ? p->GetValue<Vector4f>() : Vector4f::kZero;
                                },
                                [property_id](Render::Material &m, const Vector4f &value) { m.SetVector(property_id, value); },
                                [property_id, next](Render::Material &m) -> bool
                                {
                                    auto *p = m.GetShaderProperty(property_id);
                                    if (p == nullptr || p->GetValue<Vector4f>() == next)
                                        return false;
                                    m.SetVector(property_id, next);
                                    return true;
                                });
                        }, session->MakeFinishCallback());
                    };
                    subscribe(nullptr, nullptr, btn, nullptr);
                }
                else if (prop._type == Render::EShaderPropertyType::kTexture2D)
                {
                    auto *dropdown = value_box->AddChild<ObjectAssetDropdown>(Render::Texture2D::StaticType());
                    dropdown->GetSlotAs<LinearSlot>().Margin(kPropInnerMargin).CrossAlignment(EAlignment::kRight)
                        .SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto).FillRate(1.0f);
                    auto *texture = reinterpret_cast<Render::Texture *>(prop._value_ptr);
                    if (texture != nullptr)
                        dropdown->SetSelectedGuid(AssetSystem::Get().GetAssetGuid(texture));
                    if (texture != nullptr && AssetSystem::Get().GetAssetGuid(texture).IsEmpty())
                        dropdown->SetUnregisteredSelectionLabel(std::format("Runtime: {}", texture->Name()));
                    const String key = std::format("material:{}:{}:value", slot_index, property_id);
                    const auto read_texture = [property_id](const Render::Material &m) -> Ref<Render::Texture>
                    {
                        const auto *p = const_cast<Render::Material &>(m).GetShaderProperty(property_id);
                        if (p == nullptr) return nullptr;
                        auto *texture = reinterpret_cast<Render::Texture *>(p->_value_ptr);
                        return texture != nullptr ? std::dynamic_pointer_cast<Render::Texture>(texture->SharedFromThis()) : nullptr;
                    };
                    dropdown->_on_object_asset_selected += [property_id, material, asset_guid, can_mark_dirty, key,
                                                             prop_name = prop._prop_name, session = &session, context,
                                                             read_texture](const Guid &, const Ref<Object> &selected)
                    {
                        if (context._is_current && !context._is_current())
                            return;
                        const Ref<Render::Texture> next_texture = std::dynamic_pointer_cast<Render::Texture>(selected);
                        EditMaterialValue<Ref<Render::Texture>>(*session, context, key, prop_name, false,
                            material, asset_guid, can_mark_dirty, read_texture,
                            [property_id](Render::Material &m, const Ref<Render::Texture> &value)
                            {
                                m.SetTexture(property_id, value.get());
                            },
                            [property_id, next_texture](Render::Material &m) -> bool
                            {
                                auto *p = m.GetShaderProperty(property_id);
                                if (p == nullptr)
                                    return false;
                                auto *current = reinterpret_cast<Render::Texture *>(p->_value_ptr);
                                if (current == next_texture.get())
                                    return false;
                                m.SetTexture(property_id, next_texture.get());
                                return true;
                            });
                    };
                    subscribe(nullptr, nullptr, nullptr, dropdown);
                }
            }

            void BuildMaterialSettings(UIElement *root, const Ref<Render::Material> &material, const Guid &asset_guid,
                                       bool can_mark_dirty, u32 slot_index, ComponentEditSession &session,
                                       const ComponentEditorContext &context,
                                       Vector<MaterialPropertyBinding> &bindings)
            {
                if (root == nullptr || material == nullptr)
                    return;

                auto surface_dropdown = Editor::AddDropdownRow(root, "Surface Type",
                    Vector<String>{"Opaque", "Transparent", "Alpha Test"});
                surface_dropdown->SetSelectedIndex(static_cast<i32>(material->SurfaceType()));
                const String surface_key = std::format("material:{}:surface", slot_index);
                surface_dropdown->_on_selected_changed += [material, asset_guid, can_mark_dirty, surface_key,
                                                           session = &session, context](i32 idx)
                {
                    if (idx < 0 || idx > 2)
                        return;
                    const auto next = static_cast<Render::ESurfaceType>(idx);
                    const bool edited = EditMaterialValue<Render::ESurfaceType>(*session, context, surface_key,
                        "Surface Type", false, material, asset_guid, can_mark_dirty,
                        [](const Render::Material &m) -> Render::ESurfaceType { return m.SurfaceType(); },
                        [](Render::Material &m, const Render::ESurfaceType &value) { m.SurfaceType(value); },
                        [next](Render::Material &m) -> bool
                        {
                            if (m.SurfaceType() == next)
                                return false;
                            m.SurfaceType(next);
                            return true;
                        });
                    if (edited)
                        context.RequestRebuild();
                };
                auto &surface_binding = bindings.emplace_back();
                surface_binding._material = material.get();
                surface_binding._snapshot = material;
                surface_binding._property_id = Render::Material::SurfacePropertyId();
                surface_binding._dropdown = surface_dropdown;
                surface_binding._subscription = material->_on_property_changed.Subscribe(
                    surface_binding._property_id, [material, surface_dropdown]
                {
                    const i32 surface_index = static_cast<i32>(material->SurfaceType());
                    if (surface_dropdown->GetSelectedIndex() != surface_index)
                        surface_dropdown->SetSelectedIndex(surface_index, false);
                });

                auto cull_dropdown = Editor::AddDropdownRow(root, "Cull Mode", Vector<String>{"Off", "Front", "Back"});
                cull_dropdown->SetSelectedIndex(static_cast<i32>(material->GetCullMode()));
                const String cull_key = std::format("material:{}:cull", slot_index);
                cull_dropdown->_on_selected_changed += [material, asset_guid, can_mark_dirty, cull_key,
                                                        session = &session, context](i32 idx)
                {
                    if (idx < 0 || idx > 2)
                        return;
                    const auto next = static_cast<Render::ECullMode>(idx);
                    EditMaterialValue<Render::ECullMode>(*session, context, cull_key, "Cull Mode", false,
                        material, asset_guid, can_mark_dirty,
                        [](const Render::Material &m) -> Render::ECullMode { return m.GetCullMode(); },
                        [](Render::Material &m, const Render::ECullMode &value) { m.SetCullMode(value); },
                        [next](Render::Material &m) -> bool
                        {
                            if (m.GetCullMode() == next)
                                return false;
                            m.SetCullMode(next);
                            return true;
                        });
                };
                auto &cull_binding = bindings.emplace_back();
                cull_binding._material = material.get();
                cull_binding._snapshot = material;
                cull_binding._property_id = Render::kInvalidShaderPropertyId;
                cull_binding._dropdown = cull_dropdown;
                for (auto &prop : material->GetShaderProperty())
                    CreateMaterialPropWidget(root, *prop, material, asset_guid, can_mark_dirty, slot_index,
                                             session, context, bindings);
            }
        }// namespace

        template<typename TComponent, typename TMesh>
        void BuildMeshComponentEditor(ComponentEditorContext &context, Vector<MaterialPropertyBinding> &bindings,
                                      ComponentEditSession &session)
        {
            auto *comp = context.GetComponent<TComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;
            const ComponentEditorContext editor_context = context;

            {
                const Guid mesh_guid = comp->_mesh_guid.IsEmpty()
                    ? AssetSystem::Get().GetAssetGuid(comp->_p_mesh.get()) : comp->_mesh_guid;
                auto *dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Mesh", TMesh::StaticType(),
                                                                    mesh_guid);
                if (comp->_p_mesh != nullptr && mesh_guid.IsEmpty())
                {
                    const auto *tag = context.Registry().GetComponent<ECS::TagComponent>(context._entity);
                    dropdown->SetUnregisteredSelectionLabel(tag != nullptr
                        ? std::format("Runtime: {}", tag->_name)
                        : std::format("Runtime: {}", comp->_p_mesh->Name()));
                }
                dropdown->_on_object_asset_selected += [editor_context, session = &session](const Guid &, const Ref<Object> &selected)
                {
                    const Ref<TMesh> selected_mesh = selected == nullptr ? nullptr : std::dynamic_pointer_cast<TMesh>(selected);
                    const Guid selected_guid = selected == nullptr ? Guid::EmptyGuid() : AssetSystem::Get().GetAssetGuid(selected.get());
                    const bool edited = ApplyComponentEdit<TComponent, MeshSelectionState<TMesh>>(
                        *session, editor_context, "mesh", "Mesh", false,
                        [](const TComponent &c) -> MeshSelectionState<TMesh> { return {c._p_mesh, c._mesh_guid}; },
                        [](TComponent &c, const MeshSelectionState<TMesh> &state)
                        {
                            c._p_mesh = state._mesh;
                            c._mesh_guid = state._guid;
                        },
                        [selected_mesh, selected_guid](TComponent &c) -> bool
                        {
                            if (c._p_mesh == selected_mesh && c._mesh_guid == selected_guid)
                                return false;
                            c._p_mesh = selected_mesh;
                            c._mesh_guid = selected_guid;
                            return true;
                        });
                    if (edited)
                        editor_context.RequestRebuild();
                };
            }

            auto *materials_view = context._content->AddChild<CollapsibleView>("Materials");
            materials_view->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            auto *materials_content = static_cast<VerticalBox *>(materials_view->GetContent()->AddChild<VerticalBox>());
            materials_content->SetPadding(Padding(2.0f, 2.0f, 2.0f, 2.0f));

            const u32 mesh_slot_count = comp->_p_mesh != nullptr ? comp->_p_mesh->SubmeshCount() : 0u;
            const u32 material_slot_count = std::max(mesh_slot_count,
                static_cast<u32>(std::max(comp->_p_mats.size(), comp->_material_guids.size())));
            const auto add_material_slot = [editor_context, session = &session](u32 slot_index)
            {
                const bool edited = ApplyComponentEdit<TComponent, MeshMaterialSlotsState>(
                    *session, editor_context, std::format("add_material_slot:{}", slot_index), "Add Material Slot", false,
                    [](const TComponent &c) -> MeshMaterialSlotsState { return {c._p_mats, c._material_guids}; },
                    [](TComponent &c, const MeshMaterialSlotsState &state)
                    {
                        c._p_mats = state._mats;
                        c._material_guids = state._guids;
                    },
                    [slot_index](TComponent &c) -> bool
                    {
                        const Ref<Render::Material> default_material = Render::Material::s_standard_defered_lit.lock();
                        bool changed = false;
                        if (c._p_mats.size() <= slot_index)
                        {
                            c._p_mats.resize(slot_index + 1u, default_material);
                            changed = true;
                        }
                        else if (c._p_mats[slot_index] == nullptr)
                        {
                            c._p_mats[slot_index] = default_material;
                            changed = true;
                        }
                        if (c._material_guids.size() <= slot_index)
                        {
                            c._material_guids.resize(slot_index + 1u, Guid::EmptyGuid());
                            changed = true;
                        }
                        if (c._material_guids[slot_index].IsEmpty() && default_material != nullptr)
                        {
                            c._material_guids[slot_index] = AssetSystem::Get().GetAssetGuid(default_material.get());
                            changed = true;
                        }
                        return changed;
                    });
                if (edited)
                    editor_context.RequestRebuild();
            };

            if (material_slot_count == 0u)
            {
                auto *add_button = Editor::AddButtonRow(materials_content, "Material", "Add");
                add_button->OnMouseClick() += [add_material_slot](UIEvent &e)
                {
                    add_material_slot(0u);
                    e._is_handled = true;
                };
            }
            else
            {
                for (u32 slot_index = 0u; slot_index < material_slot_count; ++slot_index)
                {
                    if (slot_index >= comp->_p_mats.size())
                    {
                        auto *add_button = Editor::AddButtonRow(materials_content,
                            std::format("Material[{}]", slot_index), "Add");
                        add_button->OnMouseClick() += [add_material_slot, slot_index](UIEvent &e)
                        {
                            add_material_slot(slot_index);
                            e._is_handled = true;
                        };
                        continue;
                    }

                    auto material = comp->_p_mats[slot_index];
                    const Guid selected_guid = slot_index < comp->_material_guids.size() &&
                            !comp->_material_guids[slot_index].IsEmpty()
                        ? comp->_material_guids[slot_index] : AssetSystem::Get().GetAssetGuid(material.get());
                    auto *material_dropdown = Editor::AddObjectAssetDropdownRow(materials_content,
                        std::format("Material[{}]", slot_index), Render::Material::StaticType(), selected_guid);
                    if (material != nullptr && selected_guid.IsEmpty())
                        material_dropdown->SetUnregisteredSelectionLabel(
                            std::format("Runtime: {}", material->Name()));
                    material_dropdown->_on_object_asset_selected += [editor_context, session = &session, slot_index]
                        (const Guid &, const Ref<Object> &selected)
                    {
                        const Ref<Render::Material> selected_material = selected == nullptr ? nullptr :
                            std::dynamic_pointer_cast<Render::Material>(selected);
                        const Guid selected_asset_guid = selected == nullptr ? Guid::EmptyGuid() :
                            AssetSystem::Get().GetAssetGuid(selected.get());
                        const bool edited = ApplyComponentEdit<TComponent, MeshMaterialSlotsState>(
                            *session, editor_context, std::format("material_slot:{}", slot_index), "Material", false,
                            [](const TComponent &c) -> MeshMaterialSlotsState { return {c._p_mats, c._material_guids}; },
                            [](TComponent &c, const MeshMaterialSlotsState &state)
                            {
                                c._p_mats = state._mats;
                                c._material_guids = state._guids;
                            },
                            [slot_index, selected_material, selected_asset_guid](TComponent &c) -> bool
                            {
                                if (c._p_mats.size() <= slot_index)
                                    c._p_mats.resize(slot_index + 1u);
                                if (c._material_guids.size() <= slot_index)
                                    c._material_guids.resize(slot_index + 1u, Guid::EmptyGuid());
                                if (c._p_mats[slot_index] == selected_material &&
                                    c._material_guids[slot_index] == selected_asset_guid)
                                    return false;
                                c._p_mats[slot_index] = selected_material;
                                c._material_guids[slot_index] = selected_asset_guid;
                                return true;
                            });
                        if (edited)
                            editor_context.RequestRebuild();
                    };
                    const auto asset_snapshot = selected_guid.IsEmpty()
                        ? nullptr
                        : AssetSystem::Get().GetHandle<Render::Material>(selected_guid).ResolveMutableSnapshot();
                    const bool is_runtime_instance = selected_guid.IsEmpty()
                        || (SceneMgr::Get().IsPlaying() && material != nullptr && asset_snapshot != nullptr && material != asset_snapshot);
                    auto editable = (!is_runtime_instance && asset_snapshot != nullptr) ? asset_snapshot : material;
                    if (!is_runtime_instance && asset_snapshot != nullptr && material != asset_snapshot)
                        comp->_p_mats[slot_index] = asset_snapshot;
                    const bool can_mark_dirty = !is_runtime_instance && editable != nullptr && AssetSystem::Get().Authoring().CanEdit(selected_guid);
                    BuildMaterialSettings(materials_content, editable, selected_guid, can_mark_dirty, slot_index,
                                          session, editor_context, bindings);
                }
            }
        }

        StaticMeshComponentEditor::~StaticMeshComponentEditor()
        {
            ClearMaterialBindings();
        }

        void StaticMeshComponentEditor::ClearMaterialBindings()
        {
            for (const auto &binding : _material_bindings)
            {
                if (binding._material != nullptr && binding._subscription != 0u)
                    binding._material->_on_property_changed.Unsubscribe(binding._subscription);
            }
            _material_bindings.clear();
        }

        void StaticMeshComponentEditor::Build(ComponentEditorContext &context)
        {
            ClearMaterialBindings();
            _edit_session.Begin(context);
            if (context._component_info != nullptr &&
                context._component_info->_component_type == ECS::CSkeletonMesh::StaticComponentTypeId())
                BuildMeshComponentEditor<ECS::CSkeletonMesh, Render::SkeletonMesh>(context, _material_bindings, _edit_session);
            else
                BuildMeshComponentEditor<ECS::StaticMeshComponent, Render::Mesh>(context, _material_bindings, _edit_session);
            _edit_session.BindContent(context._content);

            _cached_material = GetSelectedMaterial(context);
            _cached_shader = _cached_material != nullptr ? _cached_material->GetActiveShader() : nullptr;
        }

        void StaticMeshComponentEditor::Refresh(ComponentEditorContext &context)
        {
            for (const auto &binding : _material_bindings)
            {
                if (binding._property_id == Render::kInvalidShaderPropertyId && binding._dropdown != nullptr &&
                    binding._snapshot != nullptr)
                {
                    const i32 cull_index = static_cast<i32>(binding._snapshot->GetCullMode());
                    if (binding._dropdown->GetSelectedIndex() != cull_index)
                        binding._dropdown->SetSelectedIndex(cull_index, false);
                }
            }
        }

        bool StaticMeshComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
        {
            Render::Material *material = GetSelectedMaterial(context);
            Render::Shader *shader = material != nullptr ? material->GetActiveShader() : nullptr;
            return material != _cached_material || shader != _cached_shader;
        }
    }// namespace Editor
}// namespace Ailu
