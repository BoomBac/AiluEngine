#include "Render/Features/SurfelLightingChanges.h"
#include <cmath>
#include <cstring>

namespace Ailu::Render
{
    void SurfelLightingDomain::Add(const AABB &bounds, f32 distance)
    {
        if (_global) return;
        for (u32 i = 0u; i < 3u; ++i)
        {
            if (!std::isfinite(bounds._min[i]) || !std::isfinite(bounds._max[i]) || bounds._min[i] > bounds._max[i] ||
                !std::isfinite(distance) || _bounds.size() >= 16u)
            {
                _global = true;
                _reasons |= kSurfelChangeOverflow;
                _bounds.clear();
                return;
            }
        }
        _bounds.emplace_back(bounds._min - Vector3f(distance), bounds._max + Vector3f(distance));
    }

    void SurfelLightingDomain::Merge(const SurfelLightingDomain &other)
    {
        _reasons |= other._reasons;
        _global |= other._global;
        for (const auto &bounds : other._bounds) Add(bounds, 0.0f);
        if (_global) _bounds.clear();
    }

    void SurfelLightingChanges::Reset()
    {
        _surfaces.clear();
        _lights.clear();
        _initialized = false;
    }

    SurfelLightingDomain SurfelLightingChanges::Update(std::span<const SurfelLightingSurface> surfaces,
                                                       std::span<const UnifiedLightData> lights, u64 environment, f32 ray_distance)
    {
        SurfelLightingDomain result;
        std::map<std::pair<u64, u64>, SurfelLightingSurface> next;
        for (auto surface : surfaces)
        {
            const auto key = std::make_pair(surface._entity, surface._part);
            auto previous = _surfaces.find(key);
            if (previous == _surfaces.end())
                result._reasons |= kSurfelChangeGeometry;
            else
            {
                bool moved = false;
                for (u32 row = 0u; row < 4u; ++row) for (u32 col = 0u; col < 4u; ++col)
                    moved |= !std::isfinite(surface._transform[row][col]) ||
                             std::abs(surface._transform[row][col] - previous->second._transform[row][col]) > 0.0001f;
                if (!moved) surface._transform = previous->second._transform;
                if (moved || surface._geometry != previous->second._geometry) result._reasons |= kSurfelChangeGeometry;
                if (surface._material != previous->second._material)
                {
                    result._reasons |= kSurfelChangeMaterial;
                    result.Add(previous->second._bounds, ray_distance);
                    result.Add(surface._bounds, ray_distance);
                }
                _surfaces.erase(previous);
            }
            next.emplace(key, surface);
        }
        if (!_surfaces.empty()) result._reasons |= kSurfelChangeGeometry;
        _surfaces = std::move(next);
        const auto add_light = [&](const UnifiedLightData &light)
        {
            if (light._type == AL_UNIFIED_LIGHT_TYPE_DIRECTIONAL || light._type == AL_UNIFIED_LIGHT_TYPE_TRIANGLE_AREA ||
                !std::isfinite(light._range) || light._range <= 0.0f)
            {
                result._reasons |= kSurfelChangeGlobalLight;
                result._global = true;
                return;
            }
            result._reasons |= kSurfelChangeLocalLight;
            result.Add(AABB(light._position, light._position), light._range + ray_distance);
        };
        Vector<UnifiedLightData> next_lights(lights.begin(), lights.end());
        for (size_t i = 0u; i < std::min(next_lights.size(), _lights.size()); ++i)
        {
            const auto stable_pose = [](Vector3f &value, const Vector3f &previous)
            {
                if (std::abs(value.x - previous.x) <= 0.0001f && std::abs(value.y - previous.y) <= 0.0001f &&
                    std::abs(value.z - previous.z) <= 0.0001f) value = previous;
            };
            stable_pose(next_lights[i]._position, _lights[i]._position);
            stable_pose(next_lights[i]._direction, _lights[i]._direction);
            stable_pose(next_lights[i]._shape_u, _lights[i]._shape_u);
            stable_pose(next_lights[i]._shape_v, _lights[i]._shape_v);
        }
        for (size_t i = 0u; i < std::max(next_lights.size(), _lights.size()); ++i)
        {
            if (i < next_lights.size() && i < _lights.size() && std::memcmp(&next_lights[i], &_lights[i], sizeof(UnifiedLightData)) == 0) continue;
            if (i < _lights.size()) add_light(_lights[i]);
            if (i < next_lights.size()) add_light(next_lights[i]);
        }
        _lights = std::move(next_lights);
        if (_environment != environment) result._reasons |= kSurfelChangeEnvironment;
        _environment = environment;
        result._global |= (result._reasons & (kSurfelChangeGeometry | kSurfelChangeEnvironment)) != 0u;
        if (!_initialized) result = {};
        _initialized = true;
        if (result._global) result._bounds.clear();
        return result;
    }
}
