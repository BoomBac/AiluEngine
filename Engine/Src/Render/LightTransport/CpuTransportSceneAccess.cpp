#include "Render/LightTransport/CpuTransportSceneAccess.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr float kLightEpsilon = 1e-6f;
        constexpr float kPi = 3.14159265358979323846f;

        float Dot(const Vec3 &left, const Vec3 &right)
        {
            return left.x * right.x + left.y * right.y + left.z * right.z;
        }

        Vec3 Cross(const Vec3 &left, const Vec3 &right)
        {
            return Vec3(left.y * right.z - left.z * right.y, left.z * right.x - left.x * right.z,
                        left.x * right.y - left.y * right.x);
        }

        float LengthSquared(const Vec3 &value)
        {
            return Dot(value, value);
        }

        float Length(const Vec3 &value)
        {
            return std::sqrt(std::max(LengthSquared(value), 0.0f));
        }

        bool IsFinite(const Vec3 &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        Vec3 Normalize(const Vec3 &value)
        {
            const float length_squared = LengthSquared(value);
            if (!std::isfinite(length_squared) || length_squared <= 1e-20f)
                return Vec3(0.0f, 0.0f, 0.0f);
            return value / std::sqrt(length_squared);
        }

        Vec3 TrianglePosition(const CpuTraceScene &scene, UInt source_index, float u, float v)
        {
            const auto &triangle = scene.Triangles()[source_index];
            return triangle._positions[0] * (1.0f - u - v) + triangle._positions[1] * u + triangle._positions[2] * v;
        }

        Vec3 EmitterNormal(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter)
        {
            if (emitter._is_triangle)
            {
                const auto &triangle = access._scene->Triangles()[emitter._source_triangle_index];
                return Normalize(Cross(triangle._positions[1] - triangle._positions[0],
                                       triangle._positions[2] - triangle._positions[0]));
            }
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            return Normalize(-Cross(light._shape_u, light._shape_v));
        }

        Vec3 EmitterPosition(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter, float u, float v)
        {
            if (emitter._is_triangle)
                return TrianglePosition(*access._scene, emitter._source_triangle_index, u, v);
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            return light._position + light._shape_u * (u - 0.5f) + light._shape_v * (v - 0.5f);
        }

        bool IsEmitterFacing(const CpuTransportEmitter &emitter, const Vec3 &normal, const Vec3 &toward_receiver)
        {
            return emitter._is_double_sided ? std::abs(Dot(normal, toward_receiver)) > kLightEpsilon
                                            : Dot(normal, toward_receiver) > kLightEpsilon;
        }

        Vec3 EvaluateEmitterRadiance(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter,
                                     const Vec3 &position)
        {
            if (emitter._is_triangle)
                return emitter._radiance;
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            return emitter._radiance * LightRangeAttenuation(Length(light._position - position), light._range);
        }

        bool IntersectEmitter(const CpuTransportSceneAccess &access, UInt emitter_index, const CpuTraceRay &ray,
                              float &hit_t, Vec3 &hit_position, Vec3 &hit_normal)
        {
            const auto &emitter = access._emitters[emitter_index];
            hit_normal = EmitterNormal(access, emitter);
            if (LengthSquared(hit_normal) <= 1e-20f)
                return false;
            const Vec3 emitter_origin = EmitterPosition(access, emitter, 0.0f, 0.0f);
            const float denominator = Dot(ray._direction, hit_normal);
            if (std::abs(denominator) <= kLightEpsilon || (!emitter._is_double_sided && denominator >= -kLightEpsilon))
                return false;
            const float candidate_t = Dot(emitter_origin - ray._origin, hit_normal) / denominator;
            if (!std::isfinite(candidate_t) || candidate_t < ray._t_min || candidate_t >= ray._t_max)
                return false;
            hit_position = ray._origin + ray._direction * candidate_t;
            const Vec3 relative = hit_position - emitter_origin;
            float u = 0.0f;
            float v = 0.0f;
            if (emitter._is_triangle)
            {
                const auto &triangle = access._scene->Triangles()[emitter._source_triangle_index];
                const Vec3 edge_u = triangle._positions[1] - triangle._positions[0];
                const Vec3 edge_v = triangle._positions[2] - triangle._positions[0];
                const float uu = Dot(edge_u, edge_u);
                const float uv = Dot(edge_u, edge_v);
                const float vv = Dot(edge_v, edge_v);
                const float ru = Dot(relative, edge_u);
                const float rv = Dot(relative, edge_v);
                const float determinant = uu * vv - uv * uv;
                if (determinant <= 1e-20f)
                    return false;
                u = (ru * vv - rv * uv) / determinant;
                v = (rv * uu - ru * uv) / determinant;
                if (u < 0.0f || v < 0.0f || u + v > 1.0f)
                    return false;
            }
            else
            {
                const auto &light = access._scene->Lights()[emitter._scene_light_index];
                const float uu = Dot(light._shape_u, light._shape_u);
                const float uv = Dot(light._shape_u, light._shape_v);
                const float vv = Dot(light._shape_v, light._shape_v);
                const float ru = Dot(relative, light._shape_u);
                const float rv = Dot(relative, light._shape_v);
                const float determinant = uu * vv - uv * uv;
                if (determinant <= 1e-20f)
                    return false;
                u = (ru * vv - rv * uv) / determinant;
                v = (rv * uu - ru * uv) / determinant;
                if (u < -1e-6f || u > 1.0f + 1e-6f || v < -1e-6f || v > 1.0f + 1e-6f)
                    return false;
            }
            hit_t = candidate_t;
            return true;
        }

        float EmitterConditionalPdf(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter,
                                   const Vec3 &position, const Vec3 &light_position, const Vec3 &light_normal)
        {
            const Vec3 to_light = light_position - position;
            const float distance_squared = LengthSquared(to_light);
            if (!std::isfinite(distance_squared) || distance_squared <= 1e-12f)
                return 0.0f;
            const Vec3 direction = to_light / std::sqrt(distance_squared);
            float cosine = Dot(light_normal, -direction);
            if (emitter._is_double_sided)
                cosine = std::abs(cosine);
            if (cosine <= kLightEpsilon || emitter._area <= 0.0f)
                return 0.0f;
            return PdfAreaToSolidAngle(1.0f / emitter._area, distance_squared, cosine);
        }
    }

    bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const Vec3 &constant_environment,
                                      bool environment_enabled, CpuTransportSceneAccess &access, String &error)
    {
        auto fail = [&error](const char *message)
        {
            error = message;
            return false;
        };
        if (!scene.IsBuilt())
            return fail("CPU transport access requires a built trace scene");
        if (!IsFinite(constant_environment) || constant_environment.x < 0.0f || constant_environment.y < 0.0f ||
            constant_environment.z < 0.0f)
            return fail("Constant environment must be finite and nonnegative");

        CpuTransportSceneAccess candidate;
        candidate._scene = &scene;
        candidate._constant_environment = constant_environment;
        candidate._environment_enabled = environment_enabled;
        candidate._snapshot_revision = scene.SnapshotRevision();
        candidate._triangle_emitter_indices.resize(scene.Triangles().size(), 0xffffffffu);
        Vector<u8> explicit_triangle_emitters(scene.Triangles().size(), 0u);
        const auto lights = scene.Lights();
        for (UInt light_index = 0u; light_index < lights.size(); ++light_index)
        {
            const auto &light = lights[light_index];
            if (light._radiance.x < 0.0f || light._radiance.y < 0.0f || light._radiance.z < 0.0f)
                return fail("CPU transport profile rejects negative light radiance");
            if (light._mask != 0xffffffffu)
                return fail("CPU transport profile requires full light masks because sampled-light masks are not receiver-filtered");
            CpuTransportEmitter emitter;
            emitter._scene_light_index = light_index;
            emitter._radiance = light._radiance;
            emitter._is_double_sided = light._is_double_sided;
            switch (light._type)
            {
                case CpuTraceLightType::kDirectional:
                    if (light._radius_or_sun_angle != 0.0f)
                        return fail("CPU transport profile only supports delta directional lights (angular radius must be zero)");
                    if (!std::isfinite(LengthSquared(light._direction)) || LengthSquared(light._direction) <= 1e-20f)
                        return fail("CPU transport profile rejects directional lights with a missing direction");
                    emitter._area = 0.0f;
                    break;
                case CpuTraceLightType::kPoint:
                case CpuTraceLightType::kSpot:
                    if (light._radius_or_sun_angle != 0.0f)
                        return fail("CPU transport profile only supports delta point/spot lights (source radius must be zero)");
                    if (light._type == CpuTraceLightType::kSpot &&
                        (!std::isfinite(LengthSquared(light._direction)) || LengthSquared(light._direction) <= 1e-20f))
                        return fail("CPU transport profile rejects spot lights with a missing direction");
                    emitter._area = 0.0f;
                    break;
                case CpuTraceLightType::kRectangle:
                    emitter._area = Length(Cross(light._shape_u, light._shape_v));
                    if (!std::isfinite(emitter._area) || emitter._area <= 1e-12f)
                        return fail("CPU transport profile rejects degenerate rectangle lights");
                    break;
                case CpuTraceLightType::kTriangle:
                    emitter._source_triangle_index = light._id;
                    if (emitter._source_triangle_index >= scene.Triangles().size() ||
                        explicit_triangle_emitters[emitter._source_triangle_index] != 0u)
                        return fail("Triangle light ID must uniquely identify a CPU trace source-triangle index");
                    explicit_triangle_emitters[emitter._source_triangle_index] = 1u;
                    emitter._is_triangle = true;
                    emitter._area = 0.5f * Length(Cross(
                        scene.Triangles()[emitter._source_triangle_index]._positions[1] -
                            scene.Triangles()[emitter._source_triangle_index]._positions[0],
                        scene.Triangles()[emitter._source_triangle_index]._positions[2] -
                            scene.Triangles()[emitter._source_triangle_index]._positions[0]));
                    if (!std::isfinite(emitter._area) || emitter._area <= 1e-12f)
                        return fail("CPU transport profile rejects degenerate triangle emitters");
                    candidate._triangle_emitter_indices[emitter._source_triangle_index] =
                        static_cast<UInt>(candidate._emitters.size());
                    break;
                default:
                    return fail("CPU transport profile encountered an unsupported light type");
            }
            candidate._emitters.push_back(emitter);
        }

        const auto triangles = scene.Triangles();
        const auto materials = scene.Materials();
        for (UInt triangle_index = 0u; triangle_index < triangles.size(); ++triangle_index)
        {
            const auto &triangle = triangles[triangle_index];
            if (triangle._material_index == kNoCpuTraceMaterial || triangle._material_index >= materials.size())
                return fail("CPU transport profile requires every triangle to reference an owned material");
            if (explicit_triangle_emitters[triangle_index] != 0u)
                continue;
            const Vec3 emission = materials[triangle._material_index]._emission;
            if (emission.x < 0.0f || emission.y < 0.0f || emission.z < 0.0f)
                return fail("CPU transport profile rejects negative emissive radiance");
            if (!(emission.x > 0.0f || emission.y > 0.0f || emission.z > 0.0f))
                continue;

            CpuTransportEmitter emitter;
            emitter._source_triangle_index = triangle_index;
            emitter._material_index = triangle._material_index;
            emitter._radiance = emission;
            emitter._is_triangle = true;
            emitter._is_double_sided = true;
            const Vec3 edge_u = triangle._positions[1] - triangle._positions[0];
            const Vec3 edge_v = triangle._positions[2] - triangle._positions[0];
            emitter._area = 0.5f * Length(Cross(edge_u, edge_v));
            if (!std::isfinite(emitter._area) || emitter._area <= 1e-12f)
                return fail("CPU transport profile rejects degenerate emissive triangles");
            candidate._triangle_emitter_indices[triangle_index] = static_cast<UInt>(candidate._emitters.size());
            candidate._emitters.push_back(emitter);
        }

        error.clear();
        access = std::move(candidate);
        return true;
    }

    CpuTransportPathHit TraceClosest(const CpuTransportSceneAccess &access, const CpuTraceRay &ray)
    {
        CpuTransportPathHit result;
        result._t = ray._t_max;
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision)
            return result;

        CpuTraceHit geometry_hit;
        if (access._scene->TraceClosest(ray, geometry_hit) && access._scene->LoadSurface(ray, geometry_hit, result._surface))
        {
            result._type = CpuTransportHitType::kSurface;
            result._trace_hit = geometry_hit;
            result._t = geometry_hit._t;
            if (geometry_hit._source_triangle_index < access._triangle_emitter_indices.size())
            {
                const UInt emitter_index = access._triangle_emitter_indices[geometry_hit._source_triangle_index];
                if (emitter_index != 0xffffffffu)
                {
                    const auto &emitter = access._emitters[emitter_index];
                    if (emitter._is_double_sided || geometry_hit._front_face)
                    {
                        result._type = CpuTransportHitType::kEmitterSurface;
                        result._light_index = emitter_index;
                        result._radiance = emitter._radiance;
                    }
                }
            }
        }

        for (UInt emitter_index = 0u; emitter_index < access._emitters.size(); ++emitter_index)
        {
            const auto &emitter = access._emitters[emitter_index];
            if (emitter._is_triangle)
                continue;
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            if (light._type != CpuTraceLightType::kRectangle || (light._mask & ray._mask) == 0u)
                continue;
            float hit_t = 0.0f;
            Vec3 hit_position(0.0f, 0.0f, 0.0f);
            Vec3 hit_normal(0.0f, 0.0f, 0.0f);
            if (!IntersectEmitter(access, emitter_index, ray, hit_t, hit_position, hit_normal) || hit_t >= result._t)
                continue;
            result._type = CpuTransportHitType::kAnalyticLight;
            result._trace_hit = CpuTraceHit{};
            result._surface._world_position = hit_position;
            result._surface._geometric_normal = hit_normal;
            result._surface._shading_normal = hit_normal;
            result._surface._front_face = Dot(ray._direction, hit_normal) < 0.0f;
            result._light_index = emitter_index;
            result._radiance = EvaluateEmitterRadiance(access, emitter, ray._origin);
            result._t = hit_t;
        }
        return result;
    }

    bool IsOccluded(const CpuTransportSceneAccess &access, const Vec3 &origin, const Vec3 &direction,
                    float max_t, UInt mask)
    {
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            !IsFinite(origin) || !IsFinite(direction) || !std::isfinite(max_t) || max_t <= kLightEpsilon ||
            std::abs(LengthSquared(direction) - 1.0f) > 1e-3f || mask == 0u)
            return true;

        CpuTraceRay ray;
        ray._origin = origin;
        ray._direction = direction;
        ray._t_min = kLightEpsilon;
        ray._t_max = max_t;
        ray._mask = mask;
        const auto hit = TraceClosest(access, ray);
        return hit._type != CpuTransportHitType::kMiss;
    }

    CpuTransportLightSample SampleLight(const CpuTransportSceneAccess &access, const Vec3 &position,
                                        float selection_u, const Vec2 &shape_u)
    {
        CpuTransportLightSample result;
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            access._emitters.empty() || !IsFinite(position) || !std::isfinite(selection_u) ||
            !std::isfinite(shape_u.x) || !std::isfinite(shape_u.y))
            return result;

        const float safe_selection = std::clamp(selection_u, 0.0f, std::nextafter(1.0f, 0.0f));
        const UInt emitter_index = std::min(static_cast<UInt>(safe_selection * static_cast<float>(access._emitters.size())),
                                            static_cast<UInt>(access._emitters.size() - 1u));
        const auto &emitter = access._emitters[emitter_index];
        result._light_index = emitter_index;
        result._selection_pmf = 1.0f / static_cast<float>(access._emitters.size());
        result._radiance = emitter._radiance;

        if (emitter._is_triangle || access._scene->Lights()[emitter._scene_light_index]._type == CpuTraceLightType::kRectangle)
        {
            float u = std::clamp(shape_u.x, 0.0f, 1.0f);
            float v = std::clamp(shape_u.y, 0.0f, 1.0f);
            if (emitter._is_triangle)
            {
                const float root_u = std::sqrt(u);
                u = root_u * (1.0f - v);
                v = root_u * v;
            }
            result._position = EmitterPosition(access, emitter, u, v);
            result._normal = EmitterNormal(access, emitter);
            const Vec3 to_light = result._position - position;
            const float distance_squared = LengthSquared(to_light);
            if (!std::isfinite(distance_squared) || distance_squared <= 1e-12f)
                return CpuTransportLightSample{};
            result._distance = std::sqrt(distance_squared);
            result._wi = to_light / result._distance;
            if (!IsEmitterFacing(emitter, result._normal, -result._wi))
                return CpuTransportLightSample{};
            result._conditional_pdf = EmitterConditionalPdf(access, emitter, position, result._position, result._normal);
            result._pdf = result._selection_pmf * result._conditional_pdf;
            result._is_delta = false;
            result._valid = result._pdf > 0.0f && IsFinite(result._radiance);
            result._radiance = EvaluateEmitterRadiance(access, emitter, position);
            return result;
        }

        const auto &light = access._scene->Lights()[emitter._scene_light_index];
        result._is_delta = true;
        result._conditional_pdf = 1.0f;
        result._pdf = result._selection_pmf;
        if (light._type == CpuTraceLightType::kDirectional)
        {
            result._wi = Normalize(light._direction);
            result._distance = std::numeric_limits<float>::infinity();
            result._position = result._wi * 1e20f;
        }
        else
        {
            const Vec3 to_light = light._position - position;
            const float distance_squared = LengthSquared(to_light);
            if (!std::isfinite(distance_squared) || distance_squared <= 1e-12f)
                return CpuTransportLightSample{};
            result._distance = std::sqrt(distance_squared);
            result._wi = to_light / result._distance;
            result._position = light._position;
            float attenuation = PointLightDistanceAttenuation(light._position, light._range, position, 0.0f);
            if (light._type == CpuTraceLightType::kSpot)
                attenuation *= SpotLightAngleAttenuation(light._position, light._direction, light._spot_angle_scale,
                                                         light._spot_angle_offset, position);
            result._radiance *= attenuation;
        }
        result._valid = IsFinite(result._wi) && IsFinite(result._radiance) && LengthSquared(result._wi) > 0.0f;
        return result;
    }

    float PdfLightForHit(const CpuTransportSceneAccess &access, const Vec3 &position, const CpuTransportPathHit &hit)
    {
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            hit._light_index >= access._emitters.size() || hit._type == CpuTransportHitType::kMiss)
            return 0.0f;
        const auto &emitter = access._emitters[hit._light_index];
        const float selection_pmf = 1.0f / static_cast<float>(access._emitters.size());
        if (!emitter._is_triangle && access._scene->Lights()[emitter._scene_light_index]._type != CpuTraceLightType::kRectangle)
            return selection_pmf;
        const float conditional_pdf = EmitterConditionalPdf(access, emitter, position, hit._surface._world_position,
                                                            EmitterNormal(access, emitter));
        return selection_pmf * conditional_pdf;
    }

    CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, const Vec2 &u)
    {
        CpuTransportEnvironmentSample result;
        if (!access._environment_enabled || access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            !std::isfinite(u.x) || !std::isfinite(u.y))
            return result;
        const float z = 1.0f - 2.0f * std::clamp(u.x, 0.0f, 1.0f);
        const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float phi = 2.0f * kPi * std::clamp(u.y, 0.0f, 1.0f);
        result._direction = Vec3(radius * std::cos(phi), radius * std::sin(phi), z);
        result._radiance = access._constant_environment;
        result._pdf = 1.0f / (4.0f * kPi);
        result._valid = true;
        return result;
    }

    Vec3 EvaluateEnvironment(const CpuTransportSceneAccess &access, const Vec3 &direction)
    {
        return access._environment_enabled && access._scene != nullptr &&
                       access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) &&
                       LengthSquared(direction) > 1e-20f
            ? access._constant_environment : Vec3(0.0f, 0.0f, 0.0f);
    }

    float PdfEnvironment(const CpuTransportSceneAccess &access, const Vec3 &direction)
    {
        return access._environment_enabled && access._scene != nullptr &&
                       access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) &&
                       std::abs(LengthSquared(direction) - 1.0f) <= 1e-3f
            ? 1.0f / (4.0f * kPi) : 0.0f;
    }
}
