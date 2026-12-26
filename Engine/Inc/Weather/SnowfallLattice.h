#ifndef AILU_SNOWFALL_LATTICE_H
#define AILU_SNOWFALL_LATTICE_H

// Shared CPU/compute contract: original 32 slots per 3m cell = one density layer.
#define AL_SNOW_DENSITY_LAYER_SLOTS 32u
#define AL_SNOW_DENSITY_FADE_WIDTH (1.0f / 32.0f)
#ifdef __cplusplus
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace Ailu::Snowfall
{
    inline constexpr float kDefaultDensityMultiplier = 1.0f;
    inline constexpr float kMaxDensityMultiplier = 16.0f;
    inline constexpr float kDefaultSizeMeters = 0.022f;
    inline constexpr float kMinSizeMeters = 0.005f;
    inline constexpr float kMaxSizeMeters = 0.060f;
    inline constexpr float kDefaultFallSpeedMps = 1.2f;
    inline constexpr float kMinFallSpeedMps = 0.1f;
    inline constexpr float kMaxFallSpeedMps = 5.0f;
    inline constexpr float kDefaultFlutterMeters = 0.12f;
    inline constexpr float kMaxFlutterMeters = 0.5f;
    inline constexpr double kCellSizeMeters = 3.0;
    inline constexpr float kViewRadiusMeters = 12.0f;
    inline constexpr std::uint32_t kSceneDomainParticleBudget = 524288u;
    inline constexpr std::uint32_t kMaxSceneDomains = 4u;

    inline float FiniteClamp(float value, float fallback, float lo, float hi)
    {
        return std::clamp(std::isfinite(value) ? value : fallback, lo, hi);
    }
    inline float DensityMultiplier(float value) { return FiniteClamp(value,kDefaultDensityMultiplier,0.0f,kMaxDensityMultiplier); }
    inline float SizeMeters(float value) { return FiniteClamp(value,kDefaultSizeMeters,kMinSizeMeters,kMaxSizeMeters); }
    inline float FallSpeedMps(float value) { return FiniteClamp(value,kDefaultFallSpeedMps,kMinFallSpeedMps,kMaxFallSpeedMps); }
    inline float FlutterMeters(float value) { return FiniteClamp(value,kDefaultFlutterMeters,0.0f,kMaxFlutterMeters); }
    // Snapshot precipitation has already had the weather master weight applied.
    inline float DensityLayers(float effective_precipitation, float snow_fraction, float multiplier)
    {
        return FiniteClamp(effective_precipitation,0.0f,0.0f,1.0f)*FiniteClamp(snow_fraction,0.0f,0.0f,1.0f)*DensityMultiplier(multiplier);
    }
    inline float NominalParticlesPerCubicMeter(float layers)
    {
        return layers*AL_SNOW_DENSITY_LAYER_SLOTS/static_cast<float>(kCellSizeMeters*kCellSizeMeters*kCellSizeMeters);
    }
    inline std::uint32_t SlotsForLayers(float layers)
    {
        if (!std::isfinite(layers) || layers<=0.0f) return 0u;
        return static_cast<std::uint32_t>(std::ceil(std::min(layers,kMaxDensityMultiplier)))*AL_SNOW_DENSITY_LAYER_SLOTS;
    }
    // Immutable per-slot layer; allocation growth never changes the earlier slots.
    inline float LayerOpacity(std::uint32_t slot, float occupancy, float layers)
    {
        const float f=std::clamp(layers-static_cast<float>(slot/AL_SNOW_DENSITY_LAYER_SLOTS),0.0f,1.0f);
        if (f<=0.0f || f>=1.0f) return f;
        return std::clamp((f-occupancy)/std::min(AL_SNOW_DENSITY_FADE_WIDTH,std::max(1.0f-occupancy,1e-6f)),0.0f,1.0f);
    }
    // The disjoint cell-volume bound at both (17m,256) and (13m,512)
    // fits the 524288 quota even at maximum size/flutter. View fade stays 12m.
    inline constexpr float DomainRadiusCap(std::uint32_t slots)
    {
        return slots>8u*AL_SNOW_DENSITY_LAYER_SLOTS ? 13.0f : 17.0f;
    }
    // Future ticks only: no total-elapsed-time * delta-speed position jump.
    inline bool IntegrateFall(double &displacement_m,std::uint64_t ticks,double step_s,float speed_mps)
    {
        if (!std::isfinite(displacement_m)||displacement_m<0.0||!std::isfinite(step_s)||step_s<=0.0||
            !std::isfinite(speed_mps)||speed_mps<0.0f) return false;
        const double next=std::fma(static_cast<double>(speed_mps),static_cast<double>(ticks)*step_s,displacement_m);
        if (!std::isfinite(next)) return false;
        displacement_m=next;
        return true;
    }
}
#endif
#endif
