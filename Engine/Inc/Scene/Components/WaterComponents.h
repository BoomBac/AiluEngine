#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Color.h"

#include "generated/WaterComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        ASTRUCT()
        struct AILU_API WaterSurfaceComponent
        {
            GENERATED_BODY()
            DECLARE_COMPONENT(WaterSurfaceComponent, "Ailu.ECS.WaterSurfaceComponent")

            APROPERTY()
            bool _visible = true;

            APROPERTY()
            Vector2f _size = {20.0f, 20.0f};

            APROPERTY(Range(4, 256))
            u32 _grid_resolution = 64u;

            APROPERTY()
            Color _shallow_color = Color(0.10f, 0.42f, 0.46f, 1.0f);

            APROPERTY()
            Color _deep_color = Color(0.015f, 0.08f, 0.14f, 1.0f);

            APROPERTY()
            Vector3f _absorption = {0.42f, 0.14f, 0.08f};

            APROPERTY(Range(0.0f, 0.25f))
            f32 _refraction_strength = 0.035f;

            APROPERTY(Range(0.02f, 1.0f))
            f32 _roughness = 0.06f;

            APROPERTY(Range(0.0f, 1.0f))
            f32 _wave_amplitude = 0.06f;

            APROPERTY(Range(0.05f, 5.0f))
            f32 _wave_frequency = 0.85f;

            APROPERTY(Range(0.0f, 5.0f))
            f32 _wave_speed = 1.0f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _normal_strength = 0.55f;

            APROPERTY(Range(0.05f, 4.0f))
            f32 _normal_scale = 0.45f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _wind_influence = 1.0f;

            APROPERTY(Range(0.0f, 5.0f))
            f32 _foam_depth = 0.45f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _foam_intensity = 0.65f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _edge_fade_depth = 0.12f;

            APROPERTY(Range(0.0f, 0.85f))
            f32 _wave_steepness = 0.32f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _sss_intensity = 0.45f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _caustics_intensity = 0.65f;

            APROPERTY(Range(0.1f, 4.0f))
            f32 _caustics_scale = 1.1f;

            APROPERTY(Range(0.0f, 1.0f))
            f32 _ssr_intensity = 0.85f;

            APROPERTY(Range(1.0f, 80.0f))
            f32 _ssr_max_distance = 28.0f;

            APROPERTY(Range(0.0f, 2.0f))
            f32 _underwater_fog_density = 0.35f;
        };
    }// namespace ECS
}// namespace Ailu
