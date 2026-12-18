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
            f32 _intensity = 1.0f;

            APROPERTY()
            f32 _rotation = 0.0f;

            APROPERTY()
            bool _render_sky = true;

            APROPERTY()
            bool _enable_ibl = true;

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
