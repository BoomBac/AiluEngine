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
#include "UI/ObjectAssetDropdown.h"
#include "Render/Texture.h"
#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetEditor.h"

#include <algorithm>
#include <cmath>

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

            _edit_session.Begin(context);
            _cached_light_type = comp->_type;
            _cached_use_color_temperature = comp->_light._use_color_temperature;

            const ComponentEditorContext editor_context = context;
            auto items = Vector<String>{"Directional", "Point", "Spot", "Area"};
            auto light_type_dropdown = Editor::AddDropdownRow(context._content, "Type", items);
            light_type_dropdown->SetSelectedIndex(static_cast<i32>(comp->_type));
            light_type_dropdown->_on_selected_changed += [this, editor_context](i32 idx)
            {
                if (idx < 0 || idx > 3)
                    return;
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "light_type", "Type", false,
                    [idx](ECS::LightComponent &light) -> bool
                    {
                        const auto next_type = static_cast<ECS::ELightType>(idx);
                        const auto before_type = light._type;
                        const auto before_unit = light._light._intensity_unit;
                        light._type = next_type;
                        const auto unit = light._light._intensity_unit;
                        if (light._type == ECS::ELightType::kDirectional)
                        {
                            if (unit != ECS::ELightIntensityUnit::kLux &&
                                unit != ECS::ELightIntensityUnit::kWattPerSquareMeter &&
                                unit != ECS::ELightIntensityUnit::kUnitlessLegacy)
                                light._light._intensity_unit = ECS::ELightIntensityUnit::kLux;
                        }
                        else if (unit == ECS::ELightIntensityUnit::kLux ||
                                 unit == ECS::ELightIntensityUnit::kWattPerSquareMeter)
                            light._light._intensity_unit = ECS::ELightIntensityUnit::kCandela;
                        return light._type != before_type || light._light._intensity_unit != before_unit;
                    });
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
            intensity_unit->_on_selected_changed += [this, editor_context](i32 index)
            {
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "intensity_unit", "Intensity Unit", false,
                    [index](ECS::LightComponent &light) -> bool
                    {
                        const auto before = light._light._intensity_unit;
                        if (light._type == ECS::ELightType::kDirectional)
                        {
                            constexpr ECS::ELightIntensityUnit kUnits[] = {
                                ECS::ELightIntensityUnit::kLux, ECS::ELightIntensityUnit::kWattPerSquareMeter,
                                ECS::ELightIntensityUnit::kUnitlessLegacy};
                            if (index >= 0 && index < static_cast<i32>(std::size(kUnits)))
                                light._light._intensity_unit = kUnits[index];
                        }
                        else
                        {
                            constexpr ECS::ELightIntensityUnit kUnits[] = {
                                ECS::ELightIntensityUnit::kCandela, ECS::ELightIntensityUnit::kLumen,
                                ECS::ELightIntensityUnit::kWatt, ECS::ELightIntensityUnit::kUnitlessLegacy};
                            if (index >= 0 && index < static_cast<i32>(std::size(kUnits)))
                                light._light._intensity_unit = kUnits[index];
                        }
                        return light._light._intensity_unit != before;
                    });
            };

            Editor::AddFloatSliderRow(context._content, "Intensity", 0.0f, 100000.0f, light_data._intensity,
                                      [this, editor_context](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "intensity", "Intensity", true,
                    [value](ECS::LightComponent &light) -> bool
                    {
                        if (light._light._intensity == value)
                            return false;
                        light._light._intensity = value;
                        return true;
                    });
            });

            {
                const Vector4f initial_color(comp->_light._light_color.r, comp->_light._light_color.g,
                                             comp->_light._light_color.b, 1.0f);
                auto btn = Editor::AddButtonRow(context._content, "Color", FormatColorButtonText(initial_color));
                UpdateEditorColorButton(btn, initial_color);
                const Weak<Button> weak_btn = std::static_pointer_cast<Button>(btn->SharedFromThis());
                btn->OnMouseClick() += [this, editor_context, weak_btn](UIEvent &e)
                {
                    auto *light = editor_context.ResolveComponent<ECS::LightComponent>();
                    if (light == nullptr)
                        return;
                    ShowEditorColorPicker(e._current_target,
                        Color(light->_light._light_color.r, light->_light._light_color.g, light->_light._light_color.b, 1.0f),
                        "LightColor", [this, editor_context, weak_btn](Color color)
                    {
                        if (editor_context._is_current && !editor_context._is_current())
                            return;
                        const bool edited = EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                            "color", "Color", true, [color](ECS::LightComponent &light) -> bool
                            {
                                if (light._light._light_color.r == color.r && light._light._light_color.g == color.g &&
                                    light._light._light_color.b == color.b)
                                    return false;
                                light._light._light_color.r = color.r;
                                light._light._light_color.g = color.g;
                                light._light._light_color.b = color.b;
                                return true;
                            });
                        if (edited)
                        {
                            const Vector4f light_color(color.r, color.g, color.b, 1.0f);
                            if (const auto btn_locked = weak_btn.lock())
                            {
                                btn_locked->SetText(FormatColorButtonText(light_color));
                                UpdateEditorColorButton(btn_locked.get(), light_color);
                            }
                        }
                    }, _edit_session.MakeFinishCallback());
                };
            }

            auto *use_temperature = Editor::AddCheckBoxRow(context._content, "Use Color Temperature",
                                                            light_data._use_color_temperature);
            use_temperature->_on_click += [this, editor_context](bool checked)
            {
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                    "use_color_temperature", "Use Color Temperature", false, [checked](ECS::LightComponent &light) -> bool
                    {
                        if (light._light._use_color_temperature == checked)
                            return false;
                        light._light._use_color_temperature = checked;
                        return true;
                    });
            };
            if (light_data._use_color_temperature)
            {
                Editor::AddFloatSliderRow(context._content, "Temperature (K)", 1000.0f, 40000.0f,
                                          light_data._color_temperature_kelvin, [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    value = std::clamp(value, 1000.0f, 40000.0f);
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "color_temperature_kelvin", "Temperature (K)", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._color_temperature_kelvin == value)
                                return false;
                            light._light._color_temperature_kelvin = value;
                            return true;
                        });
                });
            }

            auto *shadow_panel = context._content->AddChild<CollapsibleView>("Shadow");
            shadow_panel->GetSlotAs<LinearSlot>().SizePolicy(ESizePolicy::kFill, ESizePolicy::kAuto);
            shadow_panel->SetCollapsed(true);
            auto *shadow_content = static_cast<VerticalBox *>(shadow_panel->GetContent()->AddChild<VerticalBox>());
            shadow_content->SetPadding(Padding(2.0f, 2.0f, 2.0f, 2.0f));

            auto *cast_shadow = Editor::AddCheckBoxRow(shadow_content, "Cast Shadow", comp->_shadow._is_cast_shadow);
            cast_shadow->_on_click += [this, editor_context](bool checked)
            {
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                    "cast_shadow", "Cast Shadow", false, [checked](ECS::LightComponent &light) -> bool
                    {
                        if (light._shadow._is_cast_shadow == checked)
                            return false;
                        light._shadow._is_cast_shadow = checked;
                        return true;
                    });
            };

            auto &shadow_data = comp->_shadow;
            Editor::AddFloatSliderRow(shadow_content, "Constant Bias", 0.0f, 1.0f, shadow_data._constant_bias,
                                      [this, editor_context](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                    "constant_bias", "Constant Bias", true, [value](ECS::LightComponent &light) -> bool
                    {
                        if (light._shadow._constant_bias == value)
                            return false;
                        light._shadow._constant_bias = value;
                        return true;
                    });
            });
            Editor::AddFloatSliderRow(shadow_content, "Slope Bias", 0.0f, 1.0f, shadow_data._slope_bias,
                                      [this, editor_context](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                    "slope_bias", "Slope Bias", true, [value](ECS::LightComponent &light) -> bool
                    {
                        if (light._shadow._slope_bias == value)
                            return false;
                        light._shadow._slope_bias = value;
                        return true;
                    });
            });

            if (comp->_type == ECS::ELightType::kDirectional)
            {
                Editor::AddFloatSliderRow(context._content, "Angular Radius", 0.0f, 5.0f, light_data._angular_radius,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "angular_radius", "Angular Radius", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._angular_radius == value)
                                return false;
                            light._light._angular_radius = value;
                            return true;
                        });
                })->Name("LightAngularRadius");
            }
            else if (comp->_type == ECS::ELightType::kArea)
            {
                static const Vector<String> kShapes = {"Rectangle", "Disc"};
                auto dropdown = Editor::AddDropdownRow(context._content, "Shape", kShapes);
                dropdown->SetSelectedIndex(static_cast<i32>(light_data._area_shape));
                dropdown->_on_selected_changed += [this, editor_context](i32 idx)
                {
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "area_shape", "Shape", false, [idx](ECS::LightComponent &light) -> bool
                        {
                            const auto next = static_cast<ECS::EAreaLightShape>(std::clamp(idx, 0, 1));
                            if (light._light._area_shape == next)
                                return false;
                            light._light._area_shape = next;
                            return true;
                        });
                };
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "range", "Range", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._range == value)
                                return false;
                            light._light._range = value;
                            return true;
                        });
                });
                Editor::AddCheckBoxRow(context._content, "TwoSide", light_data._is_two_side)->_on_click +=
                    [this, editor_context](bool checked)
                {
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "two_side", "TwoSide", false, [checked](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._is_two_side == checked)
                                return false;
                            light._light._is_two_side = checked;
                            return true;
                        });
                };
                if (light_data._area_shape == ECS::EAreaLightShape::kRectangle)
                {
                    Editor::AddFloatInputRow(context._content, "Width", std::to_string(light_data._area_width),
                                             [this, editor_context](f32 value)
                    {
                        if (!std::isfinite(value))
                            return;
                        EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                            "area_width", "Width", true, [value](ECS::LightComponent &light) -> bool
                            {
                                if (light._light._area_width == value)
                                    return false;
                                light._light._area_width = value;
                                return true;
                            });
                    });
                    Editor::AddFloatInputRow(context._content, "Height", std::to_string(light_data._area_height),
                                             [this, editor_context](f32 value)
                    {
                        if (!std::isfinite(value))
                            return;
                        EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                            "area_height", "Height", true, [value](ECS::LightComponent &light) -> bool
                            {
                                if (light._light._area_height == value)
                                    return false;
                                light._light._area_height = value;
                                return true;
                            });
                    });
                }
                else
                {
                    Editor::AddFloatSliderRow(context._content, "Radius", 0.0f, 10.0f, light_data._area_disc_radius,
                                              [this, editor_context](f32 value)
                    {
                        if (!std::isfinite(value))
                            return;
                        EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                            "area_disc_radius", "Radius", true, [value](ECS::LightComponent &light) -> bool
                            {
                                if (light._light._area_disc_radius == value)
                                    return false;
                                light._light._area_disc_radius = value;
                                return true;
                            });
                    });
                }
            }
            else if (comp->_type == ECS::ELightType::kSpot)
            {
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "range", "Range", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._range == value)
                                return false;
                            light._light._range = value;
                            return true;
                        });
                });
                Editor::AddFloatSliderRow(context._content, "Inner Angle", 0.0f, 180.0f, light_data._spot_inner_angle,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "spot_inner_angle", "Inner Angle", true, [value](ECS::LightComponent &light) -> bool
                        {
                            const f32 next = std::min(value, light._light._spot_outer_angle);
                            if (light._light._spot_inner_angle == next)
                                return false;
                            light._light._spot_inner_angle = next;
                            return true;
                        });
                });
                Editor::AddFloatSliderRow(context._content, "Outer Angle", 0.0f, 180.0f, light_data._spot_outer_angle,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "spot_outer_angle", "Outer Angle", true, [value](ECS::LightComponent &light) -> bool
                        {
                            const f32 next = std::max(value, light._light._spot_inner_angle);
                            if (light._light._spot_outer_angle == next)
                                return false;
                            light._light._spot_outer_angle = next;
                            return true;
                        });
                });
            }
            else if (comp->_type == ECS::ELightType::kPoint)
            {
                Editor::AddFloatSliderRow(context._content, "Range (0 = infinite)", 0.0f, 500.0f, light_data._range,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "range", "Range", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._range == value)
                                return false;
                            light._light._range = value;
                            return true;
                        });
                });
            }
            if (comp->_type == ECS::ELightType::kPoint || comp->_type == ECS::ELightType::kSpot)
            {
                auto *profile = Editor::AddObjectAssetDropdownRow(context._content, "IES Light Profile", Render::Texture2D::StaticType(), light_data._ies_profile_guid, true);
                profile->SetRecordFilter([](const AssetRecord &record)
                {
                    const auto *setting = dynamic_cast<const TextureImportSetting *>(AssetSystem::Get().Authoring().GetImportSetting(record._guid));
                    if (setting) return setting->_content == ETextureContent::kLightProfile;
                    auto extension = Path(record._source_reference).extension().string();
                    return TextureImportSetting::IsIesSourceExtension(extension);
                });
                profile->_on_object_asset_selected += [this, editor_context, profile](const Guid &guid, const Ref<Object> &)
                {
                    if (!guid.IsEmpty())
                    {
                        auto &assets = AssetSystem::Get();
                        assets.LoadSnapshot<Render::Texture2D>(guid);
                        const auto *setting = dynamic_cast<const TextureImportSetting *>(assets.Authoring().GetImportSetting(guid));
                        if (!setting || setting->_content != ETextureContent::kLightProfile)
                        {
                            if (auto *current = editor_context.ResolveComponent<ECS::LightComponent>())
                                profile->SetSelectedGuid(current->_light._ies_profile_guid, false);
                            return;
                        }
                    }
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "ies_profile", "IES Light Profile", false,
                        [guid](ECS::LightComponent &component)
                        {
                            if (component._light._ies_profile_guid == guid) return false;
                            component._light._ies_profile_guid = guid;
                            component._light._ies_profile.SetGuid(guid);
                            return true;
                        });
                };
                auto *absolute = Editor::AddCheckBoxRow(context._content, "IES Absolute Candela", light_data._ies_absolute);
                absolute->_on_click += [this, editor_context](bool value)
                {
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "ies_absolute", "IES Absolute Candela", false,
                        [value](ECS::LightComponent &component) { if (component._light._ies_absolute == value) return false;
                            component._light._ies_absolute = value; return true; });
                };
                Editor::AddFloatSliderRow(context._content, "IES Multiplier", 0.f, 10.f, light_data._ies_multiplier,
                    [this, editor_context](f32 value)
                    {
                        if (!std::isfinite(value)) return;
                        EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context, "ies_multiplier", "IES Multiplier", true,
                            [value](ECS::LightComponent &component) { if (component._light._ies_multiplier == value) return false;
                                component._light._ies_multiplier = std::max(0.f,value); return true; });
                    });
                Editor::AddFloatSliderRow(context._content, "Source Radius", 0.0f, 10.0f, light_data._source_radius,
                                          [this, editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    EditComponentSnapshot<ECS::LightComponent>(_edit_session, editor_context,
                        "source_radius", "Source Radius", true, [value](ECS::LightComponent &light) -> bool
                        {
                            if (light._light._source_radius == value)
                                return false;
                            light._light._source_radius = value;
                            return true;
                        });
                })->Name("LightSourceRadius");
            }
            _edit_session.BindContent(context._content);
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
