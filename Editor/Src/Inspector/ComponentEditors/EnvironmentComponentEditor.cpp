#include "Inspector/ComponentEditors/EnvironmentComponentEditor.h"
#include "Weather/WeatherPreset.h"
#include "Render/CloudCoveragePreview.h"

#include "Automation/AutomationCommand.h"
#include "Scene/Scene.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "Render/Texture.h"
#include "Render/Environment.h"
#include "Scene/CloudCoveragePaint.h"
#include "Inspector/CloudCurveGesture.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Input.h"
#include "Framework/Common/StringUtils.h"
#include "UI/UIRenderer.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace Ailu::Editor
{
    namespace
    {
        constexpr f32 kPreviewMaxMip = 12.0f;

        f32 CoverageThreshold(f32 value, f32 fallback)
        {
            return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : fallback;
        }

        bool SameCoverageThreshold(f32 lhs, f32 rhs)
        {
            return lhs == rhs || (std::isnan(lhs) && std::isnan(rhs));
        }


        template <typename T>
        class CoverageRemapCommand final : public IEditorCommand
        {
        public:
            CoverageRemapCommand(SceneManagement::Scene &scene, Guid entity_guid, T ECS::EnvironmentCloudSettings::*field, T value)
                : _scene(scene.LifetimeReference()), _entity_guid(std::move(entity_guid)), _field(field),
                  _before(scene.GetRegister().GetComponent<ECS::EnvironmentComponent>(scene.FindEntity(entity_guid))->_clouds.*field),
                  _after(value)
            {
            }

            EditorCommandResult Validate(EditorCommandContext &context) override
            {
                const auto lifetime = _scene.lock();
                auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr || _entity_guid.IsEmpty() || (context._scene != nullptr && context._scene != scene))
                    return {false, "scene_revision_conflict", "The original Environment component is unavailable"};
                const auto entity = scene->FindEntity(_entity_guid);
                if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity) ||
                    !scene->GetRegister().HasComponent<ECS::EnvironmentComponent>(entity))
                    return {false, "scene_revision_conflict", "The original Environment component is unavailable"};
                return {true, {}, {}};
            }

            EditorCommandResult Execute(EditorCommandContext &context) override { return Apply(context, _after); }
            EditorCommandResult Undo(EditorCommandContext &context) override { return Apply(context, _before); }
            StringView Name() const override { return "Cloud Coverage Source Remap"; }

        private:
            EditorCommandResult Apply(EditorCommandContext &context, T value)
            {
                const auto valid = Validate(context);
                if (!valid._success)
                    return valid;
                const auto lifetime = _scene.lock();
                auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
                if (scene == nullptr)
                    return {false, "scene_revision_conflict", "The original Environment component is unavailable"};
                const auto entity = scene->FindEntity(_entity_guid);
                scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(entity)->_clouds.*_field = value;
                scene->MarkEdited();
                return {true, {}, {}};
            }

            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene;
            Guid _entity_guid = Guid::EmptyGuid();
            T ECS::EnvironmentCloudSettings::*_field = nullptr;
            T _before, _after;
        };

        template <typename T>
        void EditCoverageRemap(const ComponentEditorContext &context, T ECS::EnvironmentCloudSettings::*field, T value)
        {
            auto *env = context.ResolveComponent<ECS::EnvironmentComponent>();
            if (!env || env->_cloud_coverage_mode != 2u || env->_clouds.*field == value || context._scene == nullptr)
                return;
            const Guid *guid = context._scene->FindEntityGuid(context._entity);
            if (guid == nullptr || guid->IsEmpty())
                return;

            EditorCommandManager::Get().ExecuteCommand(
                MakeScope<CoverageRemapCommand<T>>(*context._scene, *guid, field, value));
            context.RequestRebuild();
        }

        namespace Curves = ECS::CloudStructureCurves;


        enum class EEnvColorTarget : u8
        {
            kSkyColor,
            kGroundColor
        };

        void AddColorRow(UI::UIElement *parent, const String &label, const Color &initial_color, EEnvColorTarget target,
                         const ComponentEditorContext &context, ComponentEditSession &edit_session)
        {
            auto *button = AddButtonRow(parent, label, FormatColorButtonText(Vector4f(initial_color)));
            const Weak<UI::Button> weak_button = std::static_pointer_cast<UI::Button>(button->SharedFromThis());
            button->OnMouseClick() += [context, edit_session = &edit_session, target, weak_button](UI::UIEvent &event)
            {
                auto *component = context.ResolveComponent<ECS::EnvironmentComponent>();
                if (component == nullptr)
                    return;
                const Color current = target == EEnvColorTarget::kSkyColor
                    ? component->_procedural_sky._sky_color
                    : component->_procedural_sky._ground_color;
                ShowEditorColorPicker(event._current_target, current, "EnvironmentColorPicker",
                    [context, edit_session, target, weak_button](Color value)
                {
                    if (context._is_current && !context._is_current())
                        return;
                    auto *component = context.ResolveComponent<ECS::EnvironmentComponent>();
                    if (component == nullptr)
                        return;
                    const String key = target == EEnvColorTarget::kSkyColor ? "sky_color" : "ground_color";
                    const String name = target == EEnvColorTarget::kSkyColor ? "Sky Color" : "Ground Color";
                    const bool edited = ApplyComponentEdit<ECS::EnvironmentComponent, Color>(
                        *edit_session, context, key, name, true,
                        [target](const ECS::EnvironmentComponent &c) -> Color
                        {
                            return target == EEnvColorTarget::kSkyColor
                                ? c._procedural_sky._sky_color
                                : c._procedural_sky._ground_color;
                        },
                        [target](ECS::EnvironmentComponent &c, const Color &state)
                        {
                            Color &dst = target == EEnvColorTarget::kSkyColor
                                ? c._procedural_sky._sky_color
                                : c._procedural_sky._ground_color;
                            dst = state;
                        },
                        [target, value](ECS::EnvironmentComponent &c) -> bool
                        {
                            Color &dst = target == EEnvColorTarget::kSkyColor
                                ? c._procedural_sky._sky_color
                                : c._procedural_sky._ground_color;
                            const Color next(value);
                            if (dst.r == next.r && dst.g == next.g && dst.b == next.b && dst.a == next.a)
                                return false;
                            dst = next;
                            return true;
                        });
                    if (edited)
                        if (const auto btn_locked = weak_button.lock())
                            btn_locked->SetText(FormatColorButtonText(value));
                }, edit_session->MakeFinishCallback());
                event._is_handled = true;
            };
        }
    }

    void EnvironmentComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::EnvironmentComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        _edit_session.Begin(context);
        _cached_source = component->_source;
        _cached_default_weather_preset = component->_default_weather_preset;
        _cached_cloud_region_count = component->_clouds._region_count;
        _cached_cloud_region_selection = component->_cloud_structure_selected_region;
        _cached_cloud_coverage_mode = component->_cloud_coverage_mode;
        _cached_cloud_coverage_texture = component->_cloud_coverage_texture;
        _cached_aerosol_weather_texture = component->_aerosol_weather_texture;
        _cached_coverage_remap_mode = component->_clouds._coverage_remap_mode;
        _cached_coverage_remap_min = component->_clouds._coverage_remap_min;
        _cached_coverage_remap_max = component->_clouds._coverage_remap_max;
        const ComponentEditorContext editor_context = context;

        auto *weather=AddObjectAssetDropdownRow(context._content,"Default Weather",WeatherPreset::StaticType(),component->_default_weather_preset,true);
        weather->_on_object_asset_selected += [this,editor_context](const Guid &guid,const Ref<Object> &)
        {
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session,editor_context,
                "default_weather_preset","Default Weather",false,&ECS::EnvironmentComponent::_default_weather_preset,
                [guid](Guid &field){field=guid;});
        };
        auto *source = AddDropdownRow(context._content, "Source", {"Procedural Sky", "Texture"});
        source->SetSelectedIndex(static_cast<i32>(component->_source), false);
        source->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index > 1)
                return;
            const bool edited = EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "source", "Source", false, &ECS::EnvironmentComponent::_source, [index](ECS::EEnvironmentSource &field)
                {
                    field = static_cast<ECS::EEnvironmentSource>(std::clamp(index, 0, 1));
                });
            if (edited)
                editor_context.RequestRebuild();
        };

        if (component->_source == ECS::EEnvironmentSource::kTexture)
        {
            auto *texture = AddObjectAssetDropdownRow(context._content, "Texture", Render::Texture::StaticType(),
                                                      component->_texture, true);
            texture->_on_object_asset_selected += [this, editor_context](const Guid &guid, const Ref<Object> &)
            {
                EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                    "texture", "Texture", false, &ECS::EnvironmentComponent::_texture,
                    [guid](Guid &field) { field = guid; });
            };
        }
        else
        {
            AddColorRow(context._content, "Sky Color", component->_procedural_sky._sky_color, EEnvColorTarget::kSkyColor, editor_context, _edit_session);
            AddColorRow(context._content, "Ground Color", component->_procedural_sky._ground_color, EEnvColorTarget::kGroundColor, editor_context, _edit_session);
        }

        AddFloatSliderRow(context._content, "Intensity", 0.0f, 8.0f, component->_intensity,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "intensity", "Intensity", true, &ECS::EnvironmentComponent::_intensity,
                [value](f32 &field) { field = value; });
        });
        AddFloatSliderRow(context._content, "Rotation", -6.283185f, 6.283185f, component->_rotation,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "rotation", "Rotation", true, &ECS::EnvironmentComponent::_rotation,
                [value](f32 &field) { field = value; });
        });
        AddCheckBoxRow(context._content, "Render Sky", component->_render_sky)->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "render_sky", "Render Sky", false, &ECS::EnvironmentComponent::_render_sky,
                [value](bool &field) { field = value; });
        };
        AddCheckBoxRow(context._content, "Enable IBL", component->_enable_ibl)->_on_click += [this, editor_context](bool value)
        {
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "enable_ibl", "Enable IBL", false, &ECS::EnvironmentComponent::_enable_ibl,
                [value](bool &field) { field = value; });
        };

        auto *cloud_panel = context._content->AddChild<UI::CollapsibleView>("Volumetric Cloud Regions");
        cloud_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *cloud_content = cloud_panel->GetContent()->AddChild<UI::VerticalBox>();
        cloud_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
        AddFloatSliderRow(cloud_content, "Cloud Underside Fill", 0.0f, 1.0f,
                          component->_clouds._cloud_underside_fill, [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            const f32 next = std::clamp(value, 0.0f, 1.0f);
            ApplyComponentEdit<ECS::EnvironmentComponent, f32>(
                _edit_session, editor_context, "cloud_underside_fill", "Cloud Underside Fill", true,
                [](const ECS::EnvironmentComponent &c) -> f32 { return c._clouds._cloud_underside_fill; },
                [](ECS::EnvironmentComponent &c, const f32 &v) { c._clouds._cloud_underside_fill = v; },
                [next](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._clouds._cloud_underside_fill == next)
                        return false;
                    c._clouds._cloud_underside_fill = next;
                    return true;
                });
        })->SetTooltip("Warm fill for shaded authored cloud bases in low-sun backlighting. "
                       "0 disables the effect. Does not change direct sunlight or sky diffuse.");
        auto *sun_transmittance = AddCheckBoxRow(cloud_content, "Atmospheric Sun Transmittance",
                       component->_clouds._unified_cloud_sun_scattering);
        sun_transmittance->SetTooltip("Apply the same altitude-dependent atmospheric sunlight to surface receivers, clouds and local fog. Independent of M4 Distant Atmosphere; sky transport remains physical.");
        sun_transmittance->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "unified_cloud_sun_scattering", "Atmospheric Sun Transmittance", false,
                [](const ECS::EnvironmentComponent &c) -> bool { return c._clouds._unified_cloud_sun_scattering; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._unified_cloud_sun_scattering = v; },
                [value](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._clouds._unified_cloud_sun_scattering == value)
                        return false;
                    c._clouds._unified_cloud_sun_scattering = value;
                    return true;
                });
        };
        auto *quality = AddDropdownRow(cloud_content, "Cloud Quality", {"Default", "High"});
        quality->SetSelectedIndex(component->_clouds._cloud_high_quality ? 1 : 0, false);
        quality->SetTooltip("Default: economy clouds and six-order staged atmospheric transport. High: high-quality clouds and eight-order atmospheric transport.");
        quality->SetTooltip("Default uses the lower ray-march budget. High preserves the original "
                            "view march and eight-sample cloud self-shadowing. Ground/fog shadows are unchanged.");
        quality->_on_selected_changed += [this, editor_context](i32 index)
        {
            const bool value = index == 1;
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "cloud_high_quality", "Cloud Quality", false,
                [](const ECS::EnvironmentComponent &c) { return c._clouds._cloud_high_quality; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._cloud_high_quality = v; },
                [value](ECS::EnvironmentComponent &c)
                {
                    if (c._clouds._cloud_high_quality == value)
                        return false;
                    c._clouds._cloud_high_quality = value;
                    return true;
                });
        };
        auto *resolution = AddDropdownRow(cloud_content, "Cloud Resolution", {"Full", "1/2", "1/3", "1/4"});
        resolution->SetSelectedIndex(static_cast<i32>(component->_clouds.CloudResolutionDivisor() - 1u), false);
        resolution->SetTooltip("Integrate clouds at the selected fraction of view width and height, then bilinearly upscale. "
                               "Cloud shadows, fog and the rest of the view retain their own resolutions.");
        resolution->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index > 3) return;
            const u32 value = static_cast<u32>(index) + 1u;
            using ResolutionState = std::pair<u32, bool>;
            ApplyComponentEdit<ECS::EnvironmentComponent, ResolutionState>(
                _edit_session, editor_context, "cloud_resolution_divisor", "Cloud Resolution", false,
                [](const ECS::EnvironmentComponent &c) { return ResolutionState{c._clouds._cloud_resolution_divisor, c._clouds._cloud_half_resolution}; },
                [](ECS::EnvironmentComponent &c, const ResolutionState &v) { c._clouds._cloud_resolution_divisor = v.first; c._clouds._cloud_half_resolution = v.second; },
                [value](ECS::EnvironmentComponent &c)
                {
                    if (c._clouds.CloudResolutionDivisor() == value) return false;
                    c._clouds._cloud_resolution_divisor = value <= 2u ? 0u : value;
                    c._clouds._cloud_half_resolution = value == 2u;
                    return true;
                });
        };
        auto *tile_reprojection = AddCheckBoxRow(cloud_content, "Cloud Tile 2x2 Reprojection",
                                                       component->_clouds._cloud_tile_reprojection);
        tile_reprojection->SetTooltip("Optional: sample one native 2x2 parity per frame and reconstruct using three previous original phases. "
                                     "Works with all cloud resolutions; perspective views only. Disabled by default.");
        tile_reprojection->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "cloud_tile_reprojection", "Cloud Tile 2x2 Reprojection", false,
                [](const ECS::EnvironmentComponent &c) { return c._clouds._cloud_tile_reprojection; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._cloud_tile_reprojection = v; },
                [value](ECS::EnvironmentComponent &c)
                {
                    if (c._clouds._cloud_tile_reprojection == value)
                        return false;
                    c._clouds._cloud_tile_reprojection = value;
                    return true;
                });
        };
        auto *cloud_aware_taa = AddCheckBoxRow(cloud_content, "Cloud-Aware TAA (Experimental)", component->_clouds._cloud_aware_taa);
        cloud_aware_taa->SetTooltip("Optional representative cloud-depth motion for sky pixels, preserving opaque TAA. "
                                   "Requires Tile 2x2, one authored region, no Hero, no M4 and stationary wind; may soften moving cloud detail. Disabled by default.");
        cloud_aware_taa->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "cloud_aware_taa", "Cloud-Aware TAA", false,
                [](const ECS::EnvironmentComponent &c) { return c._clouds._cloud_aware_taa; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._cloud_aware_taa = v; },
                [value](ECS::EnvironmentComponent &c)
                {
                    if (c._clouds._cloud_aware_taa == value) return false;
                    c._clouds._cloud_aware_taa = value;
                    return true;
                });
        };
        auto *high_order_transport = AddCheckBoxRow(cloud_content, "High-Order Cloud Transport",
                                                       component->_clouds._cloud_high_order_transport);
        high_order_transport->SetTooltip("Optional higher-order cloud scattering. Progressive GPU updates keep the existing closure until a compatible field is ready. Supported authored regions only; disabled by default.");
        high_order_transport->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "cloud_high_order_transport", "High-Order Cloud Transport", false,
                [](const ECS::EnvironmentComponent &c) { return c._clouds._cloud_high_order_transport; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._cloud_high_order_transport = v; },
                [value](ECS::EnvironmentComponent &c)
                {
                    if (c._clouds._cloud_high_order_transport == value)
                        return false;
                    c._clouds._cloud_high_order_transport = value;
                    return true;
                });
        };
        auto *low_sun_shadow = AddCheckBoxRow(cloud_content, "Low-Sun Self-Shadow Sampling",
                                               component->_clouds._low_sun_cloud_self_shadow);
        low_sun_shadow->SetTooltip("Optional eight-sample cloud self-shadowing for one authored region. "
                                   "Fades back to normal sampling between approximately 9 and 17 degrees. "
                                   "Does not affect the ground and fog shadow atlas.");
        low_sun_shadow->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "low_sun_cloud_self_shadow", "Low-Sun Self-Shadow Sampling", false,
                [](const ECS::EnvironmentComponent &c) -> bool { return c._clouds._low_sun_cloud_self_shadow; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._low_sun_cloud_self_shadow = v; },
                [value](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._clouds._low_sun_cloud_self_shadow == value)
                        return false;
                    c._clouds._low_sun_cloud_self_shadow = value;
                    return true;
                });
        };
        auto *airlight_panel = cloud_content->AddChild<UI::CollapsibleView>("Atmosphere and Cloud Airlight");
        airlight_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *airlight_content = airlight_panel->GetContent()->AddChild<UI::VerticalBox>();
        using CloudSettings = ECS::EnvironmentCloudSettings;
        const auto add_airlight_input = [this, editor_context, component, airlight_content](const char *label, f32 CloudSettings::*field, f32 lo, f32 hi, const char *tooltip)
        {
            auto *input = AddFloatInputRow(airlight_content, label, std::to_string(component->_clouds.*field),
                                           [this, editor_context, field, lo, hi, label](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                const f32 next = std::clamp(value, lo, hi);
                ApplyComponentEdit<ECS::EnvironmentComponent, f32>(
                    _edit_session, editor_context, std::format("cloud_airlight_{}", label), label, true,
                    [field](const ECS::EnvironmentComponent &c) -> f32 { return c._clouds.*field; },
                    [field](ECS::EnvironmentComponent &c, const f32 &v) { c._clouds.*field = v; },
                    [field, next](ECS::EnvironmentComponent &c) -> bool
                    {
                        f32 &current = c._clouds.*field;
                        if (current == next)
                            return false;
                        current = next;
                        return true;
                    });
            });
            input->SetTooltip(tooltip);
        };
        const auto add_m4_toggle = [this, editor_context, component, airlight_content](const char *label, bool CloudSettings::*field, const char *tooltip)
        {
            auto *row = AddCheckBoxRow(airlight_content, label, component->_clouds.*field);
            row->SetTooltip(tooltip);
            row->_on_click += [this, editor_context, field, label](bool value)
            {
                ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                    _edit_session, editor_context, std::format("m4_airlight_{}", label), label, false,
                    [field](const ECS::EnvironmentComponent &c) { return c._clouds.*field; },
                    [field](ECS::EnvironmentComponent &c, const bool &v) { c._clouds.*field = v; },
                    [field, value](ECS::EnvironmentComponent &c) { if (c._clouds.*field == value) return false; c._clouds.*field = value; return true; });
            };
        };
        add_m4_toggle("Cloud-aware Diffuse SH (16)", &CloudSettings::_cloud_aware_diffuse_sh,
                      "Surface and fog diffuse ambient only. Procedural Sky with IBL on, intensity 1 and rotation 0. World receiver (0, 200, 0) m. Does not change sunlight or specular.");
        add_m4_toggle("M4 Distant Atmosphere", &CloudSettings::_m4_airlight,
                      "Use view-dependent atmospheric transport and distant cloud shadows for procedural sky. Medium parameters are shared with the standard sky.");
        add_m4_toggle("M4 Air Cloud Shadows", &CloudSettings::_m4_air_shadow,
                      "Cloud solar transmittance attenuates direct air scattering. Multiple scattering remains unshadowed.");
        add_m4_toggle("M4 Surface Cloud Shadows", &CloudSettings::_m4_surface_shadow,
                      "Independently control deferred surface cloud shadowing in M4 mode.");
        add_airlight_input("Mie Scale", &CloudSettings::_m4_mie_scattering_scale, 0.0f, 12.0f,
                           "Shared aerosol scattering scale. Earth reference is 1; D reference uses 6.");
        add_airlight_input("Mie SSA", &CloudSettings::_m4_mie_ssa, 0.01f, 0.99f,
                           "Shared single scattering albedo; Earth reference is 0.9 (scattering 3.996, absorption 0.444 per megametre).");
        add_airlight_input("Rayleigh Scale", &CloudSettings::_atmosphere_rayleigh_scale, 0.0f, 4.0f,
                           "Molecular scattering relative to Earth reference.");
        add_airlight_input("Rayleigh Height (km)", &CloudSettings::_atmosphere_rayleigh_height_km, 0.1f, 20.0f,
                           "Exponential scale height of molecular scattering.");
        add_airlight_input("Mie Height (km)", &CloudSettings::_atmosphere_mie_height_km, 0.05f, 10.0f,
                           "Aerosol exponential scale height.");
        add_airlight_input("Mie Anisotropy", &CloudSettings::_atmosphere_mie_g, -0.95f, 0.95f,
                           "Aerosol scattering phase asymmetry.");
        add_airlight_input("Ozone Scale", &CloudSettings::_atmosphere_ozone_scale, 0.0f, 4.0f,
                           "Ozone absorption relative to Earth reference.");
        add_airlight_input("Ozone Center (km)", &CloudSettings::_atmosphere_ozone_center_km, 0.0f, 80.0f,
                           "Centre altitude of the triangular ozone profile.");
        add_airlight_input("Ozone Half Width (km)", &CloudSettings::_atmosphere_ozone_half_width_km, 0.1f, 50.0f,
                           "Half width of ozone absorption profile.");
        add_m4_toggle("Analytic Planet Surface", &CloudSettings::_planet_ground_boundary,
                      "Sky-only Lambertian sphere in otherwise empty pixels. No geometry, shadows, geography or collision. Off for legacy terrain scenes.");
        add_airlight_input("Planet Radius (km)", &CloudSettings::_planet_radius_km, 10.0f, 100000.0f,
                           "Radius of the spherical atmosphere's ground boundary; defaults to Earth 6360 km.");
        add_airlight_input("Atmosphere Height (km)", &CloudSettings::_planet_atmosphere_height_km, .1f, 2000.0f,
                           "Thickness of the atmosphere shell above the planet surface.");
        add_airlight_input("Planet Anchor X (m)", &CloudSettings::_planet_anchor_x_m, -1e8f, 1e8f,
                           "World surface reference point; planet centre = anchor minus radius along Y.");
        add_airlight_input("Planet Anchor Y (m)", &CloudSettings::_planet_anchor_y_m, -1e8f, 1e8f,
                           "World surface reference point; default ground datum is Y=0.");
        add_airlight_input("Planet Anchor Z (m)", &CloudSettings::_planet_anchor_z_m, -1e8f, 1e8f,
                           "World surface reference point; regional clouds and terrain remain in authored world coordinates.");
        add_airlight_input("Ground Albedo", &CloudSettings::_atmosphere_ground_albedo, 0.0f, 1.0f,
                           "Diffuse ground reflection in multiple scattering LUT.");
        add_airlight_input("Distance (m)", &CloudSettings::_cloud_airlight_distance, 0.0f, 10000.0f,
                           "0 keeps the scene's normal volumetric fog. A positive distance overrides its range, "
                           "limited by the active camera far clip.");
        add_airlight_input("Density", &CloudSettings::_cloud_airlight_density, 0.0f, 1.0f,
                           "Global fog density override when Cloud Airlight Distance is positive. Use small values for a thin haze.");
        add_airlight_input("Height Falloff", &CloudSettings::_cloud_airlight_height_falloff, 0.0f, 1.0f,
                           "Vertical fog density falloff override when Cloud Airlight Distance is positive.");
        add_airlight_input("Anisotropy", &CloudSettings::_cloud_airlight_anisotropy, -0.95f, 0.95f,
                           "Global fog phase override when Cloud Airlight Distance is positive. Positive values favor sunlight "
                           "scattering toward the camera when looking toward the sun.");

        add_m4_toggle("Hybrid Height Fog", &CloudSettings::_height_fog_hybrid,
                      "Opt-in two-layer height fog: short near Froxel and analytic far fog. Off preserves legacy behavior. M4 includes this extra medium.");
        add_m4_toggle("Spherical Height Fog", &CloudSettings::_height_fog_spherical,
                      "Use radial altitude above the planet. Off uses planar world Y. Radial optical depth uses segmented quadrature.");
        add_airlight_input("Height Fog Near Froxel (m)", &CloudSettings::_height_fog_near_distance, 1.f, 10000.f,
                           "Near view depth for local lights, local fog and shadowed height fog. Clamped to the far reach.");
        auto *near_slices = AddFloatInputRow(airlight_content, "Height Fog Near Z Slices",
            std::to_string(component->_clouds._height_fog_near_z_slices), [this, editor_context](f32 value)
        {
            if (!std::isfinite(value)) return;
            const u32 next = static_cast<u32>(std::round(std::clamp(value,16.f,256.f)));
            ApplyComponentEdit<ECS::EnvironmentComponent, u32>(
                _edit_session, editor_context, "height_fog_near_z_slices", "Height Fog Near Z Slices", true,
                [](const ECS::EnvironmentComponent &c){return c._clouds._height_fog_near_z_slices;},
                [](ECS::EnvironmentComponent &c,const u32 &v){c._clouds._height_fog_near_z_slices=v;},
                [next](ECS::EnvironmentComponent &c){if(c._clouds._height_fog_near_z_slices==next)return false;c._clouds._height_fog_near_z_slices=next;return true;});
        });
        near_slices->SetTooltip("Hybrid-only Froxel Z slices, default 64; legacy renderer quality stays unchanged.");
        add_airlight_input("Height Fog Far Reach (m)", &CloudSettings::_height_fog_far_distance, 0.f, 2000000.f,
                           "Maximum view depth. Zero inherits Cloud Airlight Distance or renderer fog distance. Limited by camera far clip.");
        add_airlight_input("Height Fog Layer 1 Density", &CloudSettings::_height_fog_primary_density, -1.f, 10.f,
                           "Density times 0.01 is extinction per metre. Negative inherits legacy density.");
        add_airlight_input("Height Fog Layer 1 Base (m)", &CloudSettings::_height_fog_primary_base, -100000.f, 100000.f,
                           "First layer base altitude/world Y.");
        add_airlight_input("Height Fog Layer 1 Falloff", &CloudSettings::_height_fog_primary_falloff, -1.f, 1.f,
                           "Exponential decay in 1/m. Negative inherits legacy falloff.");
        add_airlight_input("Height Fog Layer 2 Density", &CloudSettings::_height_fog_second_density, 0.f, 10.f,
                           "Independent second layer; zero disables it.");
        add_airlight_input("Height Fog Layer 2 Base (m)", &CloudSettings::_height_fog_second_base, -100000.f, 100000.f,
                           "Second layer base altitude/world Y.");
        add_airlight_input("Height Fog Layer 2 Falloff", &CloudSettings::_height_fog_second_falloff, 0.f, 1.f,
                           "Second layer exponential decay in 1/m.");
        add_airlight_input("Height Fog Far Ambient", &CloudSettings::_height_fog_far_ambient, 0.f, 10.f,
                           "Neutral low-frequency far source radiance. No local lighting or shadows beyond near Froxels.");
        add_airlight_input("Height Fog Far Sun", &CloudSettings::_height_fog_far_sun, 0.f, 10.f,
                           "Optional approximate HG direct sun, default off. Uses cloud visibility in M4; ordinary analytic fog is unshadowed.");

        add_m4_toggle("Aerosol Weather Map", &CloudSettings::_aerosol_weather_enabled,
                      "Independent world-space aerosol distribution in procedural M4. Not cloud coverage or humidity; requires a positive Cloud Airlight Distance for distant fog.");
        auto *aerosol_asset = AddObjectAssetDropdownRow(airlight_content, "Aerosol Data Texture",
            Render::Texture2D::StaticType(), component->_aerosol_weather_texture, true);
        aerosol_asset->_on_object_asset_selected += [this, editor_context](const Guid &guid, const Ref<Object> &)
        {
            if (EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "aerosol_weather_texture", "Aerosol Data Texture", false,
                &ECS::EnvironmentComponent::_aerosol_weather_texture, [guid](Guid &field) { field = guid; }))
                editor_context.RequestRebuild();
        };
        add_airlight_input("Aerosol Min X (m)", &CloudSettings::_aerosol_world_min_x, -1000000.f, 1000000.f, "World minimum X of independent map.");
        add_airlight_input("Aerosol Min Z (m)", &CloudSettings::_aerosol_world_min_z, -1000000.f, 1000000.f, "World minimum Z of independent map.");
        add_airlight_input("Aerosol Extent X (m)", &CloudSettings::_aerosol_world_size_x, 1.f, 200000.f, "World X extent; outside map is clear.");
        add_airlight_input("Aerosol Extent Z (m)", &CloudSettings::_aerosol_world_size_z, 1.f, 200000.f, "World Z extent; outside map is clear.");
        add_airlight_input("Aerosol Extinction Max (1/m)", &CloudSettings::_aerosol_extinction_max, 0.f, .002f, "R=0..1 scales to physical peak extinction.");
        add_airlight_input("Aerosol Height Offset (m)", &CloudSettings::_aerosol_height_offset, -10000.f, 10000.f, "Center height offset relative to world Y.");
        add_airlight_input("Aerosol Center Range (m)", &CloudSettings::_aerosol_center_height_range, 1.f, 10000.f, "G=0..1 maps to center height offset plus range.");
        add_airlight_input("Aerosol Half Width Range (m)", &CloudSettings::_aerosol_half_width_range, 1.f, 10000.f, "B=0..1 maps to vertical half-thickness.");
        add_airlight_input("Aerosol Scattering Albedo", &CloudSettings::_aerosol_scattering_albedo, 0.f, 1.f, "Scattering fraction of additional local aerosol extinction.");

        constexpr u32 kMaxRegions = ECS::EnvironmentCloudSettings::kMaxRegions;
        const u32 region_count = std::min(component->_clouds._region_count, kMaxRegions);
        auto *count = AddDropdownRow(cloud_content, "Regions", {"None", "1", "2", "3", "4"});
        count->SetSelectedIndex(static_cast<i32>(region_count), false);
        count->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index > static_cast<i32>(kMaxRegions))
                return;
            const u32 next = static_cast<u32>(index);
            const bool edited = ApplyComponentEdit<ECS::EnvironmentComponent, u32>(
                _edit_session, editor_context, "cloud_region_count", "Regions", false,
                [](const ECS::EnvironmentComponent &c) -> u32 { return c._clouds._region_count; },
                [](ECS::EnvironmentComponent &c, const u32 &v) { c._clouds._region_count = v; },
                [next](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._clouds._region_count == next)
                        return false;
                    c._clouds._region_count = next;
                    return true;
                });
            if (edited)
                editor_context.RequestRebuild();
        };
        for (u32 i = 0u; i < region_count; ++i)
        {
            auto *panel = cloud_content->AddChild<UI::CollapsibleView>("Region " + std::to_string(i + 1));
            panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto *content = panel->GetContent()->AddChild<UI::VerticalBox>();
            const u32 selected = component->_cloud_structure_selected_region < region_count ? component->_cloud_structure_selected_region : 0u;
            auto *select = AddButtonRow(content, "Cloud Lattice", i == selected ? "Editing in SceneView" : "Edit in SceneView");
            select->Name("EditCloudRegion" + std::to_string(i + 1));
            select->OnMouseClick() += [editor_context, i](UI::UIEvent &event)
            {
                auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>();
                if (!env || i >= env->_clouds._region_count)
                    return;
                event._is_handled = true;
                if (env->_cloud_structure_selected_region != i)
                {
                    env->_cloud_structure_selected_region = i;
                    env->_cloud_structure_column = 12;
                    editor_context.RequestRebuild();
                }
            };
            auto *toggle = AddButtonRow(content, "Structure Override", "Toggle Curves");
            toggle->OnMouseClick() += [editor_context, i](UI::UIEvent &event)
            {
                auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>();
                if (!env || !editor_context._scene || i >= env->_clouds._region_count)
                    return;
                String curve(Curves::RegionCurves(env->_cloud_structure_curves)[i]);
                Curves::Grid grid;
                if (Curves::Decode(curve, grid))
                    curve[2] = '0';
                else
                {
                    if (curve.starts_with("CS0:"))
                        curve[2] = '1';
                    if (!Curves::Decode(curve, grid))
                        curve = Curves::Encode(Curves::Grid{});
                }
                if (CloudCurveGesture::Save(*editor_context._scene, editor_context._entity,
                                           Curves::WithRegionCurve(env->_cloud_structure_curves, i, curve)))
                    event._is_handled = true;
            };
            const auto &region = component->_clouds.Region(i);
            const auto add_input = [content, this, editor_context, i](const char *label, f32 initial, f32 lo, f32 hi, auto field)
            {
                AddFloatInputRow(content, label, std::to_string(initial), [this, editor_context, i, lo, hi, field, label](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, lo, hi);
                    ApplyComponentEdit<ECS::EnvironmentComponent, f32>(
                        _edit_session, editor_context, std::format("cloud_region:{}:{}", i, label), label, true,
                        [i, field](const ECS::EnvironmentComponent &c) -> f32
                        {
                            if (i >= c._clouds._region_count)
                                return 0.0f;
                            return field(const_cast<ECS::EnvironmentComponent &>(c)._clouds.Region(i));
                        },
                        [i, field](ECS::EnvironmentComponent &c, const f32 &v)
                        {
                            if (i < c._clouds._region_count)
                                field(c._clouds.Region(i)) = v;
                        },
                        [i, field, next](ECS::EnvironmentComponent &c) -> bool
                        {
                            if (i >= c._clouds._region_count)
                                return false;
                            f32 &current = field(c._clouds.Region(i));
                            if (current == next)
                                return false;
                            current = next;
                            return true;
                        });
                });
            };
            add_input("Center X (m)", region._center_xz.x, -100000.0f, 100000.0f, [](auto &r) -> f32 & { return r._center_xz.x; });
            add_input("Center Z (m)", region._center_xz.y, -100000.0f, 100000.0f, [](auto &r) -> f32 & { return r._center_xz.y; });
            add_input("Half Extent X (m)", region._half_extent_xz.x, 200.0f, 25000.0f, [](auto &r) -> f32 & { return r._half_extent_xz.x; });
            add_input("Half Extent Z (m)", region._half_extent_xz.y, 200.0f, 25000.0f, [](auto &r) -> f32 & { return r._half_extent_xz.y; });
            add_input("Base Altitude (m)", region._base, 100.0f, 12000.0f, [](auto &r) -> f32 & { return r._base; });
            add_input("Thickness (m)", region._thickness, 100.0f, 8000.0f, [](auto &r) -> f32 & { return r._thickness; });
            add_input("Coverage (0-1)", region._coverage, 0.0f, 1.0f, [](auto &r) -> f32 & { return r._coverage; });
            add_input("Type (0 flat, 1 tall)", region._type, 0.0f, 1.0f, [](auto &r) -> f32 & { return r._type; });
            add_input("Density (0-1)", region._density, 0.0f, 1.0f, [](auto &r) -> f32 & { return r._density; });
        }

        auto *coverage_panel = context._content->AddChild<UI::CollapsibleView>("Cloud Coverage");
        coverage_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *coverage_content = coverage_panel->GetContent()->AddChild<UI::VerticalBox>();
        auto *coverage_mode = AddDropdownRow(coverage_content, "Base", {"Blank (Paint)", "Coverage Texture"});
        coverage_mode->SetSelectedIndex(component->_cloud_coverage_mode == 2u ? 1 : 0, false);
        coverage_mode->_on_selected_changed += [this, editor_context](i32 index)
        {
            const u32 next = index == 1 ? 2u : 1u;
            const bool edited = ApplyComponentEdit<ECS::EnvironmentComponent, u32>(
                _edit_session, editor_context, "cloud_coverage_mode", "Cloud Coverage Base", false,
                [](const ECS::EnvironmentComponent &c) -> u32 { return c._cloud_coverage_mode; },
                [](ECS::EnvironmentComponent &c, const u32 &v) { c._cloud_coverage_mode = v; },
                [next](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._cloud_coverage_mode == next)
                        return false;
                    c._cloud_coverage_mode = next;
                    return true;
                });
            if (edited)
                editor_context.RequestRebuild();
        };
        auto *structure_asset = AddObjectAssetDropdownRow(coverage_content, "Cloud Structure Atlas (Region 1)",
            Render::Texture2D::StaticType(), component->_cloud_structure_atlas, true);
        structure_asset->_on_object_asset_selected += [this, editor_context](const Guid &guid, const Ref<Object> &)
        {
            if (EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                    "cloud_structure_atlas", "Cloud Structure Atlas", false,
                    &ECS::EnvironmentComponent::_cloud_structure_atlas, [guid](Guid &field) { field = guid; }))
                editor_context.RequestRebuild();
        };
        AddCheckBoxRow(coverage_content, "Advect Coverage With Wind",
                       component->_clouds._cloud_coverage_wind_advection)->_on_click += [this, editor_context](bool value)
        {
            ApplyComponentEdit<ECS::EnvironmentComponent, bool>(
                _edit_session, editor_context, "cloud_coverage_wind_advection", "Advect Coverage With Wind", false,
                [](const ECS::EnvironmentComponent &c) -> bool { return c._clouds._cloud_coverage_wind_advection; },
                [](ECS::EnvironmentComponent &c, const bool &v) { c._clouds._cloud_coverage_wind_advection = v; },
                [value](ECS::EnvironmentComponent &c) -> bool
                {
                    if (c._clouds._cloud_coverage_wind_advection == value)
                        return false;
                    c._clouds._cloud_coverage_wind_advection = value;
                    return true;
                });
        };
        {
            Ref<Render::Texture2D> coverage_base;
            if (component->_cloud_coverage_mode == 2)
            {
                auto *asset = AddObjectAssetDropdownRow(coverage_content, "Linear R Coverage", Render::Texture2D::StaticType(),
                                                        component->_cloud_coverage_texture, true);
                asset->_on_object_asset_selected += [this, editor_context](const Guid &guid, const Ref<Object> &)
                {
                    const bool edited = EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                        "cloud_coverage_texture", "Linear R Coverage", false,
                        &ECS::EnvironmentComponent::_cloud_coverage_texture, [guid](Guid &field) { field = guid; });
                    if (edited)
                        editor_context.RequestRebuild();
                };
                coverage_content->OnKeyDown() += [editor_context, coverage_content](UI::UIEvent &event)
                {
                    if (!editor_context.IsCurrent() || event._key_code != EKey::kZ || !Input::IsKeyDownAccurate(EKey::kCONTROL))
                        return;
                    event._is_handled = true;
                    coverage_content->RequestFocus();
                    if (Input::IsKeyDownAccurate(EKey::kSHIFT))
                        EditorCommandManager::Get().Redo();
                    else
                        EditorCommandManager::Get().Undo();
                    editor_context.RequestRebuild();
                };
                auto *remap = AddDropdownRow(coverage_content, "Source Remap", {"Off", "Linear", "Smoothstep"});
                remap->SetSelectedIndex(_cached_coverage_remap_mode <= 2u ? static_cast<i32>(_cached_coverage_remap_mode) : 0, false);
                remap->_on_selected_changed += [editor_context](i32 index)
                {
                    EditCoverageRemap(editor_context, &CloudSettings::_coverage_remap_mode, static_cast<u32>(std::clamp(index, 0, 2)));
                };
                const auto add_threshold = [coverage_content, editor_context](const char *label, f32 initial, bool edit_min)
                {
                    auto *input = AddTextInputRow(coverage_content, label, std::to_string(initial), {});
                    const auto commit = [editor_context, edit_min, input]()
                    {
                        auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>();
                        if (!env)
                            return;
                        const auto parsed = StringUtils::ParseFloat(input->GetContent());
                        if (!parsed || !std::isfinite(*parsed))
                        {
                            editor_context.RequestRebuild();
                            return;
                        }
                        const f32 value = std::clamp(*parsed, 0.0f, 1.0f);
                        const auto &settings = env->_clouds;
                        const f32 lo = edit_min ? value : CoverageThreshold(settings._coverage_remap_min, 0.0f);
                        const f32 hi = edit_min ? CoverageThreshold(settings._coverage_remap_max, 1.0f) : value;
                        if (hi - lo < ECS::CloudCoveragePaint::kMinRemapSpan)
                        {
                            editor_context.RequestRebuild();
                            return;
                        }
                        EditCoverageRemap(editor_context, edit_min ? &CloudSettings::_coverage_remap_min : &CloudSettings::_coverage_remap_max,
                                          value);
                    };
                    input->_on_submit += [commit](String) { commit(); };
                    input->_on_focus_lost += commit;
                    input->SetTooltip("Normalized source coverage in [0, 1]. Lower must be less than upper. "
                                      "Enter or leave the field to apply. Paint overrides are applied afterward.");
                };
                add_threshold("Lower Threshold", CoverageThreshold(_cached_coverage_remap_min, 0.0f), true);
                add_threshold("Upper Threshold", CoverageThreshold(_cached_coverage_remap_max, 1.0f), false);
                if (!component->_cloud_coverage_texture.IsEmpty())
                    coverage_base = AssetSystem::Get().LoadSnapshot<Render::Texture2D>(component->_cloud_coverage_texture);
                if (!Render::CanUseCloudCoverageBase(coverage_base.get()))
                    coverage_content->AddChild<UI::Text>("Import a linear, uncompressed RGBA8 mask. Missing base = clear.");
            }
            auto add_coverage_field = [coverage_content, this, editor_context](const char *label, f32 initial, f32 lo, f32 hi, auto member)
            {
                AddFloatInputRow(coverage_content, label, std::to_string(initial), [this, editor_context, lo, hi, member, label](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, lo, hi);
                    ApplyComponentEdit<ECS::EnvironmentComponent, f32>(
                        _edit_session, editor_context, std::format("cloud_coverage_{}", label), label, true,
                        [member](const ECS::EnvironmentComponent &c) -> f32
                        {
                            return member(const_cast<ECS::EnvironmentComponent &>(c));
                        },
                        [member](ECS::EnvironmentComponent &c, const f32 &v) { member(c) = v; },
                        [member, next](ECS::EnvironmentComponent &c) -> bool
                        {
                            f32 &current = member(c);
                            if (current == next)
                                return false;
                            current = next;
                            return true;
                        });
                });
            };
            add_coverage_field("Origin X (m)", component->_cloud_coverage_origin.x, -100000.0f, 100000.0f,
                               [](auto &env) -> f32 & { return env._cloud_coverage_origin.x; });
            add_coverage_field("Origin Z (m)", component->_cloud_coverage_origin.y, -100000.0f, 100000.0f,
                               [](auto &env) -> f32 & { return env._cloud_coverage_origin.y; });
            add_coverage_field("Map Size (m)", component->_cloud_coverage_size, 1000.0f, 200000.0f,
                               [](auto &env) -> f32 & { return env._cloud_coverage_size; });
            auto *paint_hint = coverage_content->AddChild<UI::Text>("Paint in SceneView with Coverage Paint. The source image is read-only.");
            paint_hint->SetAutoWrap(true);
            StyleEditorText(paint_hint, true);
            auto *reset = AddButtonRow(coverage_content, "Paint Layer", "Reset Overrides");
            reset->OnMouseClick() += [this, editor_context](UI::UIEvent &event)
            {
                const auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>();
                if (!env)
                    return;
                const auto *id = editor_context._scene->FindEntityGuid(editor_context._entity);
                if (id && Render::ReadCloudCoveragePreview(*editor_context._scene, *id))
                    return;
                event._is_handled = EditComponentMember<ECS::EnvironmentComponent, String>(
                    _edit_session, editor_context, "cloud_coverage_paint", "Clear Cloud Coverage Paint", false,
                    &ECS::EnvironmentComponent::_cloud_coverage_paint, [](String &value) { value.clear(); });
            };
        }

        auto *preview_panel = context._content->AddChild<UI::CollapsibleView>("Scene Preview");
        preview_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *preview_content = static_cast<UI::VerticalBox *>(preview_panel->GetContent()->AddChild<UI::VerticalBox>());
        preview_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));

        auto *preview_source = AddDropdownRow(preview_content, "Texture", {"Original", "IBL Diffuse", "IBL Specular"});
        preview_source->SetSelectedIndex(std::clamp(component->_src_type, 0, 2), false);
        preview_source->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index > 2)
                return;
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "src_type", "Preview Texture", false, &ECS::EnvironmentComponent::_src_type,
                [index](i32 &field) { field = std::clamp(index, 0, 2); });
        };
        AddFloatSliderRow(preview_content, "Mip", 0.0f, kPreviewMaxMip,
                          std::clamp(component->_mipmap, 0.0f, kPreviewMaxMip), [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::EnvironmentComponent>(_edit_session, editor_context,
                "mipmap", "Mip", true, &ECS::EnvironmentComponent::_mipmap,
                [value](f32 &field) { field = std::clamp(value, 0.0f, kPreviewMaxMip); });
        });
        _edit_session.BindContent(context._content);
    }

    bool EnvironmentComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
    {
        auto *component = context.GetComponent<ECS::EnvironmentComponent>();
        return component != nullptr && (component->_source != _cached_source ||
            component->_default_weather_preset != _cached_default_weather_preset ||
            component->_clouds._region_count != _cached_cloud_region_count ||
            component->_cloud_structure_selected_region != _cached_cloud_region_selection ||
            component->_cloud_coverage_mode != _cached_cloud_coverage_mode ||
            component->_cloud_coverage_texture != _cached_cloud_coverage_texture ||
            component->_aerosol_weather_texture != _cached_aerosol_weather_texture ||
            (component->_cloud_coverage_mode == 2u && (
                component->_clouds._coverage_remap_mode != _cached_coverage_remap_mode ||
                !SameCoverageThreshold(component->_clouds._coverage_remap_min, _cached_coverage_remap_min) ||
                !SameCoverageThreshold(component->_clouds._coverage_remap_max, _cached_coverage_remap_max))));
    }
}
