#pragma once

#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"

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

    struct VfxUpdateDesc
    {
        Vector3f _gravity = Vector3f(0.0f, 0.0f, 0.0f);
        Vector3f _acceleration = Vector3f(0.0f, 0.0f, 0.0f);
        f32 _drag = 0.0f;
        f32 _angular_velocity_degrees = 0.0f;
        VfxCurve _size_over_lifetime;
        VfxGradient _color_over_lifetime;
    };

    struct VfxRendererDesc
    {
        Guid _id = Guid::Generate();
        EVfxRendererType _type = EVfxRendererType::kBillboard;
        EVfxBlendMode _blend = EVfxBlendMode::kAlpha;
        EVfxSortMode _sort = EVfxSortMode::kBackToFront;
        Guid _material_guid = Guid::EmptyGuid();
        Guid _texture_guid = Guid::EmptyGuid();
        u32 _flipbook_columns = 1;
        u32 _flipbook_rows = 1;
        f32 _soft_particle_distance = 0.0f;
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
    };

    struct VfxEffectDesc
    {
        u64 _seed = 1;
        Vector<VfxEmitterDesc> _emitters = {VfxEmitterDesc{}};
    };
}// namespace Ailu
