#pragma once

#include "Render/LightTransport/CpuTraceScene.h"

#include <span>

namespace Ailu::Render::LightTransport
{
    enum class CpuTransportHitType : UInt
    {
        kMiss,
        kSurface,
        kAnalyticLight,
        kEmitterSurface
    };

    struct CpuTransportPathHit
    {
        CpuTransportHitType _type = CpuTransportHitType::kMiss;
        CpuTraceHit _trace_hit;
        CpuTraceSurface _surface;
        UInt _light_index = 0xffffffffu;
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        float _t = 0.0f;
    };

    struct CpuTransportLightSample
    {
        UInt _light_index = 0xffffffffu;
        Vec3 _wi = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _position = Vec3(0.0f, 0.0f, 0.0f);
        Vec3 _normal = Vec3(0.0f, 0.0f, 0.0f);
        float _pdf = 0.0f;
        float _selection_pmf = 0.0f;
        float _conditional_pdf = 0.0f;
        float _distance = 0.0f;
        bool _is_delta = false;
        bool _valid = false;
    };

    struct CpuTransportEnvironmentSample
    {
        Vec3 _direction = Vec3(0.0f, 0.0f, 1.0f);
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        float _pdf = 0.0f;
        bool _valid = false;
    };

    struct CpuTransportEmitter
    {
        UInt _scene_light_index = 0xffffffffu;
        UInt _source_triangle_index = 0xffffffffu;
        UInt _material_index = kNoCpuTraceMaterial;
        Vec3 _radiance = Vec3(0.0f, 0.0f, 0.0f);
        float _area = 0.0f;
        bool _is_triangle = false;
        bool _is_double_sided = false;
    };

    // Borrows a completed immutable scene for the duration of synchronous adapter calls.
    // Environment radiance is explicit per request and is never read from Scene or GPU state.
    struct CpuTransportSceneAccess
    {
        const CpuTraceScene *_scene = nullptr;
        Vector<CpuTransportEmitter> _emitters;
        Vector<UInt> _triangle_emitter_indices;
        Vec3 _constant_environment = Vec3(0.0f, 0.0f, 0.0f);
        bool _environment_enabled = false;
        u64 _snapshot_revision = 0u;

        std::span<const CpuTransportEmitter> Emitters() const { return _emitters; }
    };

    AILU_API bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const Vec3 &constant_environment,
                                               bool environment_enabled, CpuTransportSceneAccess &access, String &error);
    AILU_API CpuTransportPathHit TraceClosest(const CpuTransportSceneAccess &access, const CpuTraceRay &ray);
    AILU_API bool IsOccluded(const CpuTransportSceneAccess &access, const Vec3 &origin, const Vec3 &direction,
                             float max_t, UInt mask = 0xffffffffu);
    AILU_API CpuTransportLightSample SampleLight(const CpuTransportSceneAccess &access, const Vec3 &position,
                                                 float selection_u, const Vec2 &shape_u);
    // Includes the light-selection PMF and conditional solid-angle density. Delta emitters return their selection PMF.
    AILU_API float PdfLightForHit(const CpuTransportSceneAccess &access, const Vec3 &position,
                                  const CpuTransportPathHit &hit);
    AILU_API CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, const Vec2 &u);
    AILU_API Vec3 EvaluateEnvironment(const CpuTransportSceneAccess &access, const Vec3 &direction);
    AILU_API float PdfEnvironment(const CpuTransportSceneAccess &access, const Vec3 &direction);
}
