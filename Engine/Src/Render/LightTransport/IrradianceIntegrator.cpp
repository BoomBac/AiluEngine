#include "Render/LightTransport/IrradianceIntegrator.h"

#include "../../../Res/Shaders/hlsl/light_transport/irradiance_types.hlsli"

#include <cmath>
#include <limits>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        bool IsFinite(float3 value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        IrradiancePathHit AdaptHit(const CpuTransportPathHit &hit)
        {
            IrradiancePathHit result{};
            result._kind = static_cast<uint>(hit._type);
            result._surface._position = hit._surface._world_position;
            result._surface._geometric_normal = hit._surface._geometric_normal;
            result._surface._shading_normal = hit._surface._shading_normal;
            result._surface._material_index = hit._surface._material_index;
            result._surface._primitive_index = hit._surface._primitive_index;
            result._surface._submesh_index = hit._surface._submesh_index;
            result._surface._triangle_index = hit._surface._triangle_index;
            result._surface._source_triangle_index = hit._trace_hit._source_triangle_index;
            result._surface._barycentrics = hit._trace_hit._barycentrics;
            result._surface._uv = hit._surface._uv;
            result._surface._front_face = hit._surface._front_face;
            result._light_index = hit._light_index;
            result._distance = hit._t;
            result._light_pdf = hit._light_pdf;
            result._radiance = hit._radiance;
            result._primitive_index = hit._trace_hit._primitive_index;
            result._submesh_index = hit._trace_hit._submesh_index;
            result._triangle_index = hit._trace_hit._triangle_index;
            result._source_triangle_index = hit._trace_hit._source_triangle_index;
            result._barycentrics = hit._trace_hit._barycentrics;
            result._front_face = hit._trace_hit._front_face;
            return result;
        }

        IrradiancePathHit TraceIrradianceClosest(const CpuTransportSceneAccess &access, float3 origin, float3 direction,
                                                 float maximum_distance)
        {
            CpuTraceRay ray;
            ray._origin = origin;
            ray._direction = direction;
            ray._t_min = 1e-5f;
            ray._t_max = maximum_distance;
            return AdaptHit(TraceClosest(access, ray));
        }

        bool TraceIrradianceAny(const CpuTransportSceneAccess &access, float3 origin, float3 direction, float maximum_distance)
        {
            return IsOccluded(access, origin, direction, maximum_distance);
        }

        IrradianceSurface LoadIrradianceSurface(const CpuTransportSceneAccess &, const IrradiancePathHit &hit)
        {
            return hit._surface;
        }

        IrradianceMaterial LoadIrradianceMaterial(const CpuTransportSceneAccess &access, const IrradianceSurface &surface)
        {
            const uint material_index = surface._material_index;
            IrradianceMaterial result{};
            result._supported = false;
            if (access._scene == nullptr || material_index >= access._scene->Materials().size())
                return result;
            const Material material = access._scene->EvaluateMaterial(material_index, surface._uv, access._material_mip_bias);
            result._albedo = material._albedo;
            result._emission = material._emission;
            result._roughness = material._roughness;
            result._metallic = material._metallic;
            result._supported = !material._is_glass;
            return result;
        }

        IrradianceLightSample SampleIrradianceLight(const CpuTransportSceneAccess &access, float3 position, float3,
                                                   float selection_u, float2 shape_u)
        {
            const CpuTransportLightSample sample = SampleLight(access, position, selection_u, shape_u);
            IrradianceLightSample result{};
            result._light_index = sample._light_index;
            result._direction = sample._wi;
            result._radiance = sample._radiance;
            result._pdf = sample._pdf;
            result._selection_pmf = sample._selection_pmf;
            result._conditional_pdf = sample._conditional_pdf;
            result._distance = sample._distance;
            result._is_delta = sample._is_delta;
            result._valid = sample._valid;
            result._position = sample._position;
            if (access._light_profile != CpuTransportLightProfile::kReferenceUniform)
            {
                result._shadow_fraction = 0.98f;
                if (sample._light_index < access._emitters.size() && access._emitters[sample._light_index]._light._type == 0u)
                    result._additional_nee_pdf = sample._conditional_pdf;
            }
            return result;
        }

        float PdfIrradianceLightHit(const CpuTransportSceneAccess &access, float3 position, const IrradiancePathHit &hit)
        {
            CpuTransportPathHit adapted{};
            adapted._type = static_cast<CpuTransportHitType>(hit._kind);
            adapted._light_index = hit._light_index;
            adapted._t = hit._distance;
            adapted._light_pdf = hit._light_pdf;
            adapted._radiance = hit._radiance;
            adapted._surface._world_position = hit._surface._position;
            adapted._surface._geometric_normal = hit._surface._geometric_normal;
            adapted._surface._shading_normal = hit._surface._shading_normal;
            adapted._surface._material_index = hit._surface._material_index;
            return PdfLightForHit(access, position, adapted);
        }

        IrradianceEnvironmentSample SampleIrradianceEnvironment(const CpuTransportSceneAccess &access, float2 u)
        {
            const CpuTransportEnvironmentSample sample = SampleEnvironment(access, u);
            IrradianceEnvironmentSample result{};
            result._direction = sample._direction;
            result._radiance = sample._radiance;
            result._pdf = sample._pdf;
            result._valid = sample._valid;
            return result;
        }

        IrradianceEnvironmentSample SampleIrradianceEnvironment(const CpuTransportSceneAccess &access, RandomState &random_state)
        {
            const auto sample = SampleEnvironment(access, random_state);
            return {sample._direction, sample._radiance, sample._pdf, sample._valid};
        }

        float3 EvaluateIrradianceDirectionalDirect(const CpuTransportSceneAccess &access, const IrradianceSurface &surface,
                                                const IrradianceMaterial &material, float3 normal, float3 outgoing, uint profile,
                                                float maximum_distance, float ray_offset, RandomState &random_state);

        float3 EvaluateIrradianceEnvironment(const CpuTransportSceneAccess &access, float3 direction)
        {
            return EvaluateEnvironment(access, direction);
        }

        float PdfIrradianceEnvironment(const CpuTransportSceneAccess &access, float3 direction)
        {
            return PdfEnvironment(access, direction);
        }
    }
}

#define LT_IRRADIANCE_CONTEXT_PARAMETER const CpuTransportSceneAccess &scene_access
#define LT_IRRADIANCE_CONTEXT scene_access
#define LT_IRRADIANCE_TRACE_CLOSEST(context, origin, direction, maximum_distance) \
    TraceIrradianceClosest(context, origin, direction, maximum_distance)
#define LT_IRRADIANCE_TRACE_ANY(context, origin, direction, maximum_distance) \
    TraceIrradianceAny(context, origin, direction, maximum_distance)
#define LT_IRRADIANCE_LOAD_SURFACE(context, hit) LoadIrradianceSurface(context, hit)
#define LT_IRRADIANCE_LOAD_MATERIAL(context, surface) LoadIrradianceMaterial(context, surface)
#define LT_IRRADIANCE_SAMPLE_LIGHT(context, position, normal, select_u, shape_u) \
    SampleIrradianceLight(context, position, normal, select_u, shape_u)
#define LT_IRRADIANCE_PDF_LIGHT_HIT(context, position, hit) PdfIrradianceLightHit(context, position, hit)
#define LT_IRRADIANCE_SAMPLE_ENVIRONMENT(context, u) SampleIrradianceEnvironment(context, u)
#define LT_IRRADIANCE_SAMPLE_ENVIRONMENT_RNG(context, random_state) SampleIrradianceEnvironment(context, random_state)
#define LT_IRRADIANCE_ADDITIONAL_DIRECT EvaluateIrradianceDirectionalDirect
#define LT_IRRADIANCE_DIRECTIONAL_MISS EvaluateDirectionalMiss
#define LT_IRRADIANCE_EVALUATE_ENVIRONMENT(context, direction) EvaluateIrradianceEnvironment(context, direction)
#define LT_IRRADIANCE_PDF_ENVIRONMENT(context, direction) PdfIrradianceEnvironment(context, direction)
#include "../../../Res/Shaders/hlsl/light_transport/irradiance_integrator.hlsli"
#undef LT_IRRADIANCE_CONTEXT_PARAMETER
#undef LT_IRRADIANCE_CONTEXT
#undef LT_IRRADIANCE_TRACE_CLOSEST
#undef LT_IRRADIANCE_TRACE_ANY
#undef LT_IRRADIANCE_LOAD_SURFACE
#undef LT_IRRADIANCE_LOAD_MATERIAL
#undef LT_IRRADIANCE_SAMPLE_LIGHT
#undef LT_IRRADIANCE_PDF_LIGHT_HIT
#undef LT_IRRADIANCE_SAMPLE_ENVIRONMENT
#undef LT_IRRADIANCE_SAMPLE_ENVIRONMENT_RNG
#undef LT_IRRADIANCE_ADDITIONAL_DIRECT
#undef LT_IRRADIANCE_DIRECTIONAL_MISS
#undef LT_IRRADIANCE_EVALUATE_ENVIRONMENT
#undef LT_IRRADIANCE_PDF_ENVIRONMENT

namespace Ailu::Render::LightTransport
{
    namespace
    {
        float3 EvaluateIrradianceDirectionalDirect(const CpuTransportSceneAccess &access, const IrradianceSurface &surface,
                                                const IrradianceMaterial &material, float3 normal, float3 outgoing, uint profile,
                                                float maximum_distance, float ray_offset, RandomState &random_state)
        {
            float3 result = float3::kZero;
            if (access._light_profile == CpuTransportLightProfile::kReferenceUniform)
                return result;
            for (uint index : access._directional_emitters)
            {
                const float u = SampleUnit(random_state);
                const float v = SampleUnit(random_state);
                const auto sample = SampleLightByIndex(access, index, surface._position, float2(u, v), true);
                const float cosine = LT_Dot(normal, sample._wi);
                if (!sample._valid || cosine <= 1e-6f)
                    continue;
                const auto origin = IrradianceOffsetRayOrigin(surface._position, surface._geometric_normal, sample._wi, ray_offset);
                if (IsOccluded(access, origin, sample._wi, maximum_distance))
                    continue;
                float bsdf_pdf = 0.0f;
                const auto bsdf = IrradianceEvaluateBsdf(profile, material, normal, outgoing, sample._wi, bsdf_pdf);
                const float unified_pdf = sample._conditional_pdf * LightSelectionPmf(access, index);
                const float weight = PowerHeuristicThree(sample._conditional_pdf, unified_pdf, bsdf_pdf);
                result += TransportNeeContribution(sample._radiance, bsdf, cosine, sample._conditional_pdf, weight);
            }
            return result;
        }

        bool ValidateSettings(const CpuIrradianceSettings &settings, String &error)
        {
            if (settings._sample_count == 0u)
            {
                error = "Irradiance sample count must be positive";
                return false;
            }
            if (!std::isfinite(settings._max_distance) || settings._max_distance <= 0.0f ||
                !std::isfinite(settings._ray_offset) || settings._ray_offset < 0.0f)
            {
                error = "Irradiance distance and ray offset must be finite and non-negative";
                return false;
            }
            if (settings._sample_begin > std::numeric_limits<uint>::max() - settings._sample_count)
            {
                error = "Irradiance sample index range overflows uint32";
                return false;
            }
            if (settings._profile != ECpuIrradianceProfile::kLambertReference &&
                settings._profile != ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter)
            {
                error = "Irradiance profile is unsupported";
                return false;
            }
            return true;
        }

        void Accumulate(CpuIrradianceResult &result, float3 value)
        {
            result._sum[0] += static_cast<double>(value.x);
            result._sum[1] += static_cast<double>(value.y);
            result._sum[2] += static_cast<double>(value.z);
        }

        CpuIrradianceResult Finish(CpuIrradianceResult result, uint count)
        {
            result._sample_count = count;
            const double inverse_count = 1.0 / static_cast<double>(count);
            result._irradiance = float3(static_cast<float>(result._sum[0] * inverse_count),
                                      static_cast<float>(result._sum[1] * inverse_count),
                                      static_cast<float>(result._sum[2] * inverse_count));
            if (!IsFinite(result._irradiance))
            {
                result._error = "Irradiance accumulation produced a non-finite value";
                return result;
            }
            result._success = true;
            return result;
        }

        bool ValidateReceiver(const CpuIrradianceReceiver &receiver, String &error)
        {
            if (!IsFinite(receiver._position) || !IsFinite(receiver._geometric_normal) || !IsFinite(receiver._shading_normal))
            {
                error = "Irradiance receiver contains a non-finite value";
                return false;
            }
            if (LT_Dot(receiver._geometric_normal, receiver._geometric_normal) <= 1e-20f ||
                LT_Dot(receiver._shading_normal, receiver._shading_normal) <= 1e-20f)
            {
                error = "Irradiance receiver normals must be nonzero";
                return false;
            }
            return true;
        }
    }

    float3 EvaluateLambertReference(float3 albedo, float3 incident_radiance)
    {
        return albedo * incident_radiance;
    }

    CpuIrradianceResult IntegrateHemisphereConstantEnvironment(const CpuIrradianceReceiver &receiver,
                                                               float3 incident_radiance, uint stable_id,
                                                               const CpuIrradianceSettings &settings)
    {
        CpuIrradianceResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateReceiver(receiver, result._error) ||
            !IsFinite(incident_radiance))
        {
            if (result._error.empty())
                result._error = "Constant-radiance fixture contains non-finite input";
            return result;
        }
        const float3 normal = LT_Normalize(receiver._shading_normal);
        for (uint offset = 0u; offset < settings._sample_count; ++offset)
        {
            RandomState random_state = InitSampleSeed(stable_id, settings._sample_begin + offset, settings._seed);
            const float3 direction = SampleCosineHemisphere(normal, float2(SampleUnit(random_state), SampleUnit(random_state)));
            if (!IsFinite(direction))
            {
                result._error = "Cosine sampling produced a non-finite direction";
                return result;
            }
            Accumulate(result, incident_radiance * kTransportPi);
        }
        return Finish(std::move(result), settings._sample_count);
    }

    CpuIrradianceResult IntegrateSingleBounceIndirect(const CpuTransportSceneAccess &scene_access,
                                                       const CpuIrradianceReceiver &receiver, uint stable_id,
                                                       const CpuIrradianceSettings &settings,
                                                       std::span<CpuTransportDiagnostic> diagnostics)
    {
        CpuIrradianceResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateReceiver(receiver, result._error))
            return result;
        if (scene_access._scene == nullptr || !scene_access._scene->IsBuilt() ||
            scene_access._scene->SnapshotRevision() != scene_access._snapshot_revision)
        {
            result._error = "Irradiance requires a current built immutable CPU transport snapshot";
            return result;
        }
        if (scene_access._scene->Profile() == CpuTraceSceneProfile::kStandardSurface)
        {
            result._error = "StandardSurface requires IntegrateSurfaceIrradiance and its shared coverage/medium path loop";
            return result;
        }
        const uint profile = settings._profile == ECpuIrradianceProfile::kLambertReference
            ? kIrradianceProfileLambertReference : kIrradianceProfileOpaqueGgx;
        for (uint offset = 0u; offset < settings._sample_count; ++offset)
        {
            const uint sample_index = settings._sample_begin + offset;
            const IrradianceSingleSampleResult sample = IntegrateSingleBounceIndirectSample(
                scene_access, receiver._position, LT_Normalize(receiver._geometric_normal),
                LT_Normalize(receiver._shading_normal), receiver._material_index, stable_id, sample_index,
                settings._seed, profile, settings._environment_nee, settings._max_distance, settings._ray_offset);
            if (!sample._valid || !IsFinite(sample._irradiance))
            {
                result._error = "Shared single-bounce integrator rejected or produced a non-finite sample";
                return result;
            }
            Accumulate(result, sample._irradiance);
            if (offset < diagnostics.size())
            {
                CpuTransportDiagnostic &diagnostic = diagnostics[offset];
                diagnostic = CpuTransportDiagnostic{};
                diagnostic._stable_id = stable_id;
                diagnostic._sample_index = sample_index;
                diagnostic._initial_hit._type = static_cast<CpuTransportHitType>(sample._initial_hit._kind);
                diagnostic._initial_hit._light_index = sample._initial_hit._light_index;
                diagnostic._initial_hit._t = sample._initial_hit._distance;
                diagnostic._initial_hit._radiance = sample._initial_hit._radiance;
                diagnostic._initial_hit._surface._world_position = sample._initial_hit._surface._position;
                diagnostic._initial_hit._surface._geometric_normal = sample._initial_hit._surface._geometric_normal;
                diagnostic._initial_hit._surface._shading_normal = sample._initial_hit._surface._shading_normal;
                diagnostic._initial_hit._surface._uv = sample._initial_hit._surface._uv;
                diagnostic._initial_hit._surface._material_index = sample._initial_hit._surface._material_index;
                diagnostic._initial_hit._surface._primitive_index = sample._initial_hit._surface._primitive_index;
                diagnostic._initial_hit._surface._submesh_index = sample._initial_hit._surface._submesh_index;
                diagnostic._initial_hit._surface._triangle_index = sample._initial_hit._surface._triangle_index;
                diagnostic._initial_hit._trace_hit._barycentrics = sample._initial_hit._barycentrics;
                diagnostic._initial_hit._trace_hit._t = sample._initial_hit._distance;
                diagnostic._initial_hit._trace_hit._primitive_index = sample._initial_hit._primitive_index;
                diagnostic._initial_hit._trace_hit._submesh_index = sample._initial_hit._submesh_index;
                diagnostic._initial_hit._trace_hit._triangle_index = sample._initial_hit._triangle_index;
                diagnostic._initial_hit._trace_hit._source_triangle_index = sample._initial_hit._source_triangle_index;
                diagnostic._initial_hit._trace_hit._front_face = sample._initial_hit._front_face;
                diagnostic._secondary_hit._type = static_cast<CpuTransportHitType>(sample._terminal_hit._kind);
                diagnostic._secondary_hit._light_index = sample._terminal_hit._light_index;
                diagnostic._secondary_hit._t = sample._terminal_hit._distance;
                diagnostic._secondary_hit._radiance = sample._terminal_hit._radiance;
                diagnostic._secondary_hit._surface._world_position = sample._terminal_hit._surface._position;
                diagnostic._secondary_hit._surface._geometric_normal = sample._terminal_hit._surface._geometric_normal;
                diagnostic._secondary_hit._surface._shading_normal = sample._terminal_hit._surface._shading_normal;
                diagnostic._secondary_hit._surface._uv = sample._terminal_hit._surface._uv;
                diagnostic._secondary_hit._surface._material_index = sample._terminal_hit._surface._material_index;
                diagnostic._secondary_hit._surface._primitive_index = sample._terminal_hit._surface._primitive_index;
                diagnostic._secondary_hit._surface._submesh_index = sample._terminal_hit._surface._submesh_index;
                diagnostic._secondary_hit._surface._triangle_index = sample._terminal_hit._surface._triangle_index;
                diagnostic._secondary_hit._trace_hit._barycentrics = sample._terminal_hit._barycentrics;
                diagnostic._secondary_hit._trace_hit._t = sample._terminal_hit._distance;
                diagnostic._secondary_hit._trace_hit._primitive_index = sample._terminal_hit._primitive_index;
                diagnostic._secondary_hit._trace_hit._submesh_index = sample._terminal_hit._submesh_index;
                diagnostic._secondary_hit._trace_hit._triangle_index = sample._terminal_hit._triangle_index;
                diagnostic._secondary_hit._trace_hit._source_triangle_index = sample._terminal_hit._source_triangle_index;
                diagnostic._secondary_hit._trace_hit._front_face = sample._terminal_hit._front_face;
                diagnostic._initial_ray._origin = sample._initial_ray_origin;
                diagnostic._initial_ray._direction = sample._initial_ray_direction;
                diagnostic._initial_ray._t_min = 1e-5f;
                diagnostic._initial_ray._t_max = settings._max_distance;
                diagnostic._secondary_ray._origin = sample._terminal_ray_origin;
                diagnostic._secondary_ray._direction = sample._terminal_ray_direction;
                diagnostic._secondary_ray._t_min = 1e-5f;
                diagnostic._secondary_ray._t_max = settings._max_distance;
                diagnostic._light_index = sample._light_index;
                diagnostic._light_pdf = sample._light_pdf;
                diagnostic._light_selection_pmf = sample._light_selection_pmf;
                diagnostic._light_conditional_pdf = sample._light_conditional_pdf;
                diagnostic._bsdf_pdf = sample._bsdf_pdf;
                diagnostic._mis_weight = sample._mis_weight;
                diagnostic._nee_mis_weight = sample._nee_mis_weight;
                diagnostic._environment_nee_mis_weight = sample._environment_nee_mis_weight;
                diagnostic._terminal_mis_weight = sample._terminal_mis_weight;
                diagnostic._nee_contribution = sample._nee_contribution;
                diagnostic._terminal_contribution = sample._terminal_contribution;
                diagnostic._contribution = sample._irradiance;
            }
        }
        return Finish(std::move(result), settings._sample_count);
    }
}
