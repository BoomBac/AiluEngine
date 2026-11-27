#include "Render/LightTransport/PathIntegrator.h"

#include "../../../Res/Shaders/hlsl/light_transport/irradiance_types.hlsli"
#include "../../../Res/Shaders/hlsl/light_transport/opaque_bsdf.hlsli"
#include "../../../Res/Shaders/hlsl/light_transport/path_bsdf.hlsli"
#include "../../../Res/Shaders/hlsl/light_transport/path_types.hlsli"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace Ailu::Render::LightTransport
{
    struct CpuPathContext
    {
        const CpuTransportSceneAccess *_scene_access = nullptr;
        CpuIrradianceReceiver _receiver;
        ECpuIrradianceProfile _profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        float _max_distance = 10000.0f;
        float _ray_offset = 1e-4f;
        bool _environment_nee = true;
        bool _receiver_pending = false;
        bool _first_ray_pending = false;
        uint _ray_mask = 0xffffffffu;
        float _initial_t_min = 1e-5f;
        float _initial_t_max = 10000.0f;
        bool _surface_irradiance = false;
        bool _scattered_at_real_surface = false;
        float3 _previous_surface_position = float3(0.0f, 0.0f, 0.0f);
        std::vector<CpuTransportPathHit> _hits;
        String _error;
    };

    LtPathHit TracePathClosest(CpuPathContext &context, float3 origin, float3 direction);
    LtPathScatterStep EvaluatePathScatter(CpuPathContext &context, const LtPathHit &hit, float3 outgoing, uint depth,
                                          RandomState &random_state);
    float3 EvaluatePathMiss(CpuPathContext &context, float3 throughput, float3 direction, float previous_pdf,
                          bool has_previous_sample);
    float3 OffsetPathOrigin(CpuPathContext &context, const LtPathHit &hit, float3 direction);
    bool ClassifyPathDirect(CpuPathContext &context, const LtPathIntegratorState &state, uint event_kind);

}

#define LT_PATH_CONTEXT_PARAMETER CpuPathContext &path_context
#define LT_PATH_CONTEXT path_context
#define LT_PATH_RNG_TYPE RandomState
#define LT_PATH_SAMPLE_UNIT(random_state) SampleUnit(random_state)
#define LT_PATH_TRACE_CLOSEST(context, origin, direction) TracePathClosest(context, origin, direction)
#define LT_PATH_EVALUATE_SCATTER(context, hit, outgoing, depth, random_state) \
    EvaluatePathScatter(context, hit, outgoing, depth, random_state)
#define LT_PATH_MISS_CONTRIBUTION(context, throughput, direction, previous_pdf, has_previous_sample) \
    EvaluatePathMiss(context, throughput, direction, previous_pdf, has_previous_sample)
#define LT_PATH_OFFSET_ORIGIN(context, hit, direction) OffsetPathOrigin(context, hit, direction)
#define LT_PATH_CLASSIFY_DIRECT(context, state, event_kind) ClassifyPathDirect(context, state, event_kind)
#define LT_PATH_MEDIUM_ABSORPTION(context, sigma_a, distance) LtApplyMediumAbsorption(sigma_a, distance)
#include "../../../Res/Shaders/hlsl/light_transport/path_integrator.hlsli"
#undef LT_PATH_CONTEXT_PARAMETER
#undef LT_PATH_CONTEXT
#undef LT_PATH_RNG_TYPE
#undef LT_PATH_SAMPLE_UNIT
#undef LT_PATH_TRACE_CLOSEST
#undef LT_PATH_EVALUATE_SCATTER
#undef LT_PATH_MISS_CONTRIBUTION
#undef LT_PATH_OFFSET_ORIGIN
#undef LT_PATH_CLASSIFY_DIRECT
#undef LT_PATH_MEDIUM_ABSORPTION

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr uint kSyntheticReceiverToken = std::numeric_limits<uint>::max();

        bool IsFinite(float3 value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        float3 OrientedNormal(float3 geometric_normal, float3 shading_normal, float3 outgoing)
        {
            geometric_normal = LT_Normalize(geometric_normal);
            if (LT_Dot(geometric_normal, outgoing) < 0.0f)
                geometric_normal = -geometric_normal;
            shading_normal = LT_Normalize(shading_normal);
            if (LT_Dot(shading_normal, geometric_normal) < 0.0f)
                shading_normal = -shading_normal;
            return LT_Dot(shading_normal, outgoing) > 0.0f ? shading_normal : geometric_normal;
        }

        float3 EvaluateBsdf(CpuPathContext &context, const Material &material, float3 normal, float3 outgoing,
                          float3 incoming, float &pdf, bool synthetic_receiver, bool front_face = true)
        {
            if (!synthetic_receiver && context._profile == ECpuIrradianceProfile::kStandardSurface)
                return LtEvaluateBsdf(LtCreateTraceContext(material, front_face), normal, outgoing, incoming, pdf);
            if (synthetic_receiver || context._profile == ECpuIrradianceProfile::kLambertReference)
            {
                pdf = PdfCosineHemisphere(LT_Dot(normal, incoming));
                return material._albedo * (1.0f / kTransportPi);
            }
            OpaqueMaterial opaque_material;
            opaque_material._albedo = material._albedo;
            opaque_material._roughness = material._roughness;
            opaque_material._metallic = material._metallic;
            const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdf(normal, outgoing, incoming, opaque_material);
            pdf = evaluation._pdf;
            return evaluation._value;
        }

        OpaqueBsdfSample SampleBsdf(CpuPathContext &context, const Material &material, float3 normal,
                                    float3 outgoing, RandomState &random_state, bool synthetic_receiver)
        {
            if (synthetic_receiver || context._profile == ECpuIrradianceProfile::kLambertReference)
            {
                OpaqueBsdfSample result{};
                const float sample_u = SampleUnit(random_state);
                const float sample_v = SampleUnit(random_state);
                result._wi = SampleCosineHemisphere(normal, float2(sample_u, sample_v));
                result._h = float3(0.0f, 0.0f, 0.0f);
                result._weight = material._albedo;
                result._pdf = PdfCosineHemisphere(LT_Dot(normal, result._wi));
                result._is_delta = false;
                result._valid = result._pdf > 0.0f;
                return result;
            }
            OpaqueMaterial opaque_material;
            opaque_material._albedo = material._albedo;
            opaque_material._roughness = material._roughness;
            opaque_material._metallic = material._metallic;
            const float select_u = SampleUnit(random_state);
            const float sample_u = SampleUnit(random_state);
            const float sample_v = SampleUnit(random_state);
            const OpaqueBsdfSample sample = SampleOpaqueBsdf(normal, outgoing, opaque_material,
                                                              select_u, sample_u, sample_v);
            const float legacy_auxiliary_sample = SampleUnit(random_state);
            (void)legacy_auxiliary_sample;
            return sample;
        }

        bool IsBlocked(const CpuPathContext &context, float3 origin, const CpuTransportLightSample &light_sample)
        {
            if (context._scene_access->_light_profile != CpuTransportLightProfile::kReferenceUniform)
            {
                const float maximum = std::isfinite(light_sample._distance) ? light_sample._distance * 0.98f : context._max_distance;
                return IsOccluded(*context._scene_access, origin, light_sample._wi, maximum);
            }
            float shadow_max = context._max_distance;
            float3 shadow_direction = light_sample._wi;
            if (std::isfinite(light_sample._distance))
            {
                const float3 to_light = light_sample._position - origin;
                const float distance_squared = LT_Dot(to_light, to_light);
                if (distance_squared <= 1e-10f)
                    return false;
                const float distance = LT_Sqrt(distance_squared);
                shadow_direction = to_light / distance;
                shadow_max = std::min(context._max_distance, distance - context._ray_offset);
            }
            if (shadow_max <= 1e-5f)
                return false;
            return IsOccluded(*context._scene_access, origin, shadow_direction, shadow_max);
        }

        LtPathScatterStep SampleStandardScatter(CpuPathContext &context, const LtPathHit &hit, const Material &material,
                                                float3 outgoing, RandomState &random_state)
        {
            LtPathScatterStep result{};
            TraceContext trace_context = LtCreateTraceContext(material, hit._front_face != 0u);
            LtBsdfSample sample{};
            if (material._is_smooth_dielectric)
            {
                const float lobe_u = SampleUnit(random_state);
                if (lobe_u < LT_Saturate(material._transmission))
                {
                    const float event_u = SampleUnit(random_state);
                    const auto bounce = LtSampleSmoothDielectric(trace_context, hit._geometric_normal, outgoing, lobe_u, event_u);
                    result._ray_direction = bounce._direction;
                    result._throughput_weight = bounce._throughput_weight;
                    result._bsdf_pdf = bounce._pdf;
                    result._valid = bounce._valid;
                    result._is_delta = true;
                    result._is_transmission = bounce._is_transmission;
                    result._ray_origin = LtOffsetRayOrigin(hit._position, hit._geometric_normal, result._ray_direction, hit._distance);
                    return result;
                }
                const float select_u = SampleUnit(random_state);
                const float sample_u = SampleUnit(random_state);
                const float sample_v = SampleUnit(random_state);
                const float auxiliary_u = SampleUnit(random_state);
                sample = LtSampleBrdf(trace_context, hit._shading_normal, outgoing,
                    material._transmission + (1.0f - material._transmission) * select_u, sample_u, sample_v, auxiliary_u);
            }
            else
            {
                const float select_u = SampleUnit(random_state);
                const float sample_u = SampleUnit(random_state);
                const float sample_v = SampleUnit(random_state);
                const float auxiliary_u = SampleUnit(random_state);
                sample = LtSampleBrdf(trace_context, hit._shading_normal, outgoing, select_u, sample_u, sample_v, auxiliary_u);
            }
            if (sample._wi == float3::kZero)
                return result;
            result._ray_direction = sample._wi;
            result._ray_origin = LtOffsetRayOrigin(hit._position, hit._geometric_normal, sample._wi, hit._distance);
            if (sample._is_delta)
            {
                result._valid = sample._delta_pdf > 0.0f && LT_Dot(hit._shading_normal, sample._wi) > 0.0f;
                result._is_delta = true;
                result._bsdf_pdf = sample._delta_pdf;
                result._throughput_weight = sample._delta_weight;
                return result;
            }
            trace_context._lobe = sample._lobe;
            trace_context._sampled_h = sample._h;
            float pdf = 0.0f;
            const float3 bsdf = LtEvaluateBsdf(trace_context, hit._shading_normal, outgoing, sample._wi, pdf);
            const float cosine = LT_Abs(LT_Dot(hit._shading_normal, sample._wi));
            if (pdf <= 1e-6f || cosine <= 1e-6f || bsdf == float3::kZero)
                return result;
            result._valid = true;
            result._carry_mis = true;
            result._is_transmission = sample._is_transmission;
            result._bsdf_pdf = pdf;
            result._throughput_weight = bsdf * (cosine / pdf);
            if (!IsFinite(result._throughput_weight) || !IsFinite(result._ray_direction) || !std::isfinite(pdf))
            {
                context._error = "Standard surface produced a non-finite BSDF sample";
                result._valid = false;
            }
            return result;
        }

        float3 EvaluateDirectLighting(CpuPathContext &context, const LtPathHit &path_hit, float3 outgoing,
                                    const Material &material, bool synthetic_receiver,
                                    RandomState &random_state)
        {
            const bool standard_surface = context._profile == ECpuIrradianceProfile::kStandardSurface && !synthetic_receiver;
            const float3 normal = standard_surface ? path_hit._shading_normal :
                OrientedNormal(path_hit._geometric_normal, path_hit._shading_normal, outgoing);
            float3 direct_lighting(0.0f, 0.0f, 0.0f);
            const bool gpu_profile = context._scene_access->_light_profile != CpuTransportLightProfile::kReferenceUniform;
            if (standard_surface ? !LtHasContinuousBsdf(material) :
                gpu_profile && !synthetic_receiver && material._roughness <= 1e-3f && material._metallic >= 1.0f)
                return direct_lighting;
            if (!context._scene_access->Emitters().empty())
            {
                const float light_select_u = SampleUnit(random_state);
                const float light_shape_u = SampleUnit(random_state);
                const float light_shape_v = SampleUnit(random_state);
                const CpuTransportLightSample light_sample = SampleLight(
                    *context._scene_access, path_hit._position, light_select_u, float2(light_shape_u, light_shape_v));
                const float cosine = standard_surface ? LtDirectLightCosTheta(material, normal, light_sample._wi) :
                    LT_Max(LT_Dot(normal, light_sample._wi), 0.0f);
                if (light_sample._valid && light_sample._pdf > 0.0f && cosine > 0.0f)
                {
                    float bsdf_pdf = 0.0f;
                    const float3 bsdf = EvaluateBsdf(context, material, normal, outgoing, light_sample._wi,
                                                   bsdf_pdf, synthetic_receiver, path_hit._front_face != 0u);
                    const float3 shadow_origin = OffsetPathOrigin(context, path_hit, light_sample._wi);
                    if (bsdf_pdf >= 0.0f && !IsBlocked(context, shadow_origin, light_sample))
                    {
                        const bool sun = gpu_profile && context._scene_access->_emitters[light_sample._light_index]._light._type == 0u;
                        const float mis_weight = light_sample._is_delta ? 1.0f : sun ?
                            PowerHeuristicThree(light_sample._pdf, bsdf_pdf, light_sample._conditional_pdf) : PowerHeuristic(light_sample._pdf, bsdf_pdf);
                        direct_lighting += TransportNeeContribution(light_sample._radiance, bsdf,
                            cosine, light_sample._pdf, mis_weight);
                    }
                }
            }

            if (gpu_profile)
            {
                for (uint index : context._scene_access->_directional_emitters)
                {
                    const float u = SampleUnit(random_state);
                    const float v = SampleUnit(random_state);
                    const auto sample = SampleLightByIndex(*context._scene_access, index, path_hit._position, float2(u, v), true);
                    const float cosine = standard_surface ? LtDirectLightCosTheta(material, normal, sample._wi) : LT_Dot(normal, sample._wi);
                    if (!sample._valid || cosine <= 1e-6f)
                        continue;
                    const float3 origin = OffsetPathOrigin(context, path_hit, sample._wi);
                    if (IsOccluded(*context._scene_access, origin, sample._wi, context._max_distance))
                        continue;
                    float bsdf_pdf = 0.0f;
                    const auto bsdf = EvaluateBsdf(context, material, normal, outgoing, sample._wi, bsdf_pdf, synthetic_receiver,
                                                    path_hit._front_face != 0u);
                    const float unified_pdf = sample._conditional_pdf * LightSelectionPmf(*context._scene_access, index);
                    const float weight = PowerHeuristicThree(sample._conditional_pdf, unified_pdf, bsdf_pdf);
                    direct_lighting += TransportNeeContribution(sample._radiance, bsdf, cosine, sample._conditional_pdf, weight);
                }
            }

            if (context._environment_nee)
            {
                const CpuTransportEnvironmentSample environment_sample = SampleEnvironment(
                    *context._scene_access, random_state);
                const float cosine = standard_surface ? LtDirectLightCosTheta(material, normal, environment_sample._direction) :
                    LT_Max(LT_Dot(normal, environment_sample._direction), 0.0f);
                if (environment_sample._valid && environment_sample._pdf > 0.0f && cosine > 0.0f)
                {
                    float bsdf_pdf = 0.0f;
                    const float3 bsdf = EvaluateBsdf(context, material, normal, outgoing,
                                                   environment_sample._direction, bsdf_pdf, synthetic_receiver, path_hit._front_face != 0u);
                    const float3 shadow_origin = OffsetPathOrigin(context, path_hit, environment_sample._direction);
                    if (bsdf_pdf >= 0.0f && !IsOccluded(*context._scene_access, shadow_origin,
                                                       environment_sample._direction, context._max_distance))
                    {
                        const float mis_weight = PowerHeuristic(environment_sample._pdf, bsdf_pdf);
                        direct_lighting += TransportNeeContribution(environment_sample._radiance, bsdf,
                            cosine,
                            environment_sample._pdf, mis_weight);
                    }
                }
            }
            return direct_lighting;
        }

        bool ValidateSettings(const CpuPathIntegratorSettings &settings, String &error)
        {
            if (settings._sample_count == 0u || settings._sample_begin > std::numeric_limits<uint>::max() - settings._sample_count)
            {
                error = "Path sample count must be positive and its range must not overflow uint32";
                return false;
            }
            if (!std::isfinite(settings._max_distance) || settings._max_distance <= 0.0f ||
                !std::isfinite(settings._ray_offset) || settings._ray_offset < 0.0f)
            {
                error = "Path maximum distance and ray offset must be finite and non-negative";
                return false;
            }
            if (settings._profile != ECpuIrradianceProfile::kLambertReference &&
                settings._profile != ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter &&
                settings._profile != ECpuIrradianceProfile::kStandardSurface)
            {
                error = "CPU path material profile is unsupported";
                return false;
            }
            if (settings._mode > ECpuPathIntegratorMode::kFullIrradiance)
            {
                error = "CPU path integrator mode is unsupported";
                return false;
            }
            return true;
        }

        bool ValidateScene(const CpuTransportSceneAccess &scene_access, ECpuIrradianceProfile profile, String &error)
        {
            if (scene_access._scene == nullptr || !scene_access._scene->IsBuilt() ||
                scene_access._scene->SnapshotRevision() != scene_access._snapshot_revision)
            {
                error = "Path integration requires a current built immutable CPU transport snapshot";
                return false;
            }
            if ((scene_access._scene->Profile() == CpuTraceSceneProfile::kStandardSurface) !=
                (profile == ECpuIrradianceProfile::kStandardSurface))
            {
                error = "Standard-surface snapshots require the explicit StandardSurface integrator profile";
                return false;
            }
            return true;
        }

        bool ValidateReceiver(const CpuIrradianceReceiver &receiver, String &error)
        {
            if (!IsFinite(receiver._position) || !IsFinite(receiver._geometric_normal) ||
                !IsFinite(receiver._shading_normal) ||
                LT_Dot(receiver._geometric_normal, receiver._geometric_normal) <= 1e-20f ||
                LT_Dot(receiver._shading_normal, receiver._shading_normal) <= 1e-20f)
            {
                error = "Irradiance receiver must contain finite coordinates and nonzero normals";
                return false;
            }
            return true;
        }

        void Accumulate(CpuPathIntegratorResult &result, float3 value)
        {
            result._sum[0] += static_cast<double>(value.x);
            result._sum[1] += static_cast<double>(value.y);
            result._sum[2] += static_cast<double>(value.z);
        }

        float3 Average(const double sum[3], uint sample_count)
        {
            const double inverse_count = 1.0 / static_cast<double>(sample_count);
            return float3(static_cast<float>(sum[0] * inverse_count), static_cast<float>(sum[1] * inverse_count),
                        static_cast<float>(sum[2] * inverse_count));
        }

        bool Finish(CpuPathIntegratorResult &result)
        {
            result._radiance = Average(result._sum, result._sample_count);
            if (!IsFinite(result._radiance))
            {
                result._error = "Path integration produced a non-finite result";
                return false;
            }
            result._success = true;
            return true;
        }
    }

    LtPathHit TracePathClosest(CpuPathContext &context, float3 origin, float3 direction)
    {
        LtPathHit result{};
        result._kind = kLtPathMiss;
        result._surface_token = 0u;
        result._light_index = 0xffffffffu;
        result._distance = context._max_distance;
        result._light_pdf = 0.0f;
        result._opacity = 1.0f;
        result._position = float3(0.0f, 0.0f, 0.0f);
        result._geometric_normal = float3(0.0f, 0.0f, 1.0f);
        result._shading_normal = float3(0.0f, 0.0f, 1.0f);
        result._albedo = float3(1.0f, 1.0f, 1.0f);
        result._radiance = float3(0.0f, 0.0f, 0.0f);
        result._emission = float3(0.0f, 0.0f, 0.0f);
        result._is_glass = false;
        result._is_emissive_light = false;
        result._front_face = 0u;
        if (context._receiver_pending)
        {
            context._receiver_pending = false;
            result._kind = kLtPathSurface;
            result._surface_token = kSyntheticReceiverToken;
            result._distance = 0.0f;
            result._position = context._receiver._position;
            result._geometric_normal = LT_Normalize(context._receiver._geometric_normal);
            result._shading_normal = LT_Normalize(context._receiver._shading_normal);
            return result;
        }

        CpuTraceRay ray;
        ray._origin = origin;
        ray._direction = direction;
        ray._mask = context._ray_mask;
        ray._t_min = context._first_ray_pending ? context._initial_t_min :
            context._profile == ECpuIrradianceProfile::kStandardSurface ? 0.001f : 1e-5f;
        ray._t_max = context._first_ray_pending ? context._initial_t_max : context._max_distance;
        context._first_ray_pending = false;
        const CpuTransportPathHit cpu_hit = TraceClosest(*context._scene_access, ray);
        if (cpu_hit._type == CpuTransportHitType::kMiss)
            return result;
        result._distance = cpu_hit._t;
        result._position = cpu_hit._surface._world_position;
        result._geometric_normal = cpu_hit._surface._geometric_normal;
        result._shading_normal = cpu_hit._surface._shading_normal;
        result._front_face = cpu_hit._trace_hit._front_face ? 1u : 0u;
        if (context._profile == ECpuIrradianceProfile::kStandardSurface && result._front_face == 0u)
            result._geometric_normal = -result._geometric_normal;
        result._light_index = cpu_hit._light_index;
        if (cpu_hit._type == CpuTransportHitType::kAnalyticLight)
        {
            result._kind = kLtPathAnalyticLight;
            result._radiance = cpu_hit._radiance;
            result._light_pdf = PdfLightForHit(*context._scene_access, context._previous_surface_position, cpu_hit);
            return result;
        }

        const uint token = static_cast<uint>(context._hits.size());
        context._hits.push_back(cpu_hit);
        result._kind = kLtPathSurface;
        result._surface_token = token;
        result._is_emissive_light = cpu_hit._type == CpuTransportHitType::kEmitterSurface;
        if (result._is_emissive_light)
        {
            result._radiance = cpu_hit._radiance;
            result._light_pdf = PdfLightForHit(*context._scene_access, context._previous_surface_position, cpu_hit);
        }
        const auto materials = context._scene_access->_scene->Materials();
        if (cpu_hit._surface._material_index < materials.size())
        {
            const Material &material = cpu_hit._material;
            result._albedo = material._albedo;
            result._emission = material._emission;
            result._opacity = context._profile == ECpuIrradianceProfile::kStandardSurface ? material._opacity : 1.0f;
            result._is_glass = material._is_glass;
        }
        return result;
    }

    LtPathScatterStep EvaluatePathScatter(CpuPathContext &context, const LtPathHit &hit, float3 outgoing, uint,
                                          RandomState &random_state)
    {
        LtPathScatterStep result{};
        result._direct_lighting = float3(0.0f, 0.0f, 0.0f);
        result._ray_origin = hit._position;
        result._ray_direction = float3(0.0f, 0.0f, 1.0f);
        result._throughput_weight = float3(0.0f, 0.0f, 0.0f);
        result._next_medium_sigma_a = float3(0.0f, 0.0f, 0.0f);
        result._bsdf_pdf = 0.0f;
        result._valid = false;
        result._carry_mis = false;
        result._is_transmission = false;
        const bool synthetic_receiver = hit._surface_token == kSyntheticReceiverToken;
        const CpuTransportPathHit *cpu_hit = nullptr;
        CpuTraceSurface surface;
        if (synthetic_receiver)
        {
            surface._world_position = context._receiver._position;
            surface._geometric_normal = context._receiver._geometric_normal;
            surface._shading_normal = context._receiver._shading_normal;
            surface._material_index = context._receiver._material_index;
        }
        else if (hit._surface_token < context._hits.size())
        {
            cpu_hit = &context._hits[hit._surface_token];
            surface = cpu_hit->_surface;
        }
        else
        {
            context._error = "Path surface token is outside the immutable CPU hit table";
            return result;
        }

        Material material{};
        if (synthetic_receiver)
        {
            material._albedo = float3(kTransportPi, kTransportPi, kTransportPi);
            material._roughness = 1.0f;
        }
        else
            material = cpu_hit->_material;
        const bool standard_surface = context._profile == ECpuIrradianceProfile::kStandardSurface && !synthetic_receiver;
        const float3 normal = standard_surface ? LtPathShadingNormal(hit._geometric_normal, hit._shading_normal, outgoing) :
            OrientedNormal(surface._geometric_normal, surface._shading_normal, outgoing);
        LtPathHit shading_hit = hit;
        shading_hit._geometric_normal = standard_surface ? hit._geometric_normal : surface._geometric_normal;
        shading_hit._shading_normal = normal;
        result._direct_lighting = EvaluateDirectLighting(context, shading_hit, outgoing, material,
                                                        synthetic_receiver, random_state);
        context._previous_surface_position = surface._world_position;
        if (!synthetic_receiver)
        {
            context._scattered_at_real_surface = true;
        }

        if (standard_surface)
        {
            auto scatter = SampleStandardScatter(context, shading_hit, material, outgoing, random_state);
            scatter._direct_lighting = result._direct_lighting;
            if (scatter._is_transmission)
                scatter._next_medium_sigma_a = hit._front_face != 0u ? material._sigma_a : float3::kZero;
            return scatter;
        }

        const OpaqueBsdfSample sample = SampleBsdf(context, material, normal, outgoing, random_state,
                                                   synthetic_receiver);
        if (!sample._valid || sample._pdf <= 0.0f)
            return result;
        result._ray_origin = OffsetPathOrigin(context, shading_hit, sample._wi);
        result._ray_direction = sample._wi;
        result._throughput_weight = sample._weight;
        result._bsdf_pdf = sample._pdf;
        result._valid = true;
        result._carry_mis = !sample._is_delta;
        result._is_transmission = false;
        return result;
    }

    float3 EvaluatePathMiss(CpuPathContext &context, float3 throughput, float3 direction, float previous_pdf,
                          bool has_previous_sample)
    {
        const float3 environment = EvaluateEnvironment(*context._scene_access, direction);
        const float3 directional = EvaluateDirectionalMiss(*context._scene_access, direction, previous_pdf, has_previous_sample);
        if (!context._environment_nee || !has_previous_sample)
            return throughput * environment + throughput * directional;
        const float environment_pdf = PdfEnvironment(*context._scene_access, direction);
        return throughput * environment * PowerHeuristic(previous_pdf, environment_pdf) + throughput * directional;
    }

    float3 OffsetPathOrigin(CpuPathContext &context, const LtPathHit &hit, float3 direction)
    {
        if (context._profile == ECpuIrradianceProfile::kStandardSurface)
            return LtOffsetRayOrigin(hit._position, hit._geometric_normal, direction, hit._distance);
        const float sign = LT_Dot(hit._geometric_normal, direction) >= 0.0f ? 1.0f : -1.0f;
        return hit._position + hit._geometric_normal * (sign * context._ray_offset);
    }

    bool ClassifyPathDirect(CpuPathContext &context, const LtPathIntegratorState &state, uint)
    {
        if (!context._surface_irradiance)
            return state._depth == 0u;
        return !context._scattered_at_real_surface;
    }

    namespace
    {
        bool ValidatePathRadianceRay(const CpuTraceRay &ray, String &error)
        {
            if (!IsFinite(ray._origin) || !IsFinite(ray._direction) ||
                std::abs(LT_Dot(ray._direction, ray._direction) - 1.0f) > 1e-3f || ray._mask == 0u)
            {
                error = "Path ray must contain finite values and a normalized direction";
                return false;
            }
            if (!std::isfinite(ray._t_min) || std::isnan(ray._t_max) || ray._t_min < 0.0f || ray._t_max <= ray._t_min)
            {
                error = "Path ray interval must be finite and ordered";
                return false;
            }
            return true;
        }

        CpuPathContext MakeContext(const CpuTransportSceneAccess &scene_access,
                                   const CpuPathIntegratorSettings &settings)
        {
            CpuPathContext context;
            context._scene_access = &scene_access;
            context._profile = settings._profile;
            context._max_distance = settings._max_distance;
            context._ray_offset = settings._ray_offset;
            context._environment_nee = settings._environment_nee;
            context._hits.reserve(8u);
            return context;
        }
    }

    CpuPathIntegratorResult IntegratePathRadiance(const CpuTransportSceneAccess &scene_access, const CpuTraceRay &ray,
                                                   uint stable_id, const CpuPathIntegratorSettings &settings)
    {
        CpuPathIntegratorResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateScene(scene_access, settings._profile, result._error) ||
            !ValidatePathRadianceRay(ray, result._error))
            return result;
        if (settings._mode != ECpuPathIntegratorMode::kPathRadiance)
        {
            result._error = "IntegratePathRadiance requires the PathRadiance mode";
            return result;
        }
        double direct_sum[3]{};
        double indirect_sum[3]{};
        for (uint offset = 0u; offset < settings._sample_count; ++offset)
        {
            CpuPathContext context = MakeContext(scene_access, settings);
            context._first_ray_pending = true;
            context._ray_mask = ray._mask;
            context._initial_t_min = settings._profile == ECpuIrradianceProfile::kStandardSurface ? std::max(ray._t_min, 0.001f) : ray._t_min;
            context._initial_t_max = std::min(ray._t_max, settings._max_distance);
            if (context._initial_t_max <= context._initial_t_min)
            {
                result._error = "Path ray interval is empty after applying the configured maximum distance";
                return result;
            }
            RandomState random_state = InitSampleSeed(stable_id, settings._sample_begin + offset, settings._seed);
            const LtPathIntegratorResult sample = IntegratePath(
                context, ray._origin, LT_Normalize(ray._direction), settings._max_scatter_depth, random_state);
            if (!context._error.empty() || !IsFinite(sample._radiance) || !IsFinite(sample._direct_radiance) ||
                !IsFinite(sample._indirect_radiance))
            {
                result._error = context._error.empty() ? "Shared path integrator produced a non-finite sample" : context._error;
                return result;
            }
            Accumulate(result, sample._radiance);
            for (uint channel = 0u; channel < 3u; ++channel)
            {
                direct_sum[channel] += sample._direct_radiance[channel];
                indirect_sum[channel] += sample._indirect_radiance[channel];
            }
            result._scatter_count = sample._scatter_count;
            result._final_rng_state = random_state._seed;
        }
        result._sample_count = settings._sample_count;
        if (!Finish(result))
            return result;
        result._direct_radiance = Average(direct_sum, result._sample_count);
        result._indirect_radiance = Average(indirect_sum, result._sample_count);
        return result;
    }

    CpuPathIntegratorResult IntegrateSurfaceIrradiance(const CpuTransportSceneAccess &scene_access,
                                                        const CpuIrradianceReceiver &receiver, uint stable_id,
                                                        const CpuPathIntegratorSettings &settings)
    {
        CpuPathIntegratorResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateScene(scene_access, settings._profile, result._error) ||
            !ValidateReceiver(receiver, result._error))
            return result;
        if (settings._mode == ECpuPathIntegratorMode::kPathRadiance)
        {
            result._error = "IntegrateSurfaceIrradiance requires an irradiance mode";
            return result;
        }
        if (settings._mode == ECpuPathIntegratorMode::kSingleBounceIndirect && settings._profile != ECpuIrradianceProfile::kStandardSurface)
        {
            CpuIrradianceSettings single_bounce_settings;
            single_bounce_settings._profile = settings._profile;
            single_bounce_settings._seed = settings._seed;
            single_bounce_settings._sample_begin = settings._sample_begin;
            single_bounce_settings._sample_count = settings._sample_count;
            single_bounce_settings._max_distance = settings._max_distance;
            single_bounce_settings._ray_offset = settings._ray_offset;
            single_bounce_settings._environment_nee = settings._environment_nee;
            const CpuIrradianceResult single_bounce = IntegrateSingleBounceIndirect(
                scene_access, receiver, stable_id, single_bounce_settings);
            result._irradiance = single_bounce._irradiance;
            result._radiance = single_bounce._irradiance;
            result._indirect_irradiance = single_bounce._irradiance;
            result._sample_count = single_bounce._sample_count;
            result._sum[0] = single_bounce._sum[0];
            result._sum[1] = single_bounce._sum[1];
            result._sum[2] = single_bounce._sum[2];
            result._success = single_bounce._success;
            result._error = single_bounce._error;
            return result;
        }
        uint max_depth = 1u;
        if (settings._mode == ECpuPathIntegratorMode::kSingleBounceIndirect)
            max_depth = 2u; // Synthetic receiver plus exactly one real surface scatter; null events keep the same depth.
        if (settings._mode == ECpuPathIntegratorMode::kFullIrradiance)
        {
            if (settings._max_scatter_depth > std::numeric_limits<uint>::max() - 1u)
            {
                result._error = "Irradiance scatter depth overflows uint32";
                return result;
            }
            max_depth = settings._max_scatter_depth + 1u;
        }

        double direct_sum[3]{};
        double indirect_sum[3]{};
        double total_sum[3]{};
        for (uint offset = 0u; offset < settings._sample_count; ++offset)
        {
            CpuPathContext context = MakeContext(scene_access, settings);
            context._receiver = receiver;
            context._receiver_pending = true;
            context._surface_irradiance = true;
            RandomState random_state = InitSampleSeed(stable_id, settings._sample_begin + offset, settings._seed);
            float3 oriented_receiver_normal = LT_Normalize(receiver._shading_normal);
            if (LT_Dot(oriented_receiver_normal, receiver._geometric_normal) < 0.0f)
                oriented_receiver_normal = -oriented_receiver_normal;
            const LtPathIntegratorResult sample = IntegratePath(
                context, receiver._position, -oriented_receiver_normal, max_depth, random_state);
            if (!context._error.empty() || !IsFinite(sample._radiance) || !IsFinite(sample._direct_radiance) ||
                !IsFinite(sample._indirect_radiance))
            {
                result._error = context._error.empty() ? "Shared irradiance path produced a non-finite sample" : context._error;
                return result;
            }
            const float3 direct = settings._mode == ECpuPathIntegratorMode::kSingleBounceIndirect
                ? float3(0.0f, 0.0f, 0.0f) : sample._direct_radiance;
            const float3 indirect = settings._mode == ECpuPathIntegratorMode::kDirectIrradiance
                ? float3(0.0f, 0.0f, 0.0f) : sample._indirect_radiance;
            direct_sum[0] += direct.x;
            direct_sum[1] += direct.y;
            direct_sum[2] += direct.z;
            indirect_sum[0] += indirect.x;
            indirect_sum[1] += indirect.y;
            indirect_sum[2] += indirect.z;
            const float3 total = direct + indirect;
            total_sum[0] += total.x;
            total_sum[1] += total.y;
            total_sum[2] += total.z;
            result._scatter_count = sample._scatter_count;
            result._final_rng_state = random_state._seed;
        }
        result._sample_count = settings._sample_count;
        result._direct_irradiance = Average(direct_sum, result._sample_count);
        result._indirect_irradiance = Average(indirect_sum, result._sample_count);
        result._irradiance = Average(total_sum, result._sample_count);
        result._radiance = result._irradiance;
        result._sum[0] = total_sum[0];
        result._sum[1] = total_sum[1];
        result._sum[2] = total_sum[2];
        if (!IsFinite(result._irradiance))
        {
            result._error = "Surface irradiance accumulation produced a non-finite result";
            return result;
        }
        result._success = true;
        return result;
    }
}
