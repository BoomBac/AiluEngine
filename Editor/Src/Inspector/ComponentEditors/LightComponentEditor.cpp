#include "Inspector/ComponentEditors/LightComponentEditor.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Scene.h"
#include "Scene/Components/LightComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Color.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/UIFramework.h"

using namespace Ailu;
using namespace Ailu::UI;
using SceneManagement::SceneMgr;

namespace Ailu
{
    namespace Editor
    {

        void LightComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::LightComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            _cached_light_type = comp->_type;
            _cached_use_color_temperature = comp->_light._use_color_temperature;

            const ComponentEditorContext editor_context = context;
            auto items = Vector<String>{"Directional", "Point", "Spot", "Area"};
            auto light_type_dropdown = Editor::AddDropdownRow(context._content, "Type", items);
            light_type_dropdown->SetSelectedIndex(static_cast<i32>(comp->_type));
            light_type_dropdown->_on_selected_changed += [editor_context](i32 idx)
            {
                auto *light = editor_context.ResolveComponent<ECS::LightComponent>();
                if (light == nullptr)
                    return;
                light->_type = static_cast<ECS::ELightType>(idx);
                const auto unit = light->_light._intensity_unit;
                if (light->_type == ECS::ELightType::kDirectional)
                {
                    if (unit != ECS::ELightIntensityUnit::kLux &&
                        unit != ECS::ELightIntensityUnit::kWattPerSquareMeter &&
                        unit != ECS::ELightIntensityUnit::kUnitlessLegacy)
                        light->_light._intensity_unit = ECS::ELightIntensityUnit::kLux;
                }
                else if (unit == ECS::ELightIntensityUnit::kLux ||
                         unit == ECS::ELightIntensityUnit::kWattPerSquareMeter)
                    light->_light._intensity_unit = ECS::ELightIntensityUnit::kCandela;
                editor_context.MarkSceneDirty();
            };

            auto &light_data = comp->_light;
            Vector<String> intensity_units = comp->_type == ECS::ELightType::kDirectional
                ? Vector<String>{"Lux (lx)", "Radiant W/m2", "Legacy Unitless"}
                : Vector<String>{"Candela (cd)", "Lumen (lm)", "Radiant Watt", "Legacy Unitless"};
            auto intensity_unit = Editor::AddDropdownRow(context._content, "Intensity Unit", intensity_units);
            i32 selected_unit = 0;
            if (comp->_type == ECS::ELightType::kDirectional)
            {
                if (light_data._intensity_unit == ECS::ELightIntensityUnit::kWattPerSquareMeter)
                    selected_unit = 1;
                else if (light_data._intensity_unit == ECS::ELightIntensityUnit::kUnitlessLegacy)
                    selected_unit = 2;
            }
            else if (light_data._intensity_unit == ECS::ELightIntensityUnit::kLumen)
                selected_unit = 1;
            else if (light_data._intensity_unit == ECS::ELightIntensityUnit::kWatt)
                selected_unit = 2;
            else if (light_data._intensity_unit == ECS::ELightIntensityUnit::kUnitlessLegacy)
                selected_unit = 3;
            intensity_unit->SetSelectedIndex(selected_unit);
            intensity_unit->_on_selected_changed += [editor_context](i32 index)
            {
                auto *light = editor_context.ResolveComponent<ECS::LightComponent>();
                if (light == nullptr)
                    return;
                if (light->_type == ECS::ELightType::kDirectional)
                {
                    constexpr ECS::ELightIntensityUnit kUnits[] = {
                        ECS::ELightIntensityUnit::kLux, ECS::ELightIntensityUnit::kWattPerSquareMeter,
                        ECS::ELightIntensityUnit::kUnitlessLegacy};
                    if (index >= 0 && index < static_cast<i32>(std::size(kUnits)))
                        light->_light._intensity_unit = kUnits[index];
                }
                else
                {
                    constexpr ECS::ELightIntensityUnit kUnits[] = {
                        ECS::ELightIntensityUnit::kCandela, ECS::ELightIntensityUnit::kLumen,
                        ECS::ELightIntensityUnit::kWatt, ECS::ELightIntensityUnit::kUnitlessLegacy};
                    if (index >= 0 && index < static_cast<i32>(std::size(kUnits)))
                        light->_light._intensity_unit = kUnits[index];
                }
                editor_context.MarkSceneDirty();
            };

            Editor::AddFloatSliderRow(context._content, "Intensity", 0.0f, 100000.0f, light_data._intensity,
                                      [editor_context](f32 value)
            {
                if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                {
                    light->_light._intensity = value;
                    editor_context.MarkSceneDirty();
                }
            });

            {
                const Vector4f initial_color(comp->_light._light_color.r, comp->_light._light_color.g,
                                             comp->_light._light_color.b, 1.0f);
                auto btn = Editor::AddButtonRow(context._content, "Color", FormatColorButtonText(initial_color));
                UpdateEditorColorButton(btn, initial_color);
                const Weak<Button> weak_btn = std::static_pointer_cast<Button>(btn->SharedFromThis());
                btn->OnMouseClick() += [editor_context, weak_btn](UIEvent &e)
                {
                    auto *light = editor_context.ResolveComponent<ECS::LightComponent>();
                    if (light == nullptr)
                        return;
                    ShowEditorColorPicker(e._current_target,
                        Color(light->_light._light_color.r, light->_light._light_color.g, light->_light._light_color.b, 1.0f),
                        "LightColor", [editor_context, weak_btn](Color color)
                    {
                        auto *light = editor_context.ResolveComponent<ECS::LightComponent>();
                        if (light == nullptr)
                            return;
                        light->_light._light_color.r = color.r;
                        light->_light._light_color.g = color.g;
                        light->_light._light_color.b = color.b;
                        const Vector4f light_color(color.r, color.g, color.b, 1.0f);
                        if (const auto btn_locked = weak_btn.lock())
                        {
                            btn_locked->SetText(FormatColorButtonText(light_color));
                            UpdateEditorColorButton(btn_locked.get(), light_color);
                        }
                        editor_context.MarkSceneDirty();
                    });
                };
            }

            auto *use_temperature = Editor::AddCheckBoxRow(context._content, "Use Color Temperature",
                                                            light_data._use_color_temperature);
            use_temperature->_on_click += [editor_context](bool checked)
            {
                if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                {
                    light->_light._use_color_temperature = checked;
                    editor_context.MarkSceneDirty();
                }
            };
            if (light_data._use_color_temperature)
            {
                Editor::AddFloatSliderRow(context._content, "Temperature (K)", 1000.0f, 40000.0f,
                                          light_data._color_temperature_kelvin, [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._color_temperature_kelvin = std::clamp(value, 1000.0f, 40000.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            }

            auto *shadow_panel = context._content->AddChild<CollapsibleView>("Shadow");
            shadow_panel->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            shadow_panel->SetCollapsed(true);
            auto *shadow_content = static_cast<VerticalBox *>(shadow_panel->GetContent()->AddChild<VerticalBox>());
            shadow_content->SetPadding(Padding(2.0f, 2.0f, 2.0f, 2.0f));

            auto *cast_shadow = Editor::AddCheckBoxRow(shadow_content, "Cast Shadow", comp->_shadow._is_cast_shadow);
            cast_shadow->_on_click += [editor_context](bool checked)
            {
                if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                {
                    light->_shadow._is_cast_shadow = checked;
                    editor_context.MarkSceneDirty();
                }
            };

            auto &shadow_data = comp->_shadow;
            Editor::AddFloatSliderRow(shadow_content, "Constant Bias", 0.0f, 1.0f, shadow_data._constant_bias,
                                      [editor_context](f32 value)
            {
                if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                {
                    light->_shadow._constant_bias = value;
                    editor_context.MarkSceneDirty();
                }
            });
            Editor::AddFloatSliderRow(shadow_content, "Slope Bias", 0.0f, 1.0f, shadow_data._slope_bias,
                                      [editor_context](f32 value)
            {
                if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                {
                    light->_shadow._slope_bias = value;
                    editor_context.MarkSceneDirty();
                }
            });

            if (comp->_type == ECS::ELightType::kDirectional)
            {
                Editor::AddFloatSliderRow(context._content, "Angular Radius", 0.0f, 5.0f, light_data._angular_radius,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._angular_radius = value;
                        editor_context.MarkSceneDirty();
                    }
                })->Name("LightAngularRadius");
            }
            else if (comp->_type == ECS::ELightType::kArea)
            {
                static const Vector<String> kShapes = {"Rectangle", "Disc"};
                auto dropdown = Editor::AddDropdownRow(context._content, "Shape", kShapes);
                dropdown->SetSelectedIndex(static_cast<i32>(light_data._area_shape));
                dropdown->_on_selected_changed += [editor_context](i32 idx)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._area_shape = static_cast<ECS::EAreaLightShape>(std::clamp(idx, 0, 1));
                        editor_context.MarkSceneDirty();
                    }
                };
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._range = value;
                        editor_context.MarkSceneDirty();
                    }
                });
                Editor::AddCheckBoxRow(context._content, "TwoSide", light_data._is_two_side)->_on_click +=
                    [editor_context](bool checked)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._is_two_side = checked;
                        editor_context.MarkSceneDirty();
                    }
                };
                if (light_data._area_shape == ECS::EAreaLightShape::kRectangle)
                {
                    Editor::AddFloatInputRow(context._content, "Width", std::to_string(light_data._area_width),
                                             [editor_context](f32 value)
                    {
                        if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                        {
                            light->_light._area_width = value;
                            editor_context.MarkSceneDirty();
                        }
                    });
                    Editor::AddFloatInputRow(context._content, "Height", std::to_string(light_data._area_height),
                                             [editor_context](f32 value)
                    {
                        if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                        {
                            light->_light._area_height = value;
                            editor_context.MarkSceneDirty();
                        }
                    });
                }
                else
                {
                    Editor::AddFloatSliderRow(context._content, "Radius", 0.0f, 10.0f, light_data._area_disc_radius,
                                              [editor_context](f32 value)
                    {
                        if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                        {
                            light->_light._area_disc_radius = value;
                            editor_context.MarkSceneDirty();
                        }
                    });
                }
            }
            else if (comp->_type == ECS::ELightType::kSpot)
            {
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._range = value;
                        editor_context.MarkSceneDirty();
                    }
                });
                Editor::AddFloatSliderRow(context._content, "Inner Angle", 0.0f, 180.0f, light_data._spot_inner_angle,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._spot_inner_angle = std::min(value, light->_light._spot_outer_angle);
                        editor_context.MarkSceneDirty();
                    }
                });
                Editor::AddFloatSliderRow(context._content, "Outer Angle", 0.0f, 180.0f, light_data._spot_outer_angle,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._spot_outer_angle = std::max(value, light->_light._spot_inner_angle);
                        editor_context.MarkSceneDirty();
                    }
                });
            }
            else if (comp->_type == ECS::ELightType::kPoint)
            {
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._range = value;
                        editor_context.MarkSceneDirty();
                    }
                });
            }
            if (comp->_type == ECS::ELightType::kPoint || comp->_type == ECS::ELightType::kSpot)
            {
                Editor::AddFloatSliderRow(context._content, "Source Radius", 0.0f, 10.0f, light_data._source_radius,
                                          [editor_context](f32 value)
                {
                    if (auto *light = editor_context.ResolveComponent<ECS::LightComponent>(); light != nullptr)
                    {
                        light->_light._source_radius = value;
                        editor_context.MarkSceneDirty();
                    }
                })->Name("LightSourceRadius");
            }
        }

        void LightComponentEditor::Refresh(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::LightComponent>();
            if (comp == nullptr)
                return;
            _cached_light_type = comp->_type;
            _cached_use_color_temperature = comp->_light._use_color_temperature;
        }

        bool LightComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
        {
            auto *comp = context.GetComponent<ECS::LightComponent>();
            if (comp == nullptr)
                return false;
            return comp->_type != _cached_light_type ||
                   comp->_light._use_color_temperature != _cached_use_color_temperature;
        }
    }// namespace Editor
}// namespace Ailu
