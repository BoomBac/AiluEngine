#include "Render/LightTransport/PathIntegrator.h"

#include "../../../Res/Shaders/hlsl/light_transport/irradiance_types.hlsli"
#include "../../../Res/Shaders/hlsl/light_transport/opaque_bsdf.hlsli"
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
        UInt _ray_mask = 0xffffffffu;
        float _initial_t_min = 1e-5f;
        float _initial_t_max = 10000.0f;
        bool _surface_irradiance = false;
        bool _scattered_at_real_surface = false;
        Vec3 _previous_surface_position = Vec3(0.0f, 0.0f, 0.0f);
        std::vector<CpuTransportPathHit> _hits;
        String _error;
    };

    LtPathHit TracePathClosest(CpuPathContext &context, Vec3 origin, Vec3 direction);
    LtPathScatterStep EvaluatePathScatter(CpuPathContext &context, const LtPathHit &hit, Vec3 outgoing, UInt depth,
                                          RandomState &random_state);
    Vec3 EvaluatePathMiss(CpuPathContext &context, Vec3 throughput, Vec3 direction, float previous_pdf,
                          bool has_previous_sample);
    Vec3 OffsetPathOrigin(CpuPathContext &context, const LtPathHit &hit, Vec3 direction);
    bool ClassifyPathDirect(CpuPathContext &context, const LtPathIntegratorState &state, UInt event_kind);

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

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr UInt kSyntheticReceiverToken = std::numeric_limits<UInt>::max();

        bool IsFinite(Vec3 value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        Vec3 OrientedNormal(Vec3 geometric_normal, Vec3 shading_normal, Vec3 outgoing)
        {
            geometric_normal = LT_Normalize(geometric_normal);
            if (LT_Dot(geometric_normal, outgoing) < 0.0f)
                geometric_normal = -geometric_normal;
            shading_normal = LT_Normalize(shading_normal);
            if (LT_Dot(shading_normal, geometric_normal) < 0.0f)
                shading_normal = -shading_normal;
            return LT_Dot(shading_normal, outgoing) > 0.0f ? shading_normal : geometric_normal;
        }

        IrradianceMaterial LoadMaterial(CpuPathContext &context, UInt material_index, bool synthetic_receiver)
        {
            IrradianceMaterial result{};
            result._supported = false;
            if (synthetic_receiver)
            {
                result._albedo = Vec3(kTransportPi, kTransportPi, kTransportPi);
                result._emission = Vec3(0.0f, 0.0f, 0.0f);
                result._roughness = 1.0f;
                result._metallic = 0.0f;
                result._supported = true;
                return result;
            }
            if (context._scene_access == nullptr || context._scene_access->_scene == nullptr ||
                material_index >= context._scene_access->_scene->Materials().size())
            {
                context._error = "Path hit references a missing CPU material";
                return result;
            }
            const CpuTraceMaterial &material = context._scene_access->_scene->Materials()[material_index];
            result._albedo = material._albedo;
            result._emission = material._emission;
            result._roughness = material._roughness;
            result._metallic = material._metallic;
            result._supported = material._is_opaque && !material._has_textures && !material._has_transmission;
            if (!result._supported)
                context._error = "CPU path profile supports opaque untextured materials only";
            return result;
        }

        Vec3 EvaluateBsdf(CpuPathContext &context, const IrradianceMaterial &material, Vec3 normal, Vec3 outgoing,
                          Vec3 incoming, float &pdf, bool synthetic_receiver)
        {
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

        OpaqueBsdfSample SampleBsdf(CpuPathContext &context, const IrradianceMaterial &material, Vec3 normal,
                                    Vec3 outgoing, RandomState &random_state, bool synthetic_receiver)
        {
            if (synthetic_receiver || context._profile == ECpuIrradianceProfile::kLambertReference)
            {
                OpaqueBsdfSample result{};
                const float sample_u = SampleUnit(random_state);
                const float sample_v = SampleUnit(random_state);
                result._wi = SampleCosineHemisphere(normal, Vec2(sample_u, sample_v));
                result._h = Vec3(0.0f, 0.0f, 0.0f);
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

        bool IsBlocked(const CpuPathContext &context, Vec3 origin, const CpuTransportLightSample &light_sample)
        {
            float shadow_max = context._max_distance;
            Vec3 shadow_direction = light_sample._wi;
            if (std::isfinite(light_sample._distance))
            {
                const Vec3 to_light = light_sample._position - origin;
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

        Vec3 EvaluateDirectLighting(CpuPathContext &context, const LtPathHit &path_hit, Vec3 outgoing,
                                    const IrradianceMaterial &material, bool synthetic_receiver,
                                    RandomState &random_state)
        {
            const Vec3 normal = OrientedNormal(path_hit._geometric_normal, path_hit._shading_normal, outgoing);
            Vec3 direct_lighting(0.0f, 0.0f, 0.0f);
            if (!context._scene_access->Emitters().empty())
            {
                const float light_select_u = SampleUnit(random_state);
                const float light_shape_u = SampleUnit(random_state);
                const float light_shape_v = SampleUnit(random_state);
                const CpuTransportLightSample light_sample = SampleLight(
                    *context._scene_access, path_hit._position, light_select_u, Vec2(light_shape_u, light_shape_v));
                if (light_sample._valid && light_sample._pdf > 0.0f && LT_Dot(normal, light_sample._wi) > 0.0f)
                {
                    float bsdf_pdf = 0.0f;
                    const Vec3 bsdf = EvaluateBsdf(context, material, normal, outgoing, light_sample._wi,
                                                   bsdf_pdf, synthetic_receiver);
                    const Vec3 shadow_origin = OffsetPathOrigin(context, path_hit, light_sample._wi);
                    if (bsdf_pdf >= 0.0f && !IsBlocked(context, shadow_origin, light_sample))
                    {
                        const float mis_weight = light_sample._is_delta
                            ? 1.0f : PowerHeuristic(light_sample._pdf, bsdf_pdf);
                        direct_lighting += TransportNeeContribution(light_sample._radiance, bsdf,
                            LT_Max(LT_Dot(normal, light_sample._wi), 0.0f), light_sample._pdf, mis_weight);
                    }
                }
            }

            if (context._environment_nee)
            {
                const float environment_u = SampleUnit(random_state);
                const float environment_v = SampleUnit(random_state);
                const CpuTransportEnvironmentSample environment_sample = SampleEnvironment(
                    *context._scene_access, Vec2(environment_u, environment_v));
                if (environment_sample._valid && environment_sample._pdf > 0.0f &&
                    LT_Dot(normal, environment_sample._direction) > 0.0f)
                {
                    float bsdf_pdf = 0.0f;
                    const Vec3 bsdf = EvaluateBsdf(context, material, normal, outgoing,
                                                   environment_sample._direction, bsdf_pdf, synthetic_receiver);
                    const Vec3 shadow_origin = OffsetPathOrigin(context, path_hit, environment_sample._direction);
                    if (bsdf_pdf >= 0.0f && !IsOccluded(*context._scene_access, shadow_origin,
                                                       environment_sample._direction, context._max_distance))
                    {
                        const float mis_weight = PowerHeuristic(environment_sample._pdf, bsdf_pdf);
                        direct_lighting += TransportNeeContribution(environment_sample._radiance, bsdf,
                            LT_Max(LT_Dot(normal, environment_sample._direction), 0.0f),
                            environment_sample._pdf, mis_weight);
                    }
                }
            }
            return direct_lighting;
        }

        bool ValidateSettings(const CpuPathIntegratorSettings &settings, String &error)
        {
            if (settings._sample_count == 0u || settings._sample_begin > std::numeric_limits<UInt>::max() - settings._sample_count)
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
                settings._profile != ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter)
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

        bool ValidateScene(const CpuTransportSceneAccess &scene_access, String &error)
        {
            if (scene_access._scene == nullptr || !scene_access._scene->IsBuilt() ||
                scene_access._scene->SnapshotRevision() != scene_access._snapshot_revision)
            {
                error = "Path integration requires a current built immutable CPU transport snapshot";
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

        void Accumulate(CpuPathIntegratorResult &result, Vec3 value)
        {
            result._sum[0] += static_cast<double>(value.x);
            result._sum[1] += static_cast<double>(value.y);
            result._sum[2] += static_cast<double>(value.z);
        }

        Vec3 Average(const double sum[3], UInt sample_count)
        {
            const double inverse_count = 1.0 / static_cast<double>(sample_count);
            return Vec3(static_cast<float>(sum[0] * inverse_count), static_cast<float>(sum[1] * inverse_count),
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

    LtPathHit TracePathClosest(CpuPathContext &context, Vec3 origin, Vec3 direction)
    {
        LtPathHit result{};
        result._kind = kLtPathMiss;
        result._surface_token = 0u;
        result._light_index = 0xffffffffu;
        result._distance = context._max_distance;
        result._light_pdf = 0.0f;
        result._opacity = 1.0f;
        result._position = Vec3(0.0f, 0.0f, 0.0f);
        result._geometric_normal = Vec3(0.0f, 0.0f, 1.0f);
        result._shading_normal = Vec3(0.0f, 0.0f, 1.0f);
        result._albedo = Vec3(1.0f, 1.0f, 1.0f);
        result._radiance = Vec3(0.0f, 0.0f, 0.0f);
        result._emission = Vec3(0.0f, 0.0f, 0.0f);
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
        ray._t_min = context._first_ray_pending ? context._initial_t_min : 1e-5f;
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
        result._light_index = cpu_hit._light_index;
        if (cpu_hit._type == CpuTransportHitType::kAnalyticLight)
        {
            result._kind = kLtPathAnalyticLight;
            result._radiance = cpu_hit._radiance;
            result._light_pdf = PdfLightForHit(*context._scene_access, context._previous_surface_position, cpu_hit);
            return result;
        }

        const UInt token = static_cast<UInt>(context._hits.size());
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
            const CpuTraceMaterial &material = materials[cpu_hit._surface._material_index];
            result._albedo = material._albedo;
            result._emission = material._emission;
            result._opacity = 1.0f;
        }
        return result;
    }

    LtPathScatterStep EvaluatePathScatter(CpuPathContext &context, const LtPathHit &hit, Vec3 outgoing, UInt,
                                          RandomState &random_state)
    {
        LtPathScatterStep result{};
        result._direct_lighting = Vec3(0.0f, 0.0f, 0.0f);
        result._ray_origin = hit._position;
        result._ray_direction = Vec3(0.0f, 0.0f, 1.0f);
        result._throughput_weight = Vec3(0.0f, 0.0f, 0.0f);
        result._next_medium_sigma_a = Vec3(0.0f, 0.0f, 0.0f);
        result._bsdf_pdf = 0.0f;
        result._valid = false;
        result._carry_mis = false;
        result._is_transmission = false;
        const bool synthetic_receiver = hit._surface_token == kSyntheticReceiverToken;
        const CpuTransportPathHit *cpu_hit = nullptr;
        UInt material_index = kNoCpuTraceMaterial;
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
            material_index = surface._material_index;
        }
        else
        {
            context._error = "Path surface token is outside the immutable CPU hit table";
            return result;
        }

        const IrradianceMaterial material = LoadMaterial(context, material_index, synthetic_receiver);
        if (!material._supported)
            return result;
        const Vec3 normal = OrientedNormal(surface._geometric_normal, surface._shading_normal, outgoing);
        LtPathHit shading_hit = hit;
        shading_hit._geometric_normal = surface._geometric_normal;
        shading_hit._shading_normal = normal;
        result._direct_lighting = EvaluateDirectLighting(context, shading_hit, outgoing, material,
                                                        synthetic_receiver, random_state);
        context._previous_surface_position = surface._world_position;
        if (!synthetic_receiver)
        {
            context._scattered_at_real_surface = true;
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

    Vec3 EvaluatePathMiss(CpuPathContext &context, Vec3 throughput, Vec3 direction, float previous_pdf,
                          bool has_previous_sample)
    {
        const Vec3 environment = EvaluateEnvironment(*context._scene_access, direction);
        if (!context._environment_nee || !has_previous_sample)
            return throughput * environment;
        const float environment_pdf = PdfEnvironment(*context._scene_access, direction);
        return throughput * environment * PowerHeuristic(previous_pdf, environment_pdf);
    }

    Vec3 OffsetPathOrigin(CpuPathContext &context, const LtPathHit &hit, Vec3 direction)
    {
        const float sign = LT_Dot(hit._geometric_normal, direction) >= 0.0f ? 1.0f : -1.0f;
        return hit._position + hit._geometric_normal * (sign * context._ray_offset);
    }

    bool ClassifyPathDirect(CpuPathContext &context, const LtPathIntegratorState &state, UInt)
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
                                                   UInt stable_id, const CpuPathIntegratorSettings &settings)
    {
        CpuPathIntegratorResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateScene(scene_access, result._error) ||
            !ValidatePathRadianceRay(ray, result._error))
            return result;
        if (settings._mode != ECpuPathIntegratorMode::kPathRadiance)
        {
            result._error = "IntegratePathRadiance requires the PathRadiance mode";
            return result;
        }
        for (UInt offset = 0u; offset < settings._sample_count; ++offset)
        {
            CpuPathContext context = MakeContext(scene_access, settings);
            context._first_ray_pending = true;
            context._ray_mask = ray._mask;
            context._initial_t_min = ray._t_min;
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
            result._direct_radiance += sample._direct_radiance;
            result._indirect_radiance += sample._indirect_radiance;
            result._scatter_count = sample._scatter_count;
            result._final_rng_state = random_state._seed;
        }
        result._sample_count = settings._sample_count;
        if (!Finish(result))
            return result;
        const float inverse_count = 1.0f / static_cast<float>(settings._sample_count);
        result._direct_radiance = result._direct_radiance * inverse_count;
        result._indirect_radiance = result._indirect_radiance * inverse_count;
        return result;
    }

    CpuPathIntegratorResult IntegrateSurfaceIrradiance(const CpuTransportSceneAccess &scene_access,
                                                        const CpuIrradianceReceiver &receiver, UInt stable_id,
                                                        const CpuPathIntegratorSettings &settings)
    {
        CpuPathIntegratorResult result;
        if (!ValidateSettings(settings, result._error) || !ValidateScene(scene_access, result._error) ||
            !ValidateReceiver(receiver, result._error))
            return result;
        if (settings._mode == ECpuPathIntegratorMode::kPathRadiance)
        {
            result._error = "IntegrateSurfaceIrradiance requires an irradiance mode";
            return result;
        }
        if (settings._mode == ECpuPathIntegratorMode::kSingleBounceIndirect)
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
        UInt max_depth = 1u;
        if (settings._mode == ECpuPathIntegratorMode::kFullIrradiance)
        {
            if (settings._max_scatter_depth > std::numeric_limits<UInt>::max() - 1u)
            {
                result._error = "Irradiance scatter depth overflows uint32";
                return result;
            }
            max_depth = settings._max_scatter_depth + 1u;
        }

        double direct_sum[3]{};
        double indirect_sum[3]{};
        double total_sum[3]{};
        for (UInt offset = 0u; offset < settings._sample_count; ++offset)
        {
            CpuPathContext context = MakeContext(scene_access, settings);
            context._receiver = receiver;
            context._receiver_pending = true;
            context._surface_irradiance = true;
            RandomState random_state = InitSampleSeed(stable_id, settings._sample_begin + offset, settings._seed);
            Vec3 oriented_receiver_normal = LT_Normalize(receiver._shading_normal);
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
            const Vec3 direct = settings._mode == ECpuPathIntegratorMode::kSingleBounceIndirect
                ? Vec3(0.0f, 0.0f, 0.0f) : sample._direct_radiance;
            const Vec3 indirect = settings._mode == ECpuPathIntegratorMode::kDirectIrradiance
                ? Vec3(0.0f, 0.0f, 0.0f) : sample._indirect_radiance;
            direct_sum[0] += direct.x;
            direct_sum[1] += direct.y;
            direct_sum[2] += direct.z;
            indirect_sum[0] += indirect.x;
            indirect_sum[1] += indirect.y;
            indirect_sum[2] += indirect.z;
            const Vec3 total = direct + indirect;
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
