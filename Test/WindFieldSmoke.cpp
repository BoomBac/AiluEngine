#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Math/Vector.hpp"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Render/RenderingData.h"
#include "Render/ShaderInterop.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/EntitySerializer.h"
#include "Scene/Scene.h"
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

        const ECS::Entity clone = EntitySerializer::CloneEntity(scene, entity);
        const auto *cloned_wind = registry.GetComponent<WindGlobalComponent>(clone);
        Require(cloned_wind != nullptr && Near(cloned_wind->_speed, 8.0f),
                "entity clone must copy global wind component");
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
