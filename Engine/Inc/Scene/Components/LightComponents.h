#pragma once

// Components access only their own fields: no Registry/World, other components, hierarchy traversal or cross-component side effects.
// Helpers maintain local data consistency or convenience access; they do not trigger rendering, physics, scripts or subsystem behavior.
#include "Scene/ComponentTypes.h"
#include "Assets/AssetRef.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Core/ReflectionMacros.h"

#include "generated/LightComponents.gen.h"

namespace Ailu
{
    namespace Render
    {
        class Texture2D;
    }
    namespace ECS
    {
        using Math::Color;
        using Math::Vector3f;
        using Math::Vector4f;

        AENUM()
        enum class ELightIntensityUnit
        {
            kCandela,
            kLumen,
            kLux,
            kWatt,
            kWattPerSquareMeter,
            kUnitlessLegacy
        };

        AENUM()
        enum class EAreaLightShape
        {
            kRectangle,
            kDisc
        };

        struct LightData
        {
            Vector4f _light_pos = Vector4f::kZero;
            Vector4f _light_dir = Vector4f::kZero;
            Color _light_color = Color(1.0f, 1.0f, 1.0f, 1.0f);
            bool _use_color_temperature = false;
            f32 _color_temperature_kelvin = 6500.0f;
            f32 _intensity = 1.0f;
            ELightIntensityUnit _intensity_unit = ELightIntensityUnit::kCandela;
            f32 _range = 10.0f;
            f32 _source_radius = 0.05f;
            f32 _angular_radius = 0.265f;
            f32 _spot_inner_angle = 30.0f;
            f32 _spot_outer_angle = 45.0f;
            f32 _area_width = 1.0f;
            f32 _area_height = 1.0f;
            f32 _area_disc_radius = 0.5f;
            EAreaLightShape _area_shape = EAreaLightShape::kRectangle;
            bool _is_two_side = false;
            Vector3f _area_points[4] = {};
            Guid _ies_profile_guid = Guid::EmptyGuid();
            AssetRef<Render::Texture2D> _ies_profile;
            bool _ies_absolute = true;
            f32 _ies_multiplier = 1.f;
            Vector3f _ies_c0_ws = Vector3f(1.f, 0.f, 0.f);
            Vector3f _ies_c90_ws = Vector3f(0.f, 0.f, 1.f);
        };

        struct ShadowData
        {
            bool _is_cast_shadow = false;
            float _constant_bias = 0.0f;
            float _slope_bias = 0.0f;
            float _padding = 0.0f;
        };

        AENUM()
        enum class ELightType
        {
            kDirectional,
            kPoint,
            kSpot,
            kArea
        };

        struct AILU_API LightComponent
        {
            DECLARE_COMPONENT(LightComponent, "Ailu.ECS.LightComponent")
            inline const static Vector3f kDefaultDirectionalLightDir = Vector3f(0.0f, -1.0f, 0.0f);
            LightData _light;
            ShadowData _shadow;
            ELightType _type = ELightType::kPoint;
        };
    }// namespace ECS
}// namespace Ailu
