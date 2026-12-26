#include "Assets/Documents/SceneDocuments.h"
#include "Assets/AssetReferences.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/Vector.hpp"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/RenderingData.h"
#include "Render/M4AtmosphereSettings.h"
#include "Render/ShaderInterop.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
#include "Weather/WeatherController.h"
#include "Scene/WindField.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::SceneManagement;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(f32 actual, f32 expected)
    {
        return std::abs(actual - expected) < 1.0e-4f;
    }

    bool Finite(const Vector3f &value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    void CheckEvaluation()
    {
        WindFieldSnapshot snapshot{};
        const WindFieldSample inactive = EvaluateGlobalWind(snapshot, Vector3f(1.0f, 2.0f, 3.0f));
        Require(inactive._velocity == Vector3f::kZero && inactive._turbulence == 0.0f, "inactive wind must evaluate to zero");

        snapshot._has_global_wind = true;
        snapshot._direction = Vector3f(0.0f, 0.0f, 0.0f);
        snapshot._speed = 2.0f;
        const WindFieldSample zero_direction = EvaluateGlobalWind(snapshot, Vector3f(1.0f, 2.0f, 3.0f));
        Require(Finite(zero_direction._velocity) && zero_direction._velocity == Vector3f::kZero,
                "zero direction must not divide by zero");

        snapshot._direction = Vector3f(1.0f, 0.0f, 0.0f);
        snapshot._gust_strength = 0.0f;
        snapshot._turbulence = 0.0f;
        snapshot._gust_spatial_frequency = 0.0f;
        const WindFieldSample base = EvaluateGlobalWind(snapshot, Vector3f::kZero);
        Require(Near(base._velocity.x, 2.0f) && Near(base._velocity.y, 0.0f) && Near(base._velocity.z, 0.0f),
                "base wind must follow normalized direction and speed");

        snapshot._direction = NormalizeWindDirection(Vector3f(1.0f, 0.0f, 0.35f));
        snapshot._gust_strength = 0.5f;
        snapshot._turbulence = 0.25f;
        snapshot._gust_spatial_frequency = 0.15f;
        snapshot._cur_advection = Vector3f(0.4f, 0.0f, 0.1f);
        snapshot._cur_gust_phase = 0.7f;
        const WindFieldSample first = EvaluateGlobalWind(snapshot, Vector3f::kZero);
        const WindFieldSample first_repeat = EvaluateGlobalWind(snapshot, Vector3f::kZero);
        const WindFieldSample distant = EvaluateGlobalWind(snapshot, Vector3f(12.0f, 3.0f, 4.0f));
        Require(Finite(first._velocity) && Finite(distant._velocity), "global wind sample must stay finite");
        Require(first._velocity == first_repeat._velocity && first._turbulence == 0.25f, "global wind query must be deterministic");
        Require(!(first._velocity == distant._velocity), "gust and light spatial variation must depend on position");
    }

    void CheckSceneLifecycleAndSerialization()
    {
        AssetSystem resource_manager;
        SceneMgr manager;
        auto source = MakeRef<Scene>("WindSmoke", false);
        Scene &scene = *source;
        manager.OpenTemporaryScene(source);
        Require(!scene.GetWindFieldSnapshot()._has_global_wind, "new scene must have no global wind");

        const ECS::Entity entity = scene.AddObject("Wind");
        auto &registry = scene.GetRegister();
        auto &component = registry.AddComponent<WindGlobalComponent>(entity);
        Require(component._enabled && Near(component._speed, 2.0f) && Near(component._gust_frequency, 0.6f),
                "wind component defaults must be preserved");
        Require(!scene.GetWindFieldSnapshot()._has_global_wind, "snapshot updates on the scene update lifecycle");

        component._direction = Vector3f(0.0f, 0.0f, 1.0f);
        component._speed = 2.0f;
        component._gust_strength = 0.0f;
        component._gust_frequency = 0.5f;
        component._gust_spatial_frequency = 0.0f;
        component._turbulence = 0.0f;
        component._cloud_speed_scale = 1.5f;

        manager.Update(0.5f);
        const WindFieldSnapshot &first = scene.GetWindFieldSnapshot();
        Require(first._has_global_wind && Near(first._direction.z, 1.0f) && Near(first._speed, 2.0f),
                "scene snapshot must expose normalized direction and speed");
        Require(Near(first._cur_advection.z, 1.0f) && Near(first._prev_advection.z, 0.0f),
                "scene update must integrate advection");
        Require(Near(first._cur_gust_phase, 0.25f) && Near(first._prev_gust_phase, 0.0f),
                "scene update must integrate gust phase");
        Require(Near(first._cloud_speed_scale, 1.5f), "scene snapshot must retain cloud speed scale");

        manager.LateUpdate(0.5f, 0.0f);
        const WindFieldSnapshot &after_late = scene.GetWindFieldSnapshot();
        Require(Near(after_late._cur_advection.z, 1.0f) && Near(after_late._prev_advection.z, 0.0f),
                "LateUpdate after Update must not advance wind twice");

        component._speed = 1.0f;
        manager.Update(0.5f);
        const WindFieldSnapshot &speed_change = scene.GetWindFieldSnapshot();
        Require(Near(speed_change._prev_advection.z, 1.0f) && Near(speed_change._cur_advection.z, 1.5f),
                "speed change must continue integrated advection");
        Require(Near(speed_change._prev_gust_phase, 0.25f) && Near(speed_change._cur_gust_phase, 0.5f),
                "gust phase must continue across frames");

        manager.Update(0.0f);
        const WindFieldSnapshot &paused = scene.GetWindFieldSnapshot();
        Require(Near(paused._cur_advection.z, 1.5f) && Near(paused._prev_advection.z, 1.5f) &&
                    Near(paused._cur_gust_phase, 0.5f) && Near(paused._prev_gust_phase, 0.5f),
                "zero dt must preserve current values and clear deltas");
        manager.LateUpdate(0.0f, 0.0f);

        component._enabled = false;
        manager.Update(0.1f);
        const WindFieldSnapshot &disabled = scene.GetWindFieldSnapshot();
        Require(!disabled._has_global_wind && disabled._speed == 0.0f && disabled._cur_advection == Vector3f::kZero &&
                    disabled._prev_advection == Vector3f::kZero && disabled._cur_gust_phase == 0.0f,
                "disabled wind component must clear the snapshot");
        manager.LateUpdate(0.1f, 0.0f);

        component._enabled = true;
        component._direction = Vector3f(1.0f, 0.0f, 0.0f);
        component._speed = 4.0f;
        component._gust_frequency = 0.25f;
        manager.LateUpdate(0.25f, 0.0f);
        const WindFieldSnapshot &late_only = scene.GetWindFieldSnapshot();
        Require(late_only._has_global_wind && Near(late_only._cur_advection.x, 1.0f) &&
                    Near(late_only._prev_advection.x, 0.0f) && Near(late_only._cur_gust_phase, 0.0625f),
                "LateUpdate-only lifecycle must advance wind");

        component._speed = 8.0f;
        scene.PrepareForRender();
        const WindFieldSnapshot &prepared = scene.GetWindFieldSnapshot();
        Require(Near(prepared._speed, 8.0f) && Near(prepared._cur_advection.x, 1.0f) &&
                    Near(prepared._prev_advection.x, 0.0f),
                "PrepareForRender must refresh parameters without advancing time");

        Render::SceneRenderData render_data{};
        render_data._wind_field = prepared;
        Require(render_data._wind_field._has_global_wind && Near(render_data._wind_field._speed, 8.0f),
                "SceneRenderData must carry the wind snapshot by value");

        SceneEntityDocument document = EntitySerializer::BuildEntityDocument(scene, entity);
        Require(document._has_wind_global_component && Near(document._wind_global_component._speed, 8.0f),
                "scene entity document must capture global wind");
        JsonArchive writer;
        const String name = "entity";
        SerializerWrapper<SceneEntityDocument>::Serialize(&document, writer, &name);
        JsonArchive reader;
        Require(reader.LoadFromString(writer.SaveToString()), "wind entity JSON must load");
        SceneEntityDocument loaded;
        SerializerWrapper<SceneEntityDocument>::Deserialize(&loaded, reader, &name);
        Require(loaded._has_wind_global_component && loaded._unknown_component_fields.empty() &&
                    Near(loaded._wind_global_component._speed, 8.0f) &&
                    Near(loaded._wind_global_component._direction.x, 1.0f) &&
                    Near(loaded._wind_global_component._cloud_speed_scale, 1.5f),
                "global wind component must round-trip through JSON");

        auto &environment = registry.AddComponent<EnvironmentComponent>(entity);
        Require(environment._clouds._region_count == 0u, "legacy scenes default to no authored cloud regions");
        Require(!environment._clouds._cloud_coverage_wind_advection,
                "legacy cloud coverage advection defaults off");
        Require(!environment._clouds._aerosol_weather_enabled &&
                environment._aerosol_weather_texture.IsEmpty(), "legacy aerosol default disabled");
        environment._clouds._aerosol_weather_enabled = true;
        environment._aerosol_weather_texture = Guid("ba286213-1a5a-4714-8f81-683dc4abcc98");
        environment._clouds._aerosol_world_min_x = -9123.f;
        environment._clouds._aerosol_world_min_z = -321.f;
        environment._clouds._aerosol_world_size_x = 31234.f;
        environment._clouds._aerosol_world_size_z = 29012.f;
        environment._clouds._aerosol_extinction_max = .00031f;
        environment._clouds._aerosol_height_offset = 42.f;
        environment._clouds._aerosol_center_height_range = 1234.f;
        environment._clouds._aerosol_half_width_range = 2345.f;
        environment._clouds._aerosol_scattering_albedo = .91f;
        environment._clouds._region_count = 2u;
        const auto stock_medium = Render::ResolveAtmosphereMedium(environment._clouds,true);
        Require(Near(stock_medium._mie.x,3.996f) && Near(stock_medium._mie.y,.444f), "current atmosphere default scattering and absorption coefficients");
        environment._clouds._m4_airlight = true;
        Require(Render::ResolveAtmosphereMedium(environment._clouds,true) == stock_medium,
                "M4 transport does not alter physical atmosphere coefficients");
        environment._clouds._m4_air_shadow = false;
        environment._clouds._m4_surface_shadow = false;
        environment._clouds._m4_mie_scattering_scale = 3.25f;
        environment._clouds._m4_mie_ssa = 0.73f;
        environment._clouds._atmosphere_rayleigh_scale = 1.4f;
        environment._clouds._atmosphere_rayleigh_height_km = 9.0f;
        environment._clouds._atmosphere_mie_height_km = 1.6f;
        environment._clouds._atmosphere_mie_g = 0.7f;
        environment._clouds._atmosphere_ozone_scale = 0.8f;
        environment._clouds._atmosphere_ozone_center_km = 22.0f;
        environment._clouds._atmosphere_ozone_half_width_km = 10.0f;
        environment._clouds._atmosphere_ground_albedo = 0.46f;
        environment._clouds._cloud_high_quality = true;
        environment._clouds._low_sun_cloud_self_shadow = true;
        environment._clouds._unified_cloud_sun_scattering = true;
        environment._clouds._cloud_underside_fill = 0.42f;
        environment._clouds._cloud_airlight_distance = 4567.0f;
        environment._clouds._cloud_airlight_density = 0.0123f;
        environment._clouds._cloud_airlight_height_falloff = 0.0031f;
        environment._clouds._cloud_airlight_anisotropy = 0.31f;
        environment._clouds._coverage_remap_mode = 2u;
        environment._clouds._coverage_remap_min = 0.19f;
        environment._clouds._coverage_remap_max = 0.83f;
        environment._clouds._cloud_coverage_wind_advection = true;
        environment._clouds.Region(0)._center_xz = Vector2f(2100.0f, -2200.0f);
        environment._clouds.Region(0)._half_extent_xz = Vector2f(1500.0f, 900.0f);
        environment._clouds.Region(1)._base = 2200.0f;
        environment._clouds.Region(1)._thickness = 780.0f;
        environment._clouds.Region(1)._coverage = 0.72f;
        environment._clouds.Region(1)._type = 0.8f;
        environment._clouds.Region(1)._density = 0.18f;
        document = EntitySerializer::BuildEntityDocument(scene, entity);
        JsonArchive cloud_writer;
        SerializerWrapper<SceneEntityDocument>::Serialize(&document, cloud_writer, &name);
        JsonArchive cloud_reader;
        Require(cloud_reader.LoadFromString(cloud_writer.SaveToString()), "cloud region entity JSON must load");
        SceneEntityDocument loaded_cloud;
        SerializerWrapper<SceneEntityDocument>::Deserialize(&loaded_cloud, cloud_reader, &name);
        const auto &clouds = loaded_cloud._environment_component._clouds;
        Require(clouds._aerosol_weather_enabled &&
                loaded_cloud._environment_component._aerosol_weather_texture_guid == environment._aerosol_weather_texture.ToString(),
                "roundtrip aerosol enable and texture reference");
        Require(Near(clouds._aerosol_world_min_x, -9123.f) && Near(clouds._aerosol_world_min_z, -321.f) &&
                Near(clouds._aerosol_world_size_x, 31234.f) && Near(clouds._aerosol_world_size_z, 29012.f) &&
                std::abs(clouds._aerosol_extinction_max - .00031f) < 1e-8f &&
                Near(clouds._aerosol_height_offset, 42.f) &&
                Near(clouds._aerosol_center_height_range, 1234.f) && Near(clouds._aerosol_half_width_range, 2345.f) &&
                Near(clouds._aerosol_scattering_albedo, .91f), "roundtrip aerosol world and profile");
        SceneAssetDocument aerosol_doc;
        aerosol_doc._entities.push_back(loaded_cloud);
        const auto aerosol_guid = environment._aerosol_weather_texture;
        aerosol_doc._header._dependencies.emplace_back(aerosol_guid, EAssetDependencyType::kRuntime);
        bool saw_aerosol = false;
        for (const auto &reference : ExtractSceneAssetReferences(aerosol_doc))
            if (reference._guid == aerosol_guid)
            {
                saw_aerosol = true;
                Require(reference._kind == EAssetReferenceKind::kOptionalRuntime,
                        "cached aerosol dependency must stay optional on typed extraction");
            }
        Require(saw_aerosol, "aerosol reference must remain in dependency graph");
        aerosol_doc._entities[0]._environment_component._cloud_coverage_texture_guid = aerosol_guid.ToString();
        bool saw_required = false;
        for (const auto &reference : ExtractSceneAssetReferences(aerosol_doc))
            if (reference._guid == aerosol_guid && reference._kind == EAssetReferenceKind::kRuntimeRequired)
                saw_required = true;
        Require(saw_required, "other required use of same GUID must not be weakened");
        Require(clouds._m4_airlight == true, "roundtrip _m4_airlight");
        Require(clouds._m4_air_shadow == false, "roundtrip _m4_air_shadow");
        Require(clouds._m4_surface_shadow == false, "roundtrip _m4_surface_shadow");
        Require(Near(clouds._m4_mie_scattering_scale, 3.25f), "roundtrip _m4_mie_scattering_scale");
        Require(Near(clouds._m4_mie_ssa, 0.73f), "roundtrip _m4_mie_ssa");
        Require(Near(clouds._atmosphere_rayleigh_scale, 1.4f), "roundtrip _atmosphere_rayleigh_scale");
        Require(Near(clouds._atmosphere_rayleigh_height_km, 9.0f), "roundtrip _atmosphere_rayleigh_height_km");
        Require(Near(clouds._atmosphere_mie_height_km, 1.6f), "roundtrip _atmosphere_mie_height_km");
        Require(Near(clouds._atmosphere_mie_g, 0.7f), "roundtrip _atmosphere_mie_g");
        Require(Near(clouds._atmosphere_ozone_scale, 0.8f), "roundtrip _atmosphere_ozone_scale");
        Require(Near(clouds._atmosphere_ozone_center_km, 22.0f), "roundtrip _atmosphere_ozone_center_km");
        Require(Near(clouds._atmosphere_ozone_half_width_km, 10.0f), "roundtrip _atmosphere_ozone_half_width_km");
        Require(Near(clouds._atmosphere_ground_albedo, 0.46f), "roundtrip _atmosphere_ground_albedo");
        Require(clouds._cloud_high_quality == true, "roundtrip _cloud_high_quality");
        Require(clouds._low_sun_cloud_self_shadow == true, "roundtrip _low_sun_cloud_self_shadow");
        Require(clouds._unified_cloud_sun_scattering == true, "roundtrip _unified_cloud_sun_scattering");
        Require(Near(clouds._cloud_underside_fill, 0.42f), "roundtrip _cloud_underside_fill");
        Require(Near(clouds._cloud_airlight_distance, 4567.0f), "roundtrip _cloud_airlight_distance");
        Require(Near(clouds._cloud_airlight_density, 0.0123f), "roundtrip _cloud_airlight_density");
        Require(Near(clouds._cloud_airlight_height_falloff, 0.0031f), "roundtrip _cloud_airlight_height_falloff");
        Require(Near(clouds._cloud_airlight_anisotropy, 0.31f), "roundtrip _cloud_airlight_anisotropy");
        Require(clouds._coverage_remap_mode == 2u, "roundtrip _coverage_remap_mode");
        Require(Near(clouds._coverage_remap_min, 0.19f), "roundtrip _coverage_remap_min");
        Require(Near(clouds._coverage_remap_max, 0.83f), "roundtrip _coverage_remap_max");
        Require(clouds._cloud_coverage_wind_advection == true, "roundtrip _cloud_coverage_wind_advection");
        Require(loaded_cloud._has_environment_component && clouds._region_count == 2u &&
                    clouds.Region(0)._center_xz == Vector2f(2100.0f, -2200.0f) &&
                    clouds.Region(0)._half_extent_xz == Vector2f(1500.0f, 900.0f) &&
                    Near(clouds.Region(1)._base, 2200.0f) && Near(clouds.Region(1)._thickness, 780.0f) &&
                    Near(clouds.Region(1)._coverage, 0.72f) && Near(clouds.Region(1)._type, 0.8f) &&
                    Near(clouds.Region(1)._density, 0.18f) && clouds._cloud_coverage_wind_advection &&
                    loaded_cloud._has_wind_global_component,
                "authored cloud settings and shared wind must round-trip in the same scene entity");

        const ECS::Entity clone = EntitySerializer::CloneEntity(scene, entity);
        const auto *cloned_environment = registry.GetComponent<EnvironmentComponent>(clone);
        Require(cloned_environment != nullptr && cloned_environment->_clouds._region_count == 2u &&
                    cloned_environment->_clouds._cloud_coverage_wind_advection &&
                    Near(cloned_environment->_clouds.Region(1)._density, 0.18f),
                "entity clone must retain authored clouds");
        const auto *cloned_wind = registry.GetComponent<WindGlobalComponent>(clone);
        Require(cloned_wind != nullptr && Near(cloned_wind->_speed, 8.0f),
                "entity clone must copy global wind component");

        const Guid preset_guid("44c17ca3-3e23-4d1f-9a0e-66b382fd329e");
        auto *authored_environment = registry.GetComponent<EnvironmentComponent>(entity);
        Require(authored_environment->_default_weather_preset.IsEmpty(),"old scene defaults to empty weather preset");
        authored_environment->_default_weather_preset = preset_guid;
        auto weather_doc = EntitySerializer::BuildEntityDocument(scene,entity);
        Require(weather_doc._environment_component._default_weather_preset_guid == preset_guid.ToString(),"weather preset serialization");
        authored_environment->_default_weather_preset = Guid::EmptyGuid();
        const auto before_weather = scene.GetWindFieldSnapshot();
        const auto authored_speed = registry.GetComponent<WindGlobalComponent>(entity)->_speed;
        WeatherState weather;
        weather._override_weight = 1.0f;
        weather._wind_override_weight = 1.0f;
        weather._wind_direction = Vector3f(1,0,0);
        weather._wind_speed = 12.0f;
        scene.GetWeatherController().SetManualOverride(weather);
        manager.Update(.25f);
        const auto during_weather = scene.GetWindFieldSnapshot();
        Require(Near(during_weather._speed,12.0f) && Near(registry.GetComponent<WindGlobalComponent>(entity)->_speed,authored_speed),"weather overrides wind without mutation");
        Require(during_weather._prev_advection == before_weather._cur_advection,"weather retains previous wind position");
        manager.LateUpdate(.25f,0);
        Require(scene.GetWindFieldSnapshot()._cur_advection == during_weather._cur_advection,"weather no double tick");
        scene.GetWeatherController().ClearOverride();
        manager.Update(.25f);
        Require(Near(scene.GetWindFieldSnapshot()._speed,authored_speed) && !scene.GetWeatherSnapshot()._active,"clear restores base");
        manager.CloseTemporaryScene();
    }
}// namespace

int main()
{
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    bool success = false;
    try
    {
        Enum::InitTypeInfo();
        CheckEvaluation();
        CheckSceneLifecycleAndSerialization();
        success = true;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "WindFieldSmoke failed: " << exception.what() << '\n';
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    if (!success)
        return 1;
    std::cout << "PASS: global wind evaluation, scene lifecycle, snapshot extraction and serialization\n";
    return 0;
}
