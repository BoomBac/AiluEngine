#pragma once
#ifndef __POSTPROCESS_SETTINGS_H__
#define __POSTPROCESS_SETTINGS_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/ALMath.hpp"
#include "generated/PostprocessSettings.gen.h"

namespace Ailu
{
    namespace SceneManagement
    {
        class Scene;
    }
}

namespace Ailu
{
namespace Render
{
    AENUM()
    enum class EToneMappingMode
    {
        kNone = 0,
        kAces = 1,
        kAgx = 2,
        kStandard = 3,
        kFilmic = 4
    };

    AENUM()
    enum class EDisplayOutput
    {
        kSdrSrgb,
        kHdrScRgb,
        kHdr10Pq
    };

    ASTRUCT()
    struct AILU_API BloomSettings
    {
        GENERATED_BODY()

        APROPERTY()
        bool _enabled = true;

        APROPERTY()
        f32 _intensity = 0.35f;

        APROPERTY()
        f32 _radius = 0.005f;
    };

    ASTRUCT()
    struct AILU_API ToneMappingSettings
    {
        GENERATED_BODY()

        APROPERTY()
        EToneMappingMode _mode = EToneMappingMode::kAces;

        APROPERTY()
        f32 _exposure = 1.0f;

        APROPERTY()
        f32 _gamma = 1.0f;
    };

    // Scene-linear Rec.709 grading after exposure, before the display transform. All defaults are identity.
    ASTRUCT()
    struct AILU_API ColorGradingSettings
    {
        GENERATED_BODY()

        APROPERTY()
        bool _enabled = false;

        // Relative artistic controls, not Kelvin: positive temperature warms, positive tint adds magenta.
        APROPERTY(Range(-100.0f, 100.0f))
        f32 _temperature = 0.0f;

        APROPERTY(Range(-100.0f, 100.0f))
        f32 _tint = 0.0f;

        // Linear RGB multipliers; no sRGB decoding is applied to these coefficients.
        APROPERTY(Range(0.0f, 4.0f))
        Vector3f _color_filter = Vector3f::kOne;

        APROPERTY(Range(0.0f, 2.0f))
        f32 _saturation = 1.0f;

        APROPERTY(Range(0.0f, 2.0f))
        f32 _contrast = 1.0f;

        // RGB shadow offsets in units of middle gray (0.18), fading out towards highlights.
        APROPERTY(Range(-1.0f, 1.0f))
        Vector3f _lift = Vector3f::kZero;

        // RGB midtone brightness multipliers with a smooth EV-domain mask; independent of ToneMappingSettings::_gamma.
        APROPERTY(Range(0.2f, 3.0f))
        Vector3f _gamma = Vector3f::kOne;

        APROPERTY(Range(0.0f, 4.0f))
        Vector3f _gain = Vector3f::kOne;
    };

    AENUM()
    enum class EExposureMeteringMode : u8
    {
        kAverage,
        kCenterWeighted
    };

    ASTRUCT()
    struct AILU_API AutoExposureSettings
    {
        GENERATED_BODY()

        // LightUnits converts photometric light inputs to an RGB radiometric approximation using 683 lm/W.
        // This is the inverse mapping for controlled white-light scenes; artists can calibrate other scene content.
        APROPERTY()
        f32 _scene_luminance_to_cd_m2 = 683.0f;

        APROPERTY()
        f32 _low_percentile = 5.0f;

        APROPERTY()
        f32 _high_percentile = 95.0f;

        APROPERTY()
        f32 _adaptation_speed = 3.0f;

        APROPERTY()
        f32 _adaptation_speed_brighten = -1.0f;

        APROPERTY()
        f32 _adaptation_speed_darken = -1.0f;

        APROPERTY()
        f32 _minimum_ev = -12.0f;

        APROPERTY()
        f32 _maximum_ev = 16.0f;

        APROPERTY()
        EExposureMeteringMode _metering_mode = EExposureMeteringMode::kAverage;
    };

    ASTRUCT()
    struct AILU_API DepthOfFieldSettings
    {
        GENERATED_BODY()

        APROPERTY()
        bool _enabled = false;

        APROPERTY()
        f32 _maximum_coc_diameter_px = 12.0f;

        APROPERTY()
        i32 _aperture_blade_count = 6;
    };

    AENUM()
    enum class ELensFlareElementType : u8
    {
        kGhost,
        kHalo
    };

    AENUM()
    enum class ELensFlareGhostProfileType : u8
    {
        kGaussianAperture = 0,
        kSoftRim = 1,
        kMultiLobe = 2
    };

    ASTRUCT()
    struct AILU_API LensFlareElementSettings
    {
        GENERATED_BODY()

        APROPERTY()
        ELensFlareElementType _type = ELensFlareElementType::kGhost;

        APROPERTY()
        f32 _position_factor = 1.0f;

        APROPERTY()
        f32 _radius = 0.05f;

        APROPERTY()
        f32 _ring_radius = 0.5f;

        APROPERTY()
        f32 _edge_width = 0.02f;

        APROPERTY()
        f32 _intensity = 1.0f;

        APROPERTY()
        f32 _chromatic_aberration = 0.0f;

        APROPERTY()
        Vector4f _color = Vector4f::kOne;

        APROPERTY()
        f32 _gaussian_weight = 1.0f;

        APROPERTY()
        ELensFlareGhostProfileType _ghost_profile_type = ELensFlareGhostProfileType::kGaussianAperture;

        APROPERTY()
        f32 _ellipticity = 0.0f;

        APROPERTY()
        f32 _cat_eye_strength = 0.0f;

        APROPERTY()
        f32 _rim_weight = 0.0f;

        APROPERTY()
        f32 _secondary_lobe_weight = 0.0f;
    };

    ASTRUCT()
    struct AILU_API LensFlareSettings
    {
        GENERATED_BODY()

        APROPERTY()
        bool _enabled = false;

        APROPERTY()
        f32 _intensity = 1.0f;

        APROPERTY()
        i32 _aperture_blade_count = 6;

        APROPERTY()
        f32 _aperture_rotation_degrees = 0.0f;

        APROPERTY()
        Vector<LensFlareElementSettings> _elements;
    };

    AILU_API f32 ResolveSceneLuminanceToCdM2(const AutoExposureSettings &settings);

    ASTRUCT()
    struct AILU_API PostprocessSettings
    {
        GENERATED_BODY()

        APROPERTY()
        BloomSettings _bloom;

        APROPERTY()
        ToneMappingSettings _tone_mapping;

        APROPERTY()
        AutoExposureSettings _auto_exposure;

        APROPERTY()
        DepthOfFieldSettings _depth_of_field;

        APROPERTY()
        LensFlareSettings _lens_flare;

        APROPERTY()
        ColorGradingSettings _color_grading;
    };

    AILU_API PostprocessSettings ResolvePostprocessSettings(const SceneManagement::Scene &scene);
}
}

#endif // __POSTPROCESS_SETTINGS_H__
