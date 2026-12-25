#pragma once

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Vector.hpp"
#include "Scene/Components/EnvironmentComponents.h"
#include <array>

namespace Ailu::Render
{
    class Texture;
    class Texture2D;
    class Texture3D;
    class GPUBuffer;
    class Material;

    // Owner-built immutable-by-frame render snapshot. Only actual environment
    // consumers need its layout; SceneRenderData borrows a const pointer.
    struct EnvironmentRuntimeData
    {
        ECS::EnvironmentCloudSettings _clouds;
        Ref<Texture2D> _aerosol_weather_map;
        Math::Vector4f _aerosol_weather_world = Math::Vector4f::kZero;
        u64 _aerosol_weather_revision = 0u;
        Math::Vector4f _cloud_coverage_world = Math::Vector4f::kZero;
        Ref<Texture2D> _cloud_coverage;
        Ref<Texture2D> _cloud_coverage_paint;
        Ref<Texture3D> _cloud_structure;
        u32 _cloud_structure_mask = 0u;
        u32 _cloud_structure_slices = 1u;
        Ref<Texture3D> _hero_cloud_density;
        std::array<Math::Vector4f, 3> _hero_cloud_world_to_uvw{};
        f32 _hero_cloud_strength = 0.0f;
        Texture *_source = nullptr;
        Ref<Texture> _sky_cubemap;
        Ref<Texture> _background_latlong;
        Ref<Texture> _diffuse_irradiance;
        Ref<GPUBuffer> _diffuse_sh;
        Ref<Texture> _specular_prefilter;
        Ref<Texture> _transmittance_lut;
        Ref<Texture> _mult_scatter_lut;
        Ref<Texture> _sky_view_lut;
        Material *_debug_material = nullptr;
        f32 _intensity = 1.0f;
        f32 _rotation = 0.0f;
        bool _render_sky = true;
        bool _enable_ibl = true;
        bool _is_texture_source = false;
        u64 _source_revision = 0u;
        Math::Color _sky_color = Math::Color(0.18f, 0.32f, 0.58f, 1.0f);
        Math::Color _ground_color = Math::Color(0.08f, 0.06f, 0.04f, 1.0f);
    };
}
