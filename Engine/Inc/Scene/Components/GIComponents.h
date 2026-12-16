#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Core/ReflectionMacros.h"

namespace Ailu
{
    namespace Render
    {
        class RenderTexture;
        class CubeMapGenPass;
        class Material;
    }
}

#include "generated/GIComponents.gen.h"

namespace Ailu
{
    namespace ECS
    {
        using Math::Vector3f;
        using Math::Vector3Int;
        using Math::Vector3UInt;

        struct AILU_API CLightProbe
        {
            DECLARE_COMPONENT(CLightProbe, "Ailu.ECS.CLightProbe")
            f32 _size = 10.0f;
            bool _is_update_every_tick = false;
            bool _is_dirty = true;
            i32 _src_type = 0;
            f32 _mipmap = 0.0f;
            Ref<Render::RenderTexture> _cubemap;
            Ref<Render::CubeMapGenPass> _pass;
            Render::Material *_debug_material;
            CLightProbe();
        };

        ASTRUCT()
        struct AILU_API CLightProbeGroup
        {
            GENERATED_BODY()

            DECLARE_COMPONENT(CLightProbeGroup, "Ailu.ECS.CLightProbeGroup")

            APROPERTY()
            Vector3Int _probe_count = Vector3Int(8, 4, 8);
            APROPERTY()
            Vector3f _size = Vector3f(10.0f, 5.0f, 10.0f);
            APROPERTY()
            Guid _baked_data = Guid::EmptyGuid();
            APROPERTY()
            bool _draw_probes = true;

            bool _bake_requested = false;
            bool _capture_bake_requested = false;
            bool _preview_cubemap = false;
        };

        AENUM()
        enum class EDDGIProbeDebugMode
        {
            kRadiance,
            kDistance,
            kHitType,
            kRayDirection,
            kIrradiance,
            kDistanceMean,
            kDistanceVariance,
            kFinalWeight
        };

        ASTRUCT()
        struct AILU_API DDGIVolumeComponent
        {
            GENERATED_BODY()

            DECLARE_COMPONENT(DDGIVolumeComponent, "Ailu.ECS.DDGIVolumeComponent")

            APROPERTY()
            Vector3UInt _probe_count = Vector3UInt(8u, 4u, 8u);
            APROPERTY()
            Vector3f _probe_spacing = Vector3f(2.0f, 2.0f, 2.0f);
            APROPERTY()
            bool _draw_probes = true;
            APROPERTY()
            f32 _max_ray_distance = 50.0f;
            APROPERTY()
            bool _draw_probe_rays = false;
            APROPERTY()
            bool _use_probe_relocation = false;
            APROPERTY(Range(0.0f, 1.0f))
            f32 _relocation_backface_threshold = 0.25f;
            APROPERTY(Range(0.0f, 1.0f))
            f32 _random_ray_backface_threshold = 0.10f;
            APROPERTY(Range(0.0f, 0.5f))
            f32 _relocation_min_frontface_distance_ratio = 0.1f;
            APROPERTY()
            bool _draw_relocation_debug = false;
            APROPERTY()
            bool _freeze_ray_rotation = false;
            APROPERTY()
            f32 _debug_probe_radius = 0.12f;
            APROPERTY()
            f32 _debug_ray_length = 4.0f;
            APROPERTY()
            EDDGIProbeDebugMode _debug_mode = EDDGIProbeDebugMode::kHitType;
        };

        ASTRUCT()
        struct AILU_API SurfelGIComponent
        {
            GENERATED_BODY()

            DECLARE_COMPONENT(SurfelGIComponent, "Ailu.ECS.SurfelGIComponent")

            APROPERTY()
            bool _enabled = true;
            APROPERTY()
            bool _debug_draw_surfels = true;
            APROPERTY()
            bool _debug_show_irradiance = false;
            APROPERTY()
            bool _debug_opaque_disks = false;
            APROPERTY()
            f32 _debug_irradiance_exposure = 1.0f;
            APROPERTY()
            u32 _debug_lighting_mode = 0u;
            APROPERTY()
            bool _debug_coverage = false;
            APROPERTY()
            f32 _base_cell_size = 0.125f;
            APROPERTY()
            u32 _cascade_count = 5u;
            APROPERTY()
            u32 _grid_resolution = 64u;
            APROPERTY()
            f32 _target_pixel_radius = 8.0f;
            APROPERTY(Range(0.0f, 1.0f))
            f32 _spawn_coverage_threshold = 0.2f;
            APROPERTY(Range(0.5f, 3.0f))
            f32 _spawn_spacing_scale = 1.25f;
            APROPERTY(Range(1, 4096))
            u32 _max_spawn_per_frame = 512u;
            APROPERTY()
            bool _lighting_enabled = true;
            APROPERTY()
            bool _two_bounce = false;
            APROPERTY(Range(1, 8))
            u32 _rays_per_surfel = 4u;
            APROPERTY(Range(1, 4096))
            u32 _max_lighting_updates_per_frame = 256u;
            APROPERTY(Range(0.0f, 0.99f))
            f32 _lighting_hysteresis = 0.9f; // Legacy scene field; unused by progressive accumulation.
            APROPERTY()
            f32 _lighting_max_ray_distance = 50.0f;
            APROPERTY(Range(0.0f, 1.0f))
            f32 _spawn_normal_threshold = 0.75f;
            APROPERTY(Range(0.0f, 1.0f))
            f32 _blue_noise_strength = 0.15f;
            APROPERTY()
            u32 _max_surfel_count = 262144u;
            APROPERTY()
            i32 _debug_cascade = -1;

            bool _debug_draw_tile_grid = false;
            bool _manual_spawn = false;
            mutable bool _spawn_once_requested = false;
        };

        struct CVXGI
        {
            DECLARE_COMPONENT(CVXGI, "Ailu.ECS.CVXGI")
            Vector3Int _grid_num = Vector3Int(64, 64, 64);
            f32 _distance = 20.0f;
            //runtime prop
            Vector3f _grid_size = Vector3f{32.f, 32.f, 32.f};
            Vector3f _center = Vector3f::kZero;
            Vector3f _size = Vector3f::kOne;
            bool _is_draw_grid = false;
            bool _is_draw_voxel = false;
            u16 _mipmap = 0u;
            //texture space
            f32 _max_distance = 0.6f;
            f32 _min_distance = 0.12f;
            f32 _diffuse_cone_angle = 60.0f;
        };
    }// namespace ECS
}// namespace Ailu

namespace Ailu::DebugDrawer
{
    void AILU_API DebugWireframe(const ECS::CVXGI &c, const Math::Matrix4x4f &mat, Math::Color color = Math::Colors::kGreen);
}
