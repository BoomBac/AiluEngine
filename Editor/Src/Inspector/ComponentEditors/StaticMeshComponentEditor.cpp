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

using namespace Ailu;
using namespace Ailu::UI;
using SceneManagement::SceneMgr;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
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

            void CreateMaterialPropWidget(UIElement *root, Render::ShaderPropertyInfo &prop, Render::Material *obj,
                                          Vector<MaterialPropertyBinding> &bindings, const std::function<void()> &on_changed)
            {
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
                    input->_on_content_changed += [property_id, obj, slider, on_changed](String content)
                    {
                        if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                        {
                            obj->SetFloat(property_id, opt.value());
                            on_changed();
                            slider->SetValue(opt.value(), false);
                        }
                    };
                    slider->_on_value_change += [property_id, obj, input, on_changed](f32 v) {
                        obj->SetFloat(property_id, v);
                        on_changed();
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
                    input->_on_content_changed += [property_id, obj, on_changed](String content)
                    {
                        if (auto opt = StringUtils::ParseFloat(content); opt.has_value())
                        {
                            obj->SetFloat(property_id, opt.value());
                            on_changed();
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
                    btn->OnMouseClick() += [property_id, obj, btn, on_changed](UIEvent &e)
                    {
                        auto *property = obj->GetShaderProperty(property_id);
                        if (property == nullptr)
                            return;
                        ShowEditorColorPicker(e._current_target, Color(property->GetValue<Vector4f>()),
                            std::format("ColorPicker_{}", property_id), [property_id, obj, btn, on_changed](Color color)
                        {
                            obj->SetVector(property_id, color);
                            on_changed();
                        });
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
                    dropdown->_on_object_asset_selected += [property_id, obj, on_changed](const Guid &, const Ref<Object> &selected)
                    {
                        obj->SetTexture(property_id, dynamic_cast<Render::Texture2D *>(selected.get()));
                        on_changed();
                    };
                    subscribe(nullptr, nullptr, nullptr, dropdown);
                }
            }

            void BuildMaterialSettings(UIElement *root, const Ref<Render::Material> &material,
                                       Vector<MaterialPropertyBinding> &bindings, const std::function<void(bool)> &on_changed)
            {
                if (root == nullptr || material == nullptr)
                    return;

                auto surface_dropdown = Editor::AddDropdownRow(root, "Surface Type",
                    Vector<String>{"Opaque", "Transparent", "Alpha Test"});
                surface_dropdown->SetSelectedIndex(static_cast<i32>(material->SurfaceType()));
                surface_dropdown->_on_selected_changed += [material, on_changed](i32 idx)
                {
                    material->SurfaceType(static_cast<Render::ESurfaceType>(idx));
                    on_changed(true);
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
                cull_dropdown->_on_selected_changed += [material, on_changed](i32 idx)
                {
                    material->SetCullMode(static_cast<Render::ECullMode>(idx));
                    on_changed(false);
                };
                const auto on_prop_changed = [on_changed]() { on_changed(false); };
                for (auto &prop : material->GetShaderProperty())
                    CreateMaterialPropWidget(root, *prop, material.get(), bindings, on_prop_changed);
            }
        }// namespace

        template<typename TComponent, typename TMesh>
        void BuildMeshComponentEditor(ComponentEditorContext &context, Vector<MaterialPropertyBinding> &bindings)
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
                dropdown->_on_object_asset_selected += [editor_context](const Guid &, const Ref<Object> &selected)
                {
                    auto *mesh_comp = editor_context.ResolveComponent<TComponent>();
                    if (mesh_comp == nullptr)
                        return;
                    mesh_comp->_p_mesh = selected == nullptr ? nullptr :
                        std::dynamic_pointer_cast<TMesh>(selected);
                    mesh_comp->_mesh_guid = selected == nullptr ? Guid::EmptyGuid() : AssetSystem::Get().GetAssetGuid(selected.get());
                    editor_context.MarkSceneDirty();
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
            const auto add_material_slot = [editor_context](u32 slot_index)
            {
                auto *mesh_comp = editor_context.ResolveComponent<TComponent>();
                if (mesh_comp == nullptr)
                    return;
                const Ref<Render::Material> default_material = Render::Material::s_standard_defered_lit.lock();
                if (mesh_comp->_p_mats.size() <= slot_index)
                    mesh_comp->_p_mats.resize(slot_index + 1u, default_material);
                else if (mesh_comp->_p_mats[slot_index] == nullptr)
                    mesh_comp->_p_mats[slot_index] = default_material;
                if (mesh_comp->_material_guids.size() <= slot_index)
                    mesh_comp->_material_guids.resize(slot_index + 1u, Guid::EmptyGuid());
                if (mesh_comp->_material_guids[slot_index].IsEmpty() && default_material != nullptr)
                    mesh_comp->_material_guids[slot_index] = AssetSystem::Get().GetAssetGuid(default_material.get());
                editor_context.MarkSceneDirty();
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
                    material_dropdown->_on_object_asset_selected += [editor_context, slot_index]
                        (const Guid &, const Ref<Object> &selected)
                    {
                        auto *mesh_comp = editor_context.ResolveComponent<TComponent>();
                        if (mesh_comp == nullptr)
                            return;
                        if (mesh_comp->_p_mats.size() <= slot_index)
                            mesh_comp->_p_mats.resize(slot_index + 1u);
                        mesh_comp->_p_mats[slot_index] = selected == nullptr ? nullptr :
                            std::dynamic_pointer_cast<Render::Material>(selected);
                        if (mesh_comp->_material_guids.size() <= slot_index)
                            mesh_comp->_material_guids.resize(slot_index + 1u, Guid::EmptyGuid());
                        mesh_comp->_material_guids[slot_index] = selected == nullptr ? Guid::EmptyGuid() :
                            AssetSystem::Get().GetAssetGuid(selected.get());
                        editor_context.MarkSceneDirty();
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
                    const auto on_changed = [selected_guid, can_mark_dirty, editor_context](bool request_rebuild)
                    {
                        if (can_mark_dirty)
                            AssetSystem::Get().Authoring().MarkModified(selected_guid);
                        if (request_rebuild)
                            editor_context.RequestRebuild();
                    };
                    BuildMaterialSettings(materials_content, editable, bindings, on_changed);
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
            if (context._component_info != nullptr &&
                context._component_info->_component_type == ECS::CSkeletonMesh::StaticComponentTypeId())
                BuildMeshComponentEditor<ECS::CSkeletonMesh, Render::SkeletonMesh>(context, _material_bindings);
            else
                BuildMeshComponentEditor<ECS::StaticMeshComponent, Render::Mesh>(context, _material_bindings);

            _cached_material = GetSelectedMaterial(context);
            _cached_shader = _cached_material != nullptr ? _cached_material->GetActiveShader() : nullptr;
        }

        void StaticMeshComponentEditor::Refresh(ComponentEditorContext &context)
        {
        }

        bool StaticMeshComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
        {
            Render::Material *material = GetSelectedMaterial(context);
            Render::Shader *shader = material != nullptr ? material->GetActiveShader() : nullptr;
            return material != _cached_material || shader != _cached_shader;
        }
    }// namespace Editor
}// namespace Ailu
