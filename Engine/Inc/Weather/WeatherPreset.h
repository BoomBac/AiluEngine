#pragma once
#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Weather/WeatherTypes.h"
#include "generated/WeatherPreset.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API WeatherPresetSettings
    {
        GENERATED_BODY()
        APROPERTY()
        String _preset_name = "Clear";
        APROPERTY()
        WeatherState _state;
        APROPERTY()
        f32 _default_transition_seconds = 2.0f;
        APROPERTY()
        f32 _accumulation_rate = 0.0f;
        APROPERTY()
        f32 _melt_rate = 0.0f;
    };
    ACLASS()
    class AILU_API WeatherPreset : public Object
    {
        GENERATED_BODY()
    public:
        WeatherPreset() : Object("WeatherPreset") {}
        explicit WeatherPreset(const String &name) : Object(name) {}
        const WeatherPresetSettings &Settings() const { return _settings; }
        void SetSettings(const WeatherPresetSettings &settings);
    private:
        WeatherPresetSettings _settings;
    };
    ACLASS()
    class AILU_API WeatherPresetDocument : public Object
    {
        GENERATED_BODY()
    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        WeatherPresetSettings _settings;
    };
}

