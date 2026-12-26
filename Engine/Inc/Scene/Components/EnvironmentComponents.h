#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Vector.hpp"
#include "Render/PostprocessSettings.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Scene/WindField.h"

#include "generated/EnvironmentComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        using Math::Color;
        using Math::Vector2f;
        using Math::Vector3f;

        AENUM()
        enum class EEnvironmentSource
        {
            kProceduralSky,
            kTexture
        };

        ASTRUCT()
        struct AILU_API ProceduralSkySettings
        {
            GENERATED_BODY()

            APROPERTY()
            Color _sky_color = Color(0.18f, 0.32f, 0.58f, 1.0f);

            APROPERTY()
            Color _ground_color = Color(0.08f, 0.06f, 0.04f, 1.0f);
        };

        ASTRUCT()
        struct AILU_API CloudRegionSettings
        {
            GENERATED_BODY()

            APROPERTY()
            Vector2f _center_xz = Vector2f::kZero;
            APROPERTY()
            Vector2f _half_extent_xz = Vector2f(3500.0f, 3500.0f);
            APROPERTY()
            f32 _base = 1600.0f;
            APROPERTY()
            f32 _thickness = 1800.0f;
            APROPERTY()
            f32 _coverage = 0.65f;
            APROPERTY()
            f32 _type = 0.5f;
            APROPERTY()
            f32 _density = 0.025f;
        };

        ASTRUCT()
        struct AILU_API EnvironmentCloudSettings
        {
            GENERATED_BODY()

            static constexpr u32 kMaxRegions = 4u;
            // Zero leaves cloud rendering to the legacy/debug configuration.
            APROPERTY()
            u32 _region_count = 0u;
            APROPERTY()
            CloudRegionSettings _region1;
            APROPERTY()
            CloudRegionSettings _region2;
            APROPERTY()
            CloudRegionSettings _region3;
            APROPERTY()
            CloudRegionSettings _region4;
            APROPERTY()
            f32 _cloud_underside_fill = 0.35f;
            APROPERTY()
            bool _unified_cloud_sun_scattering = false;

            // For one authored region: redistribute the existing solar samples at low sun.
            APROPERTY()
            bool _low_sun_cloud_self_shadow = false;

            // Authored clouds default to the lower view-march budget. Opt into the legacy high budget.
            APROPERTY()
            bool _cloud_high_quality = false;
            // Half width/height for cloud view integration; independent of fog and shadows.
            APROPERTY()
            bool _cloud_half_resolution = false;
            // Zero inherits the serialized legacy bool. Explicit divisors 1..4 select native cloud RT dimensions.
            APROPERTY()
            u32 _cloud_resolution_divisor = 0u;
            // Sample one native 2x2 parity per frame and reconstruct the other three using original phase history.
            APROPERTY()
            bool _cloud_tile_reprojection = false;
            // Experimental cloud-only TAA motion; only compatible single authored regions with zero wind.
            APROPERTY()
            bool _cloud_aware_taa = false;
            // Optional progressive higher-order solar transport; built-in closure remains default.
            APROPERTY()
            bool _cloud_high_order_transport = false;

            // Opt-in camera froxel range for cloud-shadowed airlight. Zero inherits the renderer.
            APROPERTY(Range(0.0f,10000.0f))
            f32 _cloud_airlight_distance = 0.0f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _cloud_airlight_density = 0.035f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _cloud_airlight_height_falloff = 0.0015f;
            APROPERTY(Range(-0.95f,0.95f))
            f32 _cloud_airlight_anisotropy = 0.55f;

            // Off preserves the original renderer-distance Froxel and M4 local-only medium.
            APROPERTY()
            bool _height_fog_hybrid = false;
            APROPERTY()
            bool _height_fog_spherical = false;
            APROPERTY(Range(1.0f,10000.0f))
            f32 _height_fog_near_distance = 200.0f;
            APROPERTY(Range(16,256))
            u32 _height_fog_near_z_slices = 64u;
            APROPERTY(Range(0.0f,2000000.0f))
            f32 _height_fog_far_distance = 0.0f;
            APROPERTY(Range(-1.0f,10.0f))
            f32 _height_fog_primary_density = -1.0f;
            APROPERTY(Range(-100000.0f,100000.0f))
            f32 _height_fog_primary_base = 0.0f;
            APROPERTY(Range(-1.0f,1.0f))
            f32 _height_fog_primary_falloff = -1.0f;
            APROPERTY(Range(0.0f,10.0f))
            f32 _height_fog_second_density = 0.0f;
            APROPERTY(Range(-100000.0f,100000.0f))
            f32 _height_fog_second_base = 0.0f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _height_fog_second_falloff = 0.0015f;
            // Low frequency analytic source, not a long-range shadow map.
            APROPERTY(Range(0.0f,10.0f))
            f32 _height_fog_far_ambient = 0.05f;
            APROPERTY(Range(0.0f,10.0f))
            f32 _height_fog_far_sun = 0.0f;

            // Integrate cloud radiance/transmittance into diffuse environmental SH only.
            APROPERTY()
            bool _cloud_aware_diffuse_sh = false;

            // Physical distant atmosphere quality and cloud shadow controls. Medium parameters are shared.
            APROPERTY()
            bool _m4_airlight = false;
            APROPERTY()
            bool _m4_air_shadow = true;
            APROPERTY()
            bool _m4_surface_shadow = true;
            APROPERTY(Range(0.0f,12.0f))
            f32 _m4_mie_scattering_scale = 1.0f;
            APROPERTY(Range(0.01f,0.99f))
            f32 _m4_mie_ssa = 0.9f;

            // Shared procedural atmospheric medium; legacy field names above are retained for serialization.
            APROPERTY(Range(0.0f,4.0f))
            f32 _atmosphere_rayleigh_scale = 1.0f;
            APROPERTY(Range(0.1f,20.0f))
            f32 _atmosphere_rayleigh_height_km = 8.0f;
            APROPERTY(Range(0.05f,10.0f))
            f32 _atmosphere_mie_height_km = 1.2f;
            APROPERTY(Range(-0.95f,0.95f))
            f32 _atmosphere_mie_g = 0.8f;
            APROPERTY(Range(0.0f,4.0f))
            f32 _atmosphere_ozone_scale = 1.0f;
            APROPERTY(Range(0.0f,80.0f))
            f32 _atmosphere_ozone_center_km = 25.0f;
            APROPERTY(Range(0.1f,50.0f))
            f32 _atmosphere_ozone_half_width_km = 15.0f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _atmosphere_ground_albedo = 0.4f;

            // One spherical atmosphere. Surface anchor is the north/local +Y datum in world metres.
            // Planet centre = anchor - (0, radius, 0), preserving the legacy ground origin.
            APROPERTY(Range(10.0f,100000.0f))
            f32 _planet_radius_km = 6360.0f;
            APROPERTY(Range(0.1f,2000.0f))
            f32 _planet_atmosphere_height_km = 60.0f;
            APROPERTY()
            f32 _planet_anchor_x_m = 0.0f;
            APROPERTY()
            f32 _planet_anchor_y_m = 0.0f;
            APROPERTY()
            f32 _planet_anchor_z_m = 0.0f;
            // Optional analytic Lambertian boundary behind authored terrain. Does not create mesh/collision.
            APROPERTY()
            bool _planet_ground_boundary = false;

            // Independent weather aerosol field; not cloud coverage or actual relative humidity.
            // Linear readable RGBA8 data, R=peak extinction, G=center height, B=half thickness.
            APROPERTY()
            bool _aerosol_weather_enabled = false;
            APROPERTY()
            f32 _aerosol_world_min_x = -13000.0f;
            APROPERTY()
            f32 _aerosol_world_min_z = -1500.0f;
            APROPERTY(Range(1.0f,200000.0f))
            f32 _aerosol_world_size_x = 35000.0f;
            APROPERTY(Range(1.0f,200000.0f))
            f32 _aerosol_world_size_z = 33500.0f;
            APROPERTY(Range(0.0f,0.002f))
            f32 _aerosol_extinction_max = 0.0002f;
            APROPERTY()
            f32 _aerosol_height_offset = 0.0f;
            APROPERTY(Range(1.0f,10000.0f))
            f32 _aerosol_center_height_range = 1024.0f;
            APROPERTY(Range(1.0f,10000.0f))
            f32 _aerosol_half_width_range = 1600.0f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _aerosol_scattering_albedo = 0.95f;

            // Remap the coverage texture after area averaging, before painted overrides.
            APROPERTY()
            u32 _coverage_remap_mode = 0u; // Off, Linear, Smoothstep
            APROPERTY(Range(0.0f,1.0f))
            f32 _coverage_remap_min = 0.0f;
            APROPERTY(Range(0.0f,1.0f))
            f32 _coverage_remap_max = 1.0f;

            // Opt-in coverage motion: advect the active base map with the authored wind and
            // feather into synthetic weather near its edges. Painted overrides stay fixed.
            APROPERTY()
            bool _cloud_coverage_wind_advection = false;

            u32 CloudResolutionDivisor() const noexcept
            {
                return _cloud_resolution_divisor >= 1u && _cloud_resolution_divisor <= 4u
                    ? _cloud_resolution_divisor : (_cloud_half_resolution ? 2u : 1u);
            }

            CloudRegionSettings &Region(u32 index)
            {
                CloudRegionSettings *regions[] = {&_region1, &_region2, &_region3, &_region4};
                return *regions[index];
            }
            const CloudRegionSettings &Region(u32 index) const
            {
                const CloudRegionSettings *regions[] = {&_region1, &_region2, &_region3, &_region4};
                return *regions[index];
            }
        };

        ASTRUCT()
        struct AILU_API EnvironmentComponent
        {
            GENERATED_BODY()

            DECLARE_COMPONENT(EnvironmentComponent, "Ailu.ECS.EnvironmentComponent")

            APROPERTY()
            EEnvironmentSource _source = EEnvironmentSource::kProceduralSky;

            APROPERTY()
            Guid _texture = Guid::EmptyGuid();

            // Optional camera-only latlong; empty preserves the existing lighting-sky presentation.
            APROPERTY()
            Guid _background_texture = Guid::EmptyGuid();

            APROPERTY()
            ProceduralSkySettings _procedural_sky;

            APROPERTY()
            Guid _default_weather_preset = Guid::EmptyGuid();

            APROPERTY()
            f32 _intensity = 1.0f;

            APROPERTY()
            f32 _rotation = 0.0f;

            APROPERTY()
            bool _render_sky = true;

            APROPERTY()
            bool _enable_ibl = true;

            APROPERTY()
            EnvironmentCloudSettings _clouds;
            APROPERTY()
            Guid _aerosol_weather_texture = Guid::EmptyGuid();

            // 1: blank coverage to paint; 2: linear texture R with optional paint.
            APROPERTY()
            u32 _cloud_coverage_mode = 1u;
            APROPERTY()
            Guid _cloud_coverage_texture = Guid::EmptyGuid();
            // Optional readable, linear 512x512 atlas: R/G contain the low/high bytes of each R16F voxel.
            // 8x8 Z slices of 64x64 texels; fitted to the first authored region.
            APROPERTY()
            Guid _cloud_structure_atlas = Guid::EmptyGuid();
            // Editable per-region controls. The baked GPU volume is derived, not scene data.
            APROPERTY()
            String _cloud_structure_curves;
            // Editor-only transient state; never part of a scene/prefab document.
            String _cloud_structure_curve_preview;
            u32 _cloud_structure_selected_region = 0u;
            int _cloud_structure_column = 12;
            APROPERTY()
            Vector2f _cloud_coverage_origin = Vector2f::kZero;
            APROPERTY()
            f32 _cloud_coverage_size = 33333.333f;
            APROPERTY()
            String _cloud_coverage_paint;

            //编辑器选中环境实体时的预览设置，不参与运行时环境配置。
            i32 _src_type = 0;
            f32 _mipmap = 0.0f;
        };

        ASTRUCT()
        struct AILU_API WindGlobalComponent
        {
            GENERATED_BODY()
            DECLARE_COMPONENT(WindGlobalComponent, "Ailu.ECS.WindGlobalComponent")

            APROPERTY()
            bool _enabled = true;
            APROPERTY()
            Vector3f _direction = {1.0f, 0.0f, 0.35f};
            APROPERTY()
            f32 _speed = 2.0f;
            APROPERTY()
            f32 _gust_strength = 0.5f;
            APROPERTY()
            f32 _gust_frequency = 0.6f;
            APROPERTY()
            f32 _gust_spatial_frequency = 0.15f;
            APROPERTY()
            f32 _turbulence = 0.25f;
            APROPERTY()
            f32 _cloud_speed_scale = 1.0f;
        };

        AENUM()
        enum class ELocalFogVolumeShape : u32
        {
            kBox,
            kSphere
        };

        ASTRUCT()
        struct AILU_API LocalFogVolumeComponent
        {
            GENERATED_BODY()
            DECLARE_COMPONENT(LocalFogVolumeComponent, "Ailu.ECS.LocalFogVolumeComponent")

            APROPERTY()
            bool _enabled = true;
            APROPERTY()
            ELocalFogVolumeShape _shape = ELocalFogVolumeShape::kBox;
            // Extinction per world unit; box domain [-0.5,0.5], sphere radius 1.
            APROPERTY(Range(0.0f,10.0f))
            f32 _density = 0.1f;
            APROPERTY()
            Vector3f _scattering_albedo = Vector3f::kOne;
            // Fade distance in normalized local coordinates.
            APROPERTY(Range(0.001f,0.5f))
            f32 _edge_fade = 0.1f;
        };

        ASTRUCT()
        struct AILU_API PostprocessVolumeComponent
        {
            GENERATED_BODY()

            DECLARE_COMPONENT(PostprocessVolumeComponent, "Ailu.ECS.PostprocessVolumeComponent")

            APROPERTY()
            bool _is_global = true;

            APROPERTY()
            i32 _priority = 0;

            APROPERTY()
            f32 _blend_weight = 1.0f;

            APROPERTY()
            f32 _blend_distance = 0.0f;

            APROPERTY()
            Render::PostprocessSettings _settings;
        };
    }// namespace ECS
}// namespace Ailu
