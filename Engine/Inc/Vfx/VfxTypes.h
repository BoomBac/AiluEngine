#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"
#include <optional>

namespace Ailu
{
    enum class EVfxSimulationSpace : u8
    {
        kLocal,
        kWorld,
    };

    enum class EVfxBackend : u8
    {
        kCpu,
        kGpu,
    };

    enum class EVfxShape : u8
    {
        kPoint,
        kSphere,
        kBox,
        kCone,
        kCircle,
    };

    enum class EVfxDistribution : u8
    {
        kVolume,
        kSurface,
    };

    enum class EVfxRendererType : u8
    {
        kBillboard,
        kStretchedBillboard,
        kFlipbook,
        kMesh,
        kTrail,
    };

    enum class EVfxMeshAlignment : u8
    {
        kWorld,
        kVelocity,
    };

    enum class EVfxBlendMode : u8
    {
        kAlpha,
        kAdditive,
        kPremultiplied,
    };

    enum class EVfxSortMode : u8
    {
        kNone,
        kBackToFront,
        kFrontToBack,
    };

    struct VfxScalar
    {
        f32 _min = 1.0f;
        f32 _max = 1.0f;
    };

    struct VfxCurveKey
    {
        f32 _time = 0.0f;
        f32 _value = 1.0f;
    };

    struct VfxColorKey
    {
        f32 _time = 0.0f;
        Vector4f _color = Vector4f(1.0f, 1.0f, 1.0f, 1.0f);
    };

    struct VfxCurve
    {
        Vector<VfxCurveKey> _keys = {{0.0f, 1.0f}, {1.0f, 1.0f}};
    };

    struct VfxGradient
    {
        Vector<VfxColorKey> _keys = {{0.0f, Vector4f(1.0f, 1.0f, 1.0f, 1.0f)}, {1.0f, Vector4f(1.0f, 1.0f, 1.0f, 1.0f)}};
    };

    struct VfxBurstDesc
    {
        f32 _time = 0.0f;
        u32 _count = 1;
    };

    struct VfxEmissionDesc
    {
        f32 _rate = 0.0f;
        Vector<VfxBurstDesc> _bursts;
    };

    struct VfxShapeDesc
    {
        EVfxShape _type = EVfxShape::kPoint;
        EVfxDistribution _distribution = EVfxDistribution::kVolume;
        Vector3f _size = Vector3f(0.0f, 0.0f, 0.0f);
        f32 _radius = 0.0f;
        f32 _angle_degrees = 25.0f;
    };

    struct VfxInitializeDesc
    {
        VfxShapeDesc _shape;
        VfxScalar _lifetime = {1.0f, 1.0f};
        VfxScalar _speed = {1.0f, 1.0f};
        VfxScalar _size_x = {1.0f, 1.0f};
        VfxScalar _size_y = {1.0f, 1.0f};
        VfxScalar _rotation_degrees = {0.0f, 0.0f};
        Vector4f _color = Vector4f(1.0f, 1.0f, 1.0f, 1.0f);
        Vector3f _direction = Vector3f(0.0f, 1.0f, 0.0f);
    };

    struct VfxPlaneCollisionDesc
    {
        f32 _height = 0.0f; // World Y.
        f32 _restitution = 0.0f;
    };

    struct VfxUpdateDesc
    {
        Vector3f _gravity = Vector3f(0.0f, 0.0f, 0.0f);
        Vector3f _acceleration = Vector3f(0.0f, 0.0f, 0.0f);
        f32 _drag = 0.0f;
        f32 _angular_velocity_degrees = 0.0f;
        f32 _wind_strength = 0.0f; // Velocity response rate (s^-1), zero disables.
        std::optional<VfxPlaneCollisionDesc> _collision_plane;
        VfxCurve _size_over_lifetime;
        VfxGradient _color_over_lifetime;
    };

    struct VfxTrailDesc
    {
        f32 _point_lifetime = 1.0f;
        f32 _min_distance = 0.02f;
        f32 _sample_interval = 1.0f / 60.0f;
        u32 _max_points = 128u;
        f32 _width = 0.1f;
        VfxCurve _width_over_length;
        VfxGradient _color_over_age;
        f32 _uv_distance = 1.0f;
        f32 _teleport_distance = 10.0f;
    };

    // Owned output values; this is not a borrowed simulator storage layout.
    struct VfxTrailPoint
    {
        Vector3f _position;
        f64 _time = 0.0;
        f64 _distance = 0.0;
        bool _break_before = false;
    };

    struct VfxRendererDesc
    {
        Guid _id = Guid::Generate();
        EVfxRendererType _type = EVfxRendererType::kBillboard;
        EVfxBlendMode _blend = EVfxBlendMode::kAlpha;
        EVfxSortMode _sort = EVfxSortMode::kBackToFront;
        Guid _material_guid = Guid::EmptyGuid();
        Guid _texture_guid = Guid::EmptyGuid();
        Guid _mesh_guid = Guid::EmptyGuid();
        u32 _mesh_submesh = 0u;
        Vector3f _mesh_scale = Vector3f(1.0f);
        Vector3f _mesh_rotation_degrees = Vector3f(0.0f);
        EVfxMeshAlignment _mesh_alignment = EVfxMeshAlignment::kWorld;
        u32 _flipbook_columns = 1;
        u32 _flipbook_rows = 1;
        f32 _soft_particle_distance = 0.0f;
        bool _apply_medium_fog = false; // GPU premultiplied billboard family only.
        VfxTrailDesc _trail;
    };

    struct VfxEmitterBounds
    {
        Vector3f _bounds_min{};
        Vector3f _bounds_max{};
    };

    struct VfxEmitterDesc
    {
        Guid _id = Guid::Generate();
        String _name = "Emitter";
        bool _enabled = true;
        EVfxBackend _backend = EVfxBackend::kCpu;
        EVfxSimulationSpace _space = EVfxSimulationSpace::kLocal;
        u32 _capacity = 1024;
        f32 _start_delay = 0.0f;
        f32 _duration = 1.0f;
        bool _loop = false;
        VfxEmissionDesc _emission;
        VfxInitializeDesc _initialize;
        VfxUpdateDesc _update;
        Vector<VfxRendererDesc> _renderers = {VfxRendererDesc{}};
        // Local: transform all eight corners. World: offsets relative to emitter origin, not absolute world positions.
        // Absent by default: CPU simulation keeps its existing conservative bounds.
        std::optional<VfxEmitterBounds> _bounds;
    };

    enum class EVfxParameterType : u8
    {
        kFloat,
        kVector,
        kColor,
        kBool,
    };

    struct VfxParameterValue
    {
        EVfxParameterType _type = EVfxParameterType::kFloat;
        Vector4f _value = Vector4f(1.0f);
        bool _bool_value = true;
    };

    enum class EVfxParameterTarget : u8
    {
        kEmissionRateMultiplier,
        kSizeMultiplier,
        kColorMultiplier,
        kBirthVelocity,
        kAcceleration,
        kEmissionEnabled,
        kRendererIntensity,
    };

    struct VfxParameterBinding
    {
        Guid _emitter_id = Guid::EmptyGuid();
        EVfxParameterTarget _target = EVfxParameterTarget::kEmissionRateMultiplier;
    };

    struct VfxParameterDesc
    {
        Guid _id = Guid::Generate();
        String _name = "Parameter";
        EVfxParameterType _type = EVfxParameterType::kFloat;
        VfxParameterValue _default_value;
        f32 _minimum = 0.0f;
        f32 _maximum = 64.0f;
        String _unit;
        String _tooltip;
        Vector<VfxParameterBinding> _bindings;
    };

    enum class EVfxEventTrigger : u8
    {
        kParticleBirth,
        kParticleDeath,
        kEmitterComplete,
        kEffectComplete,
        kGameplay,
    };

    struct VfxEventDesc
    {
        Guid _id = Guid::Generate();
        String _name = "Child event";
        EVfxEventTrigger _trigger = EVfxEventTrigger::kParticleBirth;
        Guid _source_emitter_id = Guid::EmptyGuid();
        Guid _child_asset_guid = Guid::EmptyGuid();
    };

    struct VfxEffectDesc
    {
        u64 _seed = 1;
        Vector<VfxEmitterDesc> _emitters = {VfxEmitterDesc{}};
        Vector<VfxParameterDesc> _parameters;
        Vector<VfxEventDesc> _events;
    };
}// namespace Ailu
