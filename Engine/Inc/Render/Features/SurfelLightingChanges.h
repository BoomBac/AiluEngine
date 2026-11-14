#pragma once

#include "Render/RenderingData.h"
#include <map>
#include <span>

namespace Ailu::Render
{
    enum ESurfelLightingChange : u32
    {
        kSurfelChangeMaterial = 1u,
        kSurfelChangeLocalLight = 2u,
        kSurfelChangeGeometry = 4u,
        kSurfelChangeEnvironment = 8u,
        kSurfelChangeGlobalLight = 16u,
        kSurfelChangeOverflow = 32u,
        kSurfelChangeCompatibility = 64u,
        kSurfelChangeScene = 128u,
        kSurfelChangeEnable = 256u,
        kSurfelChangeResources = 512u
    };

    struct SurfelLightingSurface
    {
        u64 _entity = 0u;
        u64 _part = 0u;
        u64 _geometry = 0u;
        u64 _material = 0u;
        Matrix4x4f _transform{};
        AABB _bounds{};
    };

    struct AILU_API SurfelLightingDomain
    {
        u32 _reasons = 0u;
        bool _global = false;
        Vector<AABB> _bounds;
        void Add(const AABB &bounds, f32 distance);
        void Merge(const SurfelLightingDomain &other);
    };

    // Consumes extraction snapshots, not Scene/ECS. Only surfaces within one GI ray of a changed
    // radiating surface/light range can depend on it; visibility changes require a global fallback.
    class AILU_API SurfelLightingChanges
    {
    public:
        SurfelLightingDomain Update(std::span<const SurfelLightingSurface> surfaces, std::span<const UnifiedLightData> lights,
                                    u64 environment, f32 ray_distance);
        void Reset();
    private:
        std::map<std::pair<u64, u64>, SurfelLightingSurface> _surfaces;
        Vector<UnifiedLightData> _lights;
        u64 _environment = 0u;
        bool _initialized = false;
    };
}
