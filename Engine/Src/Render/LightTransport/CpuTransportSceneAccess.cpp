#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "../../../Res/Shaders/hlsl/light_transport/light_sampling.hlsli"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr float kLightEpsilon = 1e-6f;
        constexpr float kPi = 3.14159265358979323846f;

        float Dot(const float3 &left, const float3 &right)
        {
            return left.x * right.x + left.y * right.y + left.z * right.z;
        }

        float3 Cross(const float3 &left, const float3 &right)
        {
            return float3(left.y * right.z - left.z * right.y, left.z * right.x - left.x * right.z,
                        left.x * right.y - left.y * right.x);
        }

        float LengthSquared(const float3 &value)
        {
            return Dot(value, value);
        }

        float Length(const float3 &value)
        {
            return std::sqrt(std::max(LengthSquared(value), 0.0f));
        }

        bool IsFinite(const float3 &value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        float3 Normalize(const float3 &value)
        {
            const float length_squared = LengthSquared(value);
            if (!std::isfinite(length_squared) || length_squared <= 1e-20f)
                return float3(0.0f, 0.0f, 0.0f);
            return value / std::sqrt(length_squared);
        }

        float3 TrianglePosition(const CpuTraceScene &scene, uint source_index, float u, float v)
        {
            const auto &triangle = scene.Triangles()[source_index];
            return triangle._positions[0] * (1.0f - u - v) + triangle._positions[1] * u + triangle._positions[2] * v;
        }

        LtLightTriangle LoadLightTriangle(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter)
        {
            const auto &tri = access._scene->Triangles()[emitter._source_triangle_index];
            return {tri._positions[0], tri._positions[1], tri._positions[2], tri._uvs[0], tri._uvs[1], tri._uvs[2]};
        }

        float3 EvaluateTriangleRadiance(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter, float2 uv)
        {
            if (emitter._material_index == kNoCpuTraceMaterial)
                return emitter._radiance;
            const auto &binding = access._scene->Materials()[emitter._material_index]._emission_texture;
            if (binding._texture_index == kNoCpuTraceTexture)
                return emitter._radiance;
            return emitter._radiance * SampleCpuTexture(access._scene->Textures()[binding._texture_index], binding._sampler,
                                                        ApplyMaterialUV(uv, binding._uv_transform), access._material_mip_bias).xyz;
        }

        float3 EmitterNormal(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter)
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

        float3 EmitterPosition(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter, float u, float v)
        {
            if (emitter._is_triangle)
                return TrianglePosition(*access._scene, emitter._source_triangle_index, u, v);
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            return light._position + light._shape_u * (u - 0.5f) + light._shape_v * (v - 0.5f);
        }

        bool IsEmitterFacing(const CpuTransportEmitter &emitter, const float3 &normal, const float3 &toward_receiver)
        {
            return emitter._is_double_sided ? std::abs(Dot(normal, toward_receiver)) > kLightEpsilon
                                            : Dot(normal, toward_receiver) > kLightEpsilon;
        }

        float3 EvaluateEmitterRadiance(const CpuTransportSceneAccess &access, const CpuTransportEmitter &emitter,
                                     const float3 &position)
        {
            if (emitter._is_triangle)
                return emitter._radiance;
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            return emitter._radiance * LightRangeAttenuation(Length(light._position - position), light._range);
        }

        bool IntersectEmitter(const CpuTransportSceneAccess &access, uint emitter_index, const CpuTraceRay &ray,
                              float &hit_t, float3 &hit_position, float3 &hit_normal)
        {
            const auto &emitter = access._emitters[emitter_index];
            hit_normal = EmitterNormal(access, emitter);
            if (LengthSquared(hit_normal) <= 1e-20f)
                return false;
            const float3 emitter_origin = EmitterPosition(access, emitter, 0.0f, 0.0f);
            const float denominator = Dot(ray._direction, hit_normal);
            if (std::abs(denominator) <= kLightEpsilon || (!emitter._is_double_sided && denominator >= -kLightEpsilon))
                return false;
            const float candidate_t = Dot(emitter_origin - ray._origin, hit_normal) / denominator;
            if (!std::isfinite(candidate_t) || candidate_t < ray._t_min || candidate_t >= ray._t_max)
                return false;
            hit_position = ray._origin + ray._direction * candidate_t;
            const float3 relative = hit_position - emitter_origin;
            float u = 0.0f;
            float v = 0.0f;
            if (emitter._is_triangle)
            {
                const auto &triangle = access._scene->Triangles()[emitter._source_triangle_index];
                const float3 edge_u = triangle._positions[1] - triangle._positions[0];
                const float3 edge_v = triangle._positions[2] - triangle._positions[0];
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
                                   const float3 &position, const float3 &light_position, const float3 &light_normal)
        {
            const float3 to_light = light_position - position;
            const float distance_squared = LengthSquared(to_light);
            if (!std::isfinite(distance_squared) || distance_squared <= 1e-12f)
                return 0.0f;
            const float3 direction = to_light / std::sqrt(distance_squared);
            float cosine = Dot(light_normal, -direction);
            if (emitter._is_double_sided)
                cosine = std::abs(cosine);
            if (cosine <= kLightEpsilon || emitter._area <= 0.0f)
                return 0.0f;
            return PdfAreaToSolidAngle(1.0f / emitter._area, distance_squared, cosine);
        }
    }

    bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const float3 &constant_environment,
                                       bool environment_enabled, CpuTransportSceneAccess &access, String &error, float material_mip_bias)
    {
        CpuTransportSceneOptions options;
        options._material_mip_bias = material_mip_bias;
        return BuildCpuTransportSceneAccess(scene, constant_environment, environment_enabled, access, error, options);
    }

    bool BuildCpuTransportSceneAccess(const CpuTraceScene &scene, const float3 &constant_environment,
                                      bool environment_enabled, CpuTransportSceneAccess &access, String &error,
                                      const CpuTransportSceneOptions &options)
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
        if (!std::isfinite(options._material_mip_bias))
            return fail("CPU material manual mip bias must be finite");
        if (uint(options._light_profile) > uint(CpuTransportLightProfile::kGpuPower))
            return fail("CPU light sampling profile is invalid");
        candidate._light_profile = options._light_profile;
        candidate._material_mip_bias = options._material_mip_bias;
        if (options._environment_snapshot != nullptr)
        {
            if (!ValidateCpuEnvironmentSnapshot(*options._environment_snapshot))
                return fail("CPU environment snapshot is invalid");
            candidate._environment_snapshot = *options._environment_snapshot;
        }
        candidate._scene = &scene;
        candidate._constant_environment = constant_environment;
        candidate._environment_enabled = environment_enabled;
        candidate._snapshot_revision = scene.SnapshotRevision();
        candidate._triangle_emitter_indices.resize(scene.Triangles().size(), 0xffffffffu);
        Vector<u8> explicit_triangle_emitters(scene.Triangles().size(), 0u);
        const auto lights = scene.Lights();
        for (uint light_index = 0u; light_index < lights.size(); ++light_index)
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
            emitter._light._color = light._radiance;
            emitter._light._type = uint(light._type);
            emitter._light._position = light._position;
            emitter._light._direction = light._direction;
            emitter._light._radius_or_sun_angle = light._radius_or_sun_angle;
            emitter._light._range = light._range;
            emitter._light._light_u = light._type == CpuTraceLightType::kSpot ?
                float3(light._spot_angle_scale, light._spot_angle_offset, 0.0f) : light._shape_u;
            emitter._light._light_v = light._shape_v;
            emitter._light._is_double_sided = light._is_double_sided;
            switch (light._type)
            {
                case CpuTraceLightType::kDirectional:
                    if (candidate._light_profile == CpuTransportLightProfile::kReferenceUniform && light._radius_or_sun_angle != 0.0f)
                        return fail("CPU transport profile only supports delta directional lights (angular radius must be zero)");
                    if (!std::isfinite(LengthSquared(light._direction)) || LengthSquared(light._direction) <= 1e-20f)
                        return fail("CPU transport profile rejects directional lights with a missing direction");
                    emitter._area = 0.0f;
                    break;
                case CpuTraceLightType::kPoint:
                case CpuTraceLightType::kSpot:
                    if (candidate._light_profile == CpuTransportLightProfile::kReferenceUniform && light._radius_or_sun_angle != 0.0f)
                        return fail("CPU transport profile only supports delta point/spot lights (source radius must be zero)");
                    if (candidate._light_profile != CpuTransportLightProfile::kReferenceUniform && light._radius_or_sun_angle <= 0.0f)
                        return fail("CPU GPU-light profile requires a positive point/spot source radius");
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
                        static_cast<uint>(candidate._emitters.size());
                    break;
                default:
                    return fail("CPU transport profile encountered an unsupported light type");
            }
            candidate._emitters.push_back(emitter);
            if (light._type == CpuTraceLightType::kDirectional)
                candidate._directional_emitters.push_back(uint(candidate._emitters.size() - 1u));
        }

        const auto triangles = scene.Triangles();
        const auto materials = scene.Materials();
        for (uint triangle_index = 0u; triangle_index < triangles.size(); ++triangle_index)
        {
            const auto &triangle = triangles[triangle_index];
            if (triangle._material_index == kNoCpuTraceMaterial || triangle._material_index >= materials.size())
                return fail("CPU transport profile requires every triangle to reference an owned material");
            if (explicit_triangle_emitters[triangle_index] != 0u)
                continue;
            if (triangle._emitter_membership == CpuTraceEmitterMembership::kExcluded)
                continue;
            const auto &material = materials[triangle._material_index];
            const float3 emission = material._emission;
            if (emission.x < 0.0f || emission.y < 0.0f || emission.z < 0.0f)
                return fail("CPU transport profile rejects negative emissive radiance");
            if (!(emission.x > 0.0f || emission.y > 0.0f || emission.z > 0.0f))
                continue;
            if (material._emission_texture._texture_index != kNoCpuTraceTexture &&
                candidate._light_profile == CpuTransportLightProfile::kReferenceUniform)
                return fail("CPU textured triangle-emitter registration requires the light parity profile (M6 Gate B)");

            CpuTransportEmitter emitter;
            emitter._source_triangle_index = triangle_index;
            emitter._material_index = triangle._material_index;
            emitter._radiance = emission;
            emitter._is_triangle = true;
            emitter._is_double_sided = true;
            emitter._light._type = kLtLightTriangle;
            emitter._light._color = emission;
            emitter._light._is_double_sided = true;
            const float3 edge_u = triangle._positions[1] - triangle._positions[0];
            const float3 edge_v = triangle._positions[2] - triangle._positions[0];
            emitter._area = 0.5f * Length(Cross(edge_u, edge_v));
            if (!std::isfinite(emitter._area) || emitter._area <= 1e-12f)
                return fail("CPU transport profile rejects degenerate emissive triangles");
            candidate._triangle_emitter_indices[triangle_index] = static_cast<uint>(candidate._emitters.size());
            candidate._emitters.push_back(emitter);
        }

        Vector<float> weights;
        weights.reserve(candidate._emitters.size());
        for (const auto &emitter : candidate._emitters)
            weights.push_back(EstimateLightSamplingWeight(emitter._radiance, emitter._light._type == kLtLightRectangle,
                                                          emitter._light._light_u, emitter._light._light_v));
        BuildLightAliasTable<CpuLightSamplingData>(weights, candidate._sampling_table);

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
            result._material = access._scene->EvaluateMaterial(geometry_hit._material_index, result._surface._uv,
                                                               access._material_mip_bias);
            if (geometry_hit._source_triangle_index < access._triangle_emitter_indices.size())
            {
                const uint emitter_index = access._triangle_emitter_indices[geometry_hit._source_triangle_index];
                if (emitter_index != 0xffffffffu)
                {
                    const auto &emitter = access._emitters[emitter_index];
                    if (emitter._is_double_sided || geometry_hit._front_face || access._light_profile != CpuTransportLightProfile::kReferenceUniform)
                    {
                        result._type = CpuTransportHitType::kEmitterSurface;
                        result._light_index = emitter_index;
                        result._radiance = emitter._is_double_sided || geometry_hit._front_face ?
                            EvaluateTriangleRadiance(access, emitter, result._surface._uv) : float3::kZero;
                        if (access._light_profile != CpuTransportLightProfile::kReferenceUniform)
                            result._light_pdf = LtTriangleSurfaceLightPdf(emitter._light, LoadLightTriangle(access, emitter), ray._direction,
                                                                          geometry_hit._t, LightSelectionPmf(access, emitter_index));
                    }
                }
            }
        }

        for (uint emitter_index = 0u; emitter_index < access._emitters.size(); ++emitter_index)
        {
            const auto &emitter = access._emitters[emitter_index];
            if (emitter._is_triangle)
                continue;
            const auto &light = access._scene->Lights()[emitter._scene_light_index];
            if (light._type == CpuTraceLightType::kDirectional || (light._mask & ray._mask) == 0u ||
                (access._light_profile == CpuTransportLightProfile::kReferenceUniform && light._type != CpuTraceLightType::kRectangle))
                continue;
            float hit_t = 0.0f;
            float3 hit_position(0.0f, 0.0f, 0.0f);
            float3 hit_normal(0.0f, 0.0f, 0.0f);
            if (access._light_profile == CpuTransportLightProfile::kReferenceUniform)
            {
                if (!IntersectEmitter(access, emitter_index, ray, hit_t, hit_position, hit_normal) || hit_t >= result._t)
                    continue;
            }
            else
            {
                const bool hit = light._type == CpuTraceLightType::kRectangle ? LtHitRectangleLight(emitter._light, ray._origin, ray._direction, hit_t) :
                    LtHitPointLight(emitter._light, ray._origin, ray._direction, hit_t);
                if (!hit || hit_t < ray._t_min || hit_t >= result._t || LtPdfAnalyticLight(emitter._light, ray._origin, ray._direction) <= 0.0f)
                    continue;
                hit_position = ray._origin + ray._direction * hit_t;
                hit_normal = light._type == CpuTraceLightType::kRectangle ? EmitterNormal(access, emitter) : Normalize(hit_position - light._position);
                const auto radiance = LtEvaluateAnalyticLightRadiance(emitter._light, ray._origin);
                if (!(radiance.x > 0.0f || radiance.y > 0.0f || radiance.z > 0.0f))
                    continue;
            }
            result._type = CpuTransportHitType::kAnalyticLight;
            result._trace_hit = CpuTraceHit{};
            result._surface._world_position = hit_position;
            result._surface._geometric_normal = hit_normal;
            result._surface._shading_normal = hit_normal;
            result._surface._front_face = Dot(ray._direction, hit_normal) < 0.0f;
            result._light_index = emitter_index;
            result._radiance = access._light_profile == CpuTransportLightProfile::kReferenceUniform ? EvaluateEmitterRadiance(access, emitter, ray._origin) :
                LtEvaluateAnalyticLightRadiance(emitter._light, ray._origin);
            result._t = hit_t;
            if (access._light_profile != CpuTransportLightProfile::kReferenceUniform)
                result._light_pdf = LtPdfAnalyticLight(emitter._light, ray._origin, ray._direction) * LightSelectionPmf(access, emitter_index);
        }
        return result;
    }

    bool IsOccluded(const CpuTransportSceneAccess &access, const float3 &origin, const float3 &direction,
                    float max_t, uint mask)
    {
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            !IsFinite(origin) || !IsFinite(direction) || !std::isfinite(max_t) || max_t <= kLightEpsilon ||
            std::abs(LengthSquared(direction) - 1.0f) > 1e-3f || mask == 0u)
            return true;

        CpuTraceRay ray;
        ray._origin = origin;
        ray._direction = direction;
        ray._t_min = access._scene->Profile() == CpuTraceSceneProfile::kStandardSurface ? 0.001f : kLightEpsilon;
        ray._t_max = max_t;
        ray._mask = mask;
        if (access._scene->Profile() == CpuTraceSceneProfile::kStandardSurface)
            return access._scene->TraceAny(ray);
        const auto hit = TraceClosest(access, ray);
        return hit._type != CpuTransportHitType::kMiss;
    }

    CpuTransportLightSample SampleLight(const CpuTransportSceneAccess &access, const float3 &position,
                                        float selection_u, const float2 &shape_u)
    {
        CpuTransportLightSample result;
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            access._emitters.empty() || !IsFinite(position) || !std::isfinite(selection_u) ||
            !std::isfinite(shape_u.x) || !std::isfinite(shape_u.y))
            return result;

        const float safe_selection = std::clamp(selection_u, 0.0f, std::nextafter(1.0f, 0.0f));
        uint emitter_index = std::min(static_cast<uint>(safe_selection * static_cast<float>(access._emitters.size())),
                                            static_cast<uint>(access._emitters.size() - 1u));
        if (access._light_profile == CpuTransportLightProfile::kGpuPower)
        {
            const uint bucket = LtAliasBucketIndex(selection_u, uint(access._emitters.size()));
            const auto &entry = access._sampling_table[bucket];
            emitter_index = LtResolveAliasLightIndex(bucket, LtAliasResidual(selection_u, uint(access._emitters.size())),
                                                     entry._alias_probability, entry._alias_index);
        }
        return SampleLightByIndex(access, emitter_index, position, shape_u);
    }

    float LightSelectionPmf(const CpuTransportSceneAccess &access, uint emitter_index)
    {
        if (emitter_index >= access._emitters.size())
            return 0.0f;
        return access._light_profile == CpuTransportLightProfile::kGpuPower ? access._sampling_table[emitter_index]._pmf :
            1.0f / float(access._emitters.size());
    }

    CpuTransportLightSample SampleLightByIndex(const CpuTransportSceneAccess &access, uint emitter_index,
                                              const float3 &position, const float2 &shape_u, bool independent)
    {
        CpuTransportLightSample result;
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            emitter_index >= access._emitters.size() || !IsFinite(position) || !std::isfinite(shape_u.x) || !std::isfinite(shape_u.y))
            return result;
        const auto &emitter = access._emitters[emitter_index];
        result._light_index = emitter_index;
        result._selection_pmf = independent ? 1.0f : LightSelectionPmf(access, emitter_index);
        result._radiance = emitter._radiance;

        if (access._light_profile != CpuTransportLightProfile::kReferenceUniform)
        {
            LightSample sample{};
            if (emitter._is_triangle)
            {
                sample = LtSampleTriangleLight(emitter._light, LoadLightTriangle(access, emitter), position, shape_u);
                sample._radiance = EvaluateTriangleRadiance(access, emitter, sample._uv);
            }
            else if (emitter._light._type == kLtLightRectangle)
                sample = LtSampleRectangleLight(emitter._light, position, shape_u, true);
            else if (emitter._light._type == kLtLightDirectional)
                sample = LtSampleDirectionalLight(emitter._light, shape_u);
            else if (emitter._light._type == kLtLightSpot)
                sample = LtSampleSpotLight(emitter._light, position, shape_u);
            else
                sample = LtSamplePointLight(emitter._light, position, shape_u);
            result._wi = sample._wi;
            result._radiance = sample._radiance;
            result._position = sample._position;
            result._normal = sample._normal;
            result._conditional_pdf = sample._pdf;
            result._pdf = sample._pdf * result._selection_pmf;
            result._distance = emitter._light._type == kLtLightDirectional ? std::numeric_limits<float>::infinity() : sample._t;
            result._is_delta = false;
            result._valid = result._pdf > 0.0f && std::isfinite(result._pdf) && IsFinite(sample._radiance) && IsFinite(sample._wi);
            return result;
        }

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
            const float3 to_light = result._position - position;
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
            const float3 to_light = light._position - position;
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

    float PdfLightForHit(const CpuTransportSceneAccess &access, const float3 &position, const CpuTransportPathHit &hit)
    {
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            hit._light_index >= access._emitters.size() || hit._type == CpuTransportHitType::kMiss)
            return 0.0f;
        const auto &emitter = access._emitters[hit._light_index];
        if (access._light_profile != CpuTransportLightProfile::kReferenceUniform)
            return hit._light_pdf;
        const float selection_pmf = 1.0f / static_cast<float>(access._emitters.size());
        if (!emitter._is_triangle && access._scene->Lights()[emitter._scene_light_index]._type != CpuTraceLightType::kRectangle)
            return selection_pmf;
        const float conditional_pdf = EmitterConditionalPdf(access, emitter, position, hit._surface._world_position,
                                                            EmitterNormal(access, emitter));
        return selection_pmf * conditional_pdf;
    }

    CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, const float2 &u)
    {
        CpuTransportEnvironmentSample result;
        if (access._environment_snapshot.has_value())
            return result; // CDF sampling requires the three-draw entry point.
        if (!access._environment_enabled || access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision ||
            !std::isfinite(u.x) || !std::isfinite(u.y))
            return result;
        const float z = 1.0f - 2.0f * std::clamp(u.x, 0.0f, 1.0f);
        const float radius = std::sqrt(std::max(0.0f, 1.0f - z * z));
        const float phi = 2.0f * kPi * std::clamp(u.y, 0.0f, 1.0f);
        result._direction = float3(radius * std::cos(phi), radius * std::sin(phi), z);
        result._radiance = access._constant_environment;
        result._pdf = 1.0f / (4.0f * kPi);
        result._valid = true;
        return result;
    }

    CpuTransportEnvironmentSample SampleEnvironment(const CpuTransportSceneAccess &access, RandomState &random_state)
    {
        if (access._scene == nullptr || access._scene->SnapshotRevision() != access._snapshot_revision)
            return {};
        if (access._environment_enabled && access._environment_snapshot.has_value())
        {
            const float selection = SampleUnit(random_state);
            const float u = SampleUnit(random_state);
            const float v = SampleUnit(random_state);
            const auto sample = SampleCpuEnvironment(*access._environment_snapshot, selection, float2(u, v));
            return {sample._direction, sample._radiance, sample._pdf, sample._valid};
        }
        const float u = SampleUnit(random_state);
        const float v = SampleUnit(random_state);
        return SampleEnvironment(access, float2(u, v));
    }

    float3 EvaluateDirectionalMiss(const CpuTransportSceneAccess &access, const float3 &direction, float bsdf_pdf, bool carry_mis)
    {
        float3 radiance = float3::kZero;
        if (access._light_profile == CpuTransportLightProfile::kReferenceUniform)
            return radiance;
        for (uint index : access._directional_emitters)
        {
            const auto &light = access._emitters[index]._light;
            const float light_pdf = LtPdfDirectionalLight(light, direction);
            if (light_pdf > 0.0f)
                radiance += LtDirectionalMissRadiance(light, light_pdf, bsdf_pdf, LightSelectionPmf(access, index), carry_mis);
        }
        return radiance;
    }

    float3 EvaluateEnvironment(const CpuTransportSceneAccess &access, const float3 &direction)
    {
        if (access._environment_enabled && access._environment_snapshot.has_value() && access._scene != nullptr &&
            access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) && LengthSquared(direction) > 1e-20f)
            return EvaluateCpuEnvironment(*access._environment_snapshot, direction);
        return access._environment_enabled && access._scene != nullptr &&
                       access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) &&
                       LengthSquared(direction) > 1e-20f
            ? access._constant_environment : float3(0.0f, 0.0f, 0.0f);
    }

    float PdfEnvironment(const CpuTransportSceneAccess &access, const float3 &direction)
    {
        if (access._environment_enabled && access._environment_snapshot.has_value() && access._scene != nullptr &&
            access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) && LengthSquared(direction) > 1e-20f)
            return PdfCpuEnvironment(*access._environment_snapshot, direction);
        return access._environment_enabled && access._scene != nullptr &&
                       access._scene->SnapshotRevision() == access._snapshot_revision && IsFinite(direction) &&
                       std::abs(LengthSquared(direction) - 1.0f) <= 1e-3f
            ? 1.0f / (4.0f * kPi) : 0.0f;
    }
}
