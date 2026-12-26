#include "Weather/WeatherController.h"
#include "Weather/WeatherPreset.h"
#include "Weather/WeatherBindings.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

using namespace Ailu;
namespace
{
    void Check(bool ok, const char *text) { if (!ok) throw std::runtime_error(text); }
    bool Near(f32 a, f32 b, f32 e=1e-5f) { return std::abs(a-b)<e; }
    void TestCore()
    {
        WeatherController a,b;
        Check(!a.Snapshot()._active,"default inactive");
        Check(a.State()._snowflake_lighting && a.Snapshot()._snowflake_lighting,"default snowflake lighting enabled");
        WeatherState target;
        target._override_weight=1; target._cloud_override_weight=0.5f; target._cloud_coverage=0.8f;
        target._wind_override_weight=0.75f; target._wind_direction={1,0,0}; target._wind_speed=10;
        a.SetManualOverride(target,2); b.SetManualOverride(target,2);
        a.Update(1); for (u32 i=0;i<10;i++) b.Update(.1f);
        Check(Near(a.State()._override_weight,0.5f)&&Near(a.Snapshot()._cloud_weight,b.Snapshot()._cloud_weight),"time independent transition");
        a.SetPaused(true); a.Update(10); Check(Near(a.State()._override_weight,0.5f),"pause");
        a.SetPaused(false); a.Update(1); Check(Near(a.State()._override_weight,1),"finish target");
        Check(Near(a.Snapshot()._cloud_weight,0.5f),"effective cloud weight");
        a.ClearOverride(0); Check(!a.Snapshot()._active,"clear");
        const auto opposite = WeatherBindings::BlendDirection({1,0,0},{-1,0,0},.5f);
        Check(Near(static_cast<f32>(std::sqrt(opposite.x*opposite.x+opposite.y*opposite.y+opposite.z*opposite.z)),1),"opposite wind finite");
        target._wind_direction={std::numeric_limits<f32>::quiet_NaN(),0,0};
        target._precipitation_rate=3; target._fog_density=-1;
        a.SetManualOverride(target); Check(a.Snapshot()._wind_weight==0 && a.Snapshot()._precipitation_rate==1 && a.Snapshot()._fog_density==0,"sanitized");
        a.Reset();
        WeatherState snowfall;
        snowfall._override_weight=.5f;
        snowfall._precipitation_rate=.8f;
        snowfall._snow_fraction=.25f;
        snowfall._snow_particle_density_multiplier=8.0f;
        snowfall._snow_particle_size_m=.04f;
        snowfall._snow_fall_speed_mps=2.0f;
        snowfall._snow_flutter_amplitude_m=.3f;
        snowfall._snow_3d_tumbling=true;
        snowfall._snowflake_lighting=false;
        const auto snapshot=WeatherBindings::BuildSnapshot(snowfall);
        Check(Near(snapshot._precipitation_rate,.4f) &&
              Near(Snowfall::DensityLayers(snapshot._precipitation_rate,snapshot._snow_fraction,snapshot._snow_particle_density_multiplier),.8f),
              "precipitation master applied exactly once to appearance density");
        Check(Near(snapshot._snow_particle_size_m,.04f)&&Near(snapshot._snow_fall_speed_mps,2.0f)&&
              Near(snapshot._snow_flutter_amplitude_m,.3f)&&snapshot._snow_3d_tumbling && !snapshot._snowflake_lighting,"appearance copied");
        const auto transition=WeatherBindings::Interpolate(WeatherState{},snowfall,.5f);
        Check(Near(transition._snow_particle_density_multiplier,4.5f)&&Near(transition._snow_particle_size_m,.031f)&&
              Near(transition._snow_fall_speed_mps,1.6f)&&Near(transition._snow_flutter_amplitude_m,.21f)&&!transition._snow_3d_tumbling && transition._snowflake_lighting,"appearance interpolated; mode remains source until endpoint");
        const auto completed=WeatherBindings::Interpolate(WeatherState{},snowfall,1.f);
        Check(completed._snow_3d_tumbling && !completed._snowflake_lighting,"mode switches at completed preset");
        auto bad=snowfall;
        bad._snow_particle_density_multiplier=std::numeric_limits<f32>::quiet_NaN();
        bad._snow_particle_size_m=-5.0f;
        bad._snow_fall_speed_mps=100.0f;
        bad._snow_flutter_amplitude_m=std::numeric_limits<f32>::infinity();
        const auto sanitized=WeatherBindings::Sanitize(bad);
        Check(Near(sanitized._snow_particle_density_multiplier,1.0f)&&Near(sanitized._snow_particle_size_m,.005f)&&
              Near(sanitized._snow_fall_speed_mps,5.0f)&&Near(sanitized._snow_flutter_amplitude_m,.12f),"appearance sanitize");
        JsonArchive legacy_reader;
        Check(legacy_reader.LoadFromString(R"({"_settings":{"_state":{"_snow_fraction":1.0,"_precipitation_rate":0.35}}})"),"legacy weather JSON");
        WeatherPresetDocument legacy;
        for(auto &property:legacy.GetType()->GetProperties()) property.Deserialize(&legacy,legacy_reader);
        const auto legacy_state=legacy._settings._state;
        Check(Near(legacy_state._snow_fraction,1.f)&&Near(legacy_state._precipitation_rate,.35f)&&
              Near(legacy_state._snow_particle_density_multiplier,1.0f)&&Near(legacy_state._snow_particle_size_m,.022f)&&
              Near(legacy_state._snow_fall_speed_mps,1.2f)&&Near(legacy_state._snow_flutter_amplitude_m,.12f)&&!legacy_state._snow_3d_tumbling && legacy_state._snowflake_lighting,"legacy missing-field defaults");
        auto preset=MakeRef<WeatherPreset>();
        WeatherPresetSettings settings; settings._state._override_weight=1; settings._state._temperature=-5;
        settings._state._precipitation_rate=.5f; settings._state._snow_fraction=1; settings._accumulation_rate=.1f;
        preset->SetSettings(settings);
        a.SetPreset(preset,0); a.Update(2); Check(Near(a.State()._snow_accumulation,.1f),"natural accumulation");
        settings._state._precipitation_rate=0; settings._melt_rate=.01f; preset->SetSettings(settings);
        a.SetPreset(preset,0); a.Update(1); Check(Near(a.State()._snow_accumulation,.09f),"snow stops while accumulation remains");
        a.SetAccumulationLocked(true,.4f); a.Update(20); Check(Near(a.State()._snow_accumulation,.4f),"locked accumulation");
        a.ClearOverride(); Check(!a.Snapshot()._active,"clear unlock");
        WeatherPresetDocument doc;
        doc._settings=settings;
        doc._settings._state._snow_particle_density_multiplier=8;
        doc._settings._state._snow_particle_size_m=.04f;
        doc._settings._state._snow_fall_speed_mps=2.0f;
        doc._settings._state._snow_flutter_amplitude_m=.3f;
        doc._settings._state._snow_3d_tumbling=true;
        doc._settings._state._snowflake_lighting=false;
        JsonArchive archive;
        for(auto &property:doc.GetType()->GetProperties()) property.Serialize(&doc,archive);
        JsonArchive reader; Check(reader.LoadFromString(archive.SaveToString()),"document encode");
        WeatherPresetDocument copy;
        for(auto &property:copy.GetType()->GetProperties()) property.Deserialize(&copy,reader);
        Check(Near(copy._settings._state._temperature,-5)&&Near(copy._settings._state._snow_fraction,1),"document roundtrip");
        const auto &s=copy._settings._state;
        Check(Near(s._snow_particle_density_multiplier,8)&&Near(s._snow_particle_size_m,.04f)&&
              Near(s._snow_fall_speed_mps,2.0f)&&Near(s._snow_flutter_amplitude_m,.3f)&&s._snow_3d_tumbling && !s._snowflake_lighting,"appearance document roundtrip");
    }
}
int main()
{
    LogMgr::Init(); Allocator::Init(); int code=0;
    try { TestCore(); std::puts("WeatherSystemSmoke PASS"); }
    catch (const std::exception &e) { std::fprintf(stderr,"WeatherSystemSmoke FAIL: %s\n",e.what()); code=1; }
    Allocator::Shutdown(); LogMgr::Shutdown(); return code;
}

