#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

#include "LightTransportDielectricCases.hlsli"
#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "Render/LightTransport/PathIntegrator.h"

namespace
{
    namespace LT = Ailu::Render::LightTransport;
    namespace Probe = LightTransportDielectricProbe;

    constexpr double kAbsoluteTolerance = 2.0e-5;
    constexpr double kRelativeTolerance = 2.0e-4;
    unsigned s_checks = 0u;
    std::array<double, 3> s_glass_mean{};
    std::array<double, 3> s_glass_expected{};
    std::array<double, 3> s_glass_standard_error{};
    double s_coverage_mean = 0.0;
    double s_coverage_standard_error = 0.0;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    bool Near(double value, double reference, double absolute = kAbsoluteTolerance, double relative = kRelativeTolerance)
    {
        return std::isfinite(value) && std::isfinite(reference) &&
               std::abs(value - reference) <= absolute + relative * std::abs(reference);
    }

    double FresnelOracle(double cos_i, double ior_i, double ior_t)
    {
        cos_i = std::clamp(std::abs(cos_i), 0.0, 1.0);
        const double eta = ior_i / ior_t;
        const double sin_t_squared = eta * eta * (1.0 - cos_i * cos_i);
        if (sin_t_squared >= 1.0)
            return 1.0;
        const double cos_t = std::sqrt(std::max(0.0, 1.0 - sin_t_squared));
        const double rs = (ior_i * cos_i - ior_t * cos_t) / (ior_i * cos_i + ior_t * cos_t);
        const double rp = (ior_t * cos_i - ior_i * cos_t) / (ior_t * cos_i + ior_i * cos_t);
        return std::clamp(0.5 * (rs * rs + rp * rp), 0.0, 1.0);
    }

    LT::Material MakeGlass(float roughness, float transmission, float ior)
    {
        LT::Material material{};
        material._albedo = LT::float3(0.8f, 0.5f, 0.25f);
        material._roughness = roughness;
        material._metallic = 0.0f;
        material._ior = ior;
        material._transmission = transmission;
        material._opacity = 1.0f;
        material._emission = LT::float3(0.0f, 0.0f, 0.0f);
        material._sigma_a = LT::float3(0.0f, 0.0f, 0.0f);
        material._is_glass = transmission > 0.0f;
        material._is_smooth_dielectric = material._is_glass && roughness <= 1.0e-3f;
        return material;
    }

    void TestFresnelAndRefraction()
    {
        const double cosines[]{1.0, std::sqrt(0.75), 0.5, 0.2, 0.0, 0.754};
        const double ior_inside[]{1.0, 1.0, 1.0, 1.0, 1.0, 1.5};
        const double ior_outside[]{1.5, 1.5, 1.5, 1.5, 1.5, 1.0};
        for (LT::uint index = 0u; index < 6u; ++index)
        {
            const double actual = LT::LtFresnelDielectric(float(cosines[index]), float(ior_inside[index]),
                                                           float(ior_outside[index]));
            Require(Near(actual, FresnelOracle(cosines[index], ior_inside[index], ior_outside[index])),
                    "shared dielectric Fresnel differs from the independent double oracle");
        }

        const double sin_i = 0.5;
        const double expected_sin_t = sin_i / 1.5;
        const LT::float3 outgoing(float(sin_i), 0.0f, float(std::sqrt(1.0 - sin_i * sin_i)));
        const LT::float3 half_vector(0.0f, 0.0f, 1.0f);
        const LT::float3 refracted = LT::LtBsdfRefract(-outgoing, half_vector, 1.0f / 1.5f);
        Require(Near(std::abs(refracted.x), expected_sin_t) && refracted.z < 0.0f,
                    "shared refraction direction differs from Snell's law");

        const LT::float3 interior_outgoing(0.98f, 0.0f, 0.19899749f);
        const LT::float3 total_internal_refraction = LT::LtBsdfRefract(-interior_outgoing, half_vector, 1.5f);
        Require(LT::LT_Dot(total_internal_refraction, total_internal_refraction) <= 1.0e-12f &&
                    Near(LT::LtFresnelDielectric(interior_outgoing.z, 1.5f, 1.0f), 1.0),
                "total internal reflection must produce zero refraction and unit Fresnel");
    }

    void TestGlassEvaluationAndSampling()
    {
        const LT::float3 normal(0.0f, 0.0f, 1.0f);
        const LT::float3 outgoing = LT::LT_Normalize(LT::float3(0.25f, 0.0f, 0.9682458366f));
        LT::Material material = MakeGlass(0.35f, 1.0f, 1.5f);
        LT::TraceContext context = LT::LtCreateTraceContext(material, true);

        for (float lobe_sample : {0.0f, 0.99f})
        {
            LT::uint lobe = LT::kLtBsdfLobeReflection;
            LT::float3 half_vector, incoming;
            const bool sampled = LT::LtSampleGlassLobeDirection(context, normal, outgoing, 0.27f, 0.41f,
                                                                 lobe_sample, lobe, half_vector, incoming);
            Require(sampled && LT::LT_Dot(incoming, incoming) > 0.99f &&
                        LT::LT_Dot(half_vector, half_vector) > 0.99f,
                    "rough glass must produce a finite normalized lobe direction and microfacet normal");
            Require((lobe == LT::kLtBsdfLobeReflection) == (LT::LT_Dot(normal, incoming) > 0.0f),
                    "rough glass reflection/refraction lobe must remain on the correct side of the surface");

            float sampled_pdf = 0.0f;
            const LT::float3 sampled_value = LT::LtEvaluateGlassBsdf(context, normal, outgoing, incoming,
                                                                    lobe, half_vector, sampled_pdf);
            LT::TraceContext replay_context = context;
            replay_context._lobe = lobe;
            replay_context._sampled_h = half_vector;
            float replay_pdf = 0.0f;
            const LT::float3 replay_value = LT::LtEvaluateBsdf(replay_context, normal, outgoing, incoming, replay_pdf);
            Require(sampled_pdf > 0.0f && Near(sampled_pdf, replay_pdf) &&
                        Near(sampled_value.x, replay_value.x) && Near(sampled_value.y, replay_value.y) &&
                        Near(sampled_value.z, replay_value.z),
                    "sampled rough glass lobe and shared BSDF evaluation disagree");
        }

        material._transmission = 0.65f;
        context = LT::LtCreateTraceContext(material, true);
        LT::uint lobe = LT::kLtBsdfLobeReflection;
        LT::float3 half_vector, incoming;
        Require(LT::LtSampleGlassLobeDirection(context, normal, outgoing, 0.27f, 0.41f, 0.99f,
                                                lobe, half_vector, incoming),
                "mixed transmission glass must sample a valid glass lobe");
        float glass_pdf = 0.0f, mixed_pdf = 0.0f;
        const LT::float3 glass_value = LT::LtEvaluateGlassBsdf(context, normal, outgoing, incoming,
                                                              lobe, half_vector, glass_pdf);
        LT::Material pure_glass = material;
        pure_glass._transmission = 1.0f;
        const LT::TraceContext pure_context = LT::LtCreateTraceContext(pure_glass, true);
        const LT::float3 pure_value = LT::LtEvaluateGlassBsdf(pure_context, normal, outgoing, incoming,
                                                             lobe, half_vector, mixed_pdf);
        Require(glass_pdf > 0.0f && mixed_pdf > 0.0f &&
                    Near(glass_value.x, 0.65 * pure_value.x) && Near(glass_value.y, 0.65 * pure_value.y) &&
                    Near(glass_value.z, 0.65 * pure_value.z),
                "transmission mixture must scale the sampled glass lobe without changing its sampled direction");

        material = MakeGlass(0.0f, 1.0f, 1.5f);
        context = LT::LtCreateTraceContext(material, true);
        const LT::float3 normal_outgoing(0.0f, 0.0f, 1.0f);
        const LT::LtDielectricBounce reflected = LT::LtSampleSmoothDielectric(context, normal, normal_outgoing, 0.1f, 0.0f);
        const LT::LtDielectricBounce transmitted = LT::LtSampleSmoothDielectric(context, normal, normal_outgoing, 0.1f, 0.99f);
        Require(reflected._valid && reflected._pdf > 0.0f && !reflected._is_transmission &&
                    transmitted._valid && transmitted._pdf > 0.0f && transmitted._is_transmission,
                "smooth dielectric must expose reflection and refraction as distinct weighted delta events");
        Require(Near(reflected._direction.z, 1.0) && transmitted._direction.z < 0.0f &&
                    Near(transmitted._throughput_weight.x, 1.0 / 2.25, 2e-5, 2e-4),
                "smooth dielectric directions and radiance eta-squared weight differ from the analytic oracle");

        const LT::float3 oblique_outgoing(0.5f, 0.0f, float(std::sqrt(0.75)));
        const LT::LtDielectricBounce oblique = LT::LtSampleSmoothDielectric(context, normal, oblique_outgoing,
                                                                             0.1f, 0.99f);
        const double expected_sin_t = 0.5 / 1.5;
        const double expected_fresnel = FresnelOracle(std::sqrt(0.75), 1.0, 1.5);
        Require(oblique._valid && oblique._is_transmission && oblique._direction.z < 0.0f &&
                    Near(std::abs(oblique._direction.x), expected_sin_t) &&
                    Near(oblique._pdf, 1.0 - expected_fresnel),
                "oblique smooth dielectric transmission must match Snell and independent Fresnel probability");

        const LT::Material internal_glass = MakeGlass(0.0f, 1.0f, 1.5f);
        const LT::TraceContext exiting_context = LT::LtCreateTraceContext(internal_glass, false);
        const LT::float3 internal_outgoing(0.98f, 0.0f, 0.19899749f);
        const LT::LtDielectricBounce tir_fallback = LT::LtSampleSmoothDielectric(
            exiting_context, normal, internal_outgoing, 0.1f, 0.99f);
        Require(tir_fallback._valid && !tir_fallback._is_transmission &&
                    Near(tir_fallback._pdf, 1.0) && tir_fallback._direction.z > 0.0f,
                "smooth dielectric total internal reflection must fall back to the reflected delta event");
    }

    void TestCoverageAndMediumMath()
    {
        const LT::float3 sigma_a(0.1f, 0.5f, 2.0f);
        const LT::float3 attenuation = LT::LtApplyMediumAbsorption(sigma_a, 1.25f);
        Require(Near(attenuation.x, std::exp(-0.125)) && Near(attenuation.y, std::exp(-0.625)) &&
                    Near(attenuation.z, std::exp(-2.5)),
                "shared Beer-Lambert attenuation differs from independent exp(-sigma*d) oracle");
        const LT::float3 zero_distance = LT::LtApplyMediumAbsorption(sigma_a, 0.0f);
        Require(Near(zero_distance.x, 1.0) && Near(zero_distance.y, 1.0) && Near(zero_distance.z, 1.0),
                "zero-length medium segment must preserve throughput");

        const LT::Material opaque = MakeGlass(0.5f, 0.0f, 1.5f);
        const LT::Material rough_glass = MakeGlass(0.25f, 1.0f, 1.5f);
        const LT::Material smooth_glass = MakeGlass(0.0f, 1.0f, 1.5f);
        Require(LT::LtHasContinuousBsdf(opaque) && LT::LtHasContinuousBsdf(rough_glass) &&
                    !LT::LtHasContinuousBsdf(smooth_glass),
                "continuous BSDF classification must distinguish rough and smooth dielectric events");

        const LT::float3 position(2.0f, -1.0f, 0.5f);
        const LT::float3 geometric_normal(0.0f, 0.0f, 1.0f);
        const LT::float3 outgoing_above(0.0f, 0.0f, 1.0f);
        const LT::float3 outgoing_below(0.0f, 0.0f, -1.0f);
        const LT::float3 above = LT::LtOffsetRayOrigin(position, geometric_normal, outgoing_above, 0.5f);
        const LT::float3 below = LT::LtOffsetRayOrigin(position, geometric_normal, outgoing_below, 0.5f);
        Require(LT::LT_Dot(above - position, geometric_normal) > 0.0f &&
                    LT::LT_Dot(below - position, geometric_normal) < 0.0f,
                "ray origin offset must select the side from the outgoing direction and geometric normal");
        const LT::float3 authored_wrong_hemisphere(0.0f, 0.0f, -1.0f);
        const LT::float3 authored_valid_tilt = LT::LT_Normalize(LT::float3(0.25f, 0.0f, 0.9682458366f));
        const LT::float3 shading_fallback = LT::LtPathShadingNormal(geometric_normal, authored_wrong_hemisphere, outgoing_above);
        const LT::float3 shading_tilt = LT::LtPathShadingNormal(geometric_normal, authored_valid_tilt, outgoing_above);
        Require(shading_fallback == geometric_normal &&
                    LT::LT_Dot(shading_tilt, outgoing_above) > 0.0f &&
                    Near(LT::LT_Dot(shading_tilt, authored_valid_tilt), 1.0),
                "shading normal fallback must keep the outgoing direction on the geometric surface hemisphere");
    }

    LT::CpuTraceTriangle MakePlane(float z, LT::uint material_index, bool normal_up, LT::uint triangle_index)
    {
        LT::CpuTraceTriangle triangle;
        triangle._positions[0] = LT::float3(-8.0f, -8.0f, z);
        triangle._positions[1] = normal_up ? LT::float3(8.0f, -8.0f, z) : LT::float3(0.0f, 8.0f, z);
        triangle._positions[2] = normal_up ? LT::float3(0.0f, 8.0f, z) : LT::float3(8.0f, -8.0f, z);
        const LT::float3 normal(0.0f, 0.0f, normal_up ? 1.0f : -1.0f);
        for (auto &vertex_normal : triangle._normals)
            vertex_normal = normal;
        triangle._material_index = material_index;
        triangle._triangle_index = triangle_index;
        return triangle;
    }

    LT::CpuTransportSceneAccess BuildStandardAccess(const LT::CpuTraceScene &scene)
    {
        LT::CpuTransportSceneOptions options;
        options._light_profile = LT::CpuTransportLightProfile::kGpuUniform;
        LT::CpuTransportSceneAccess access;
        Ailu::String error;
        Require(LT::BuildCpuTransportSceneAccess(scene, LT::float3(0.0f, 0.0f, 0.0f), false,
                                                  access, error, options),
                "standard-surface transport cache must construct from the immutable scene");
        return access;
    }

    LT::CpuPathIntegratorSettings MakePathSettings(LT::uint seed, LT::uint sample_count, LT::uint max_depth)
    {
        LT::CpuPathIntegratorSettings settings;
        settings._mode = LT::ECpuPathIntegratorMode::kPathRadiance;
        settings._profile = LT::ECpuIrradianceProfile::kStandardSurface;
        settings._seed = seed;
        settings._sample_count = sample_count;
        settings._max_scatter_depth = max_depth;
        settings._max_distance = 10.0f;
        settings._ray_offset = 1.0e-4f;
        settings._environment_nee = false;
        return settings;
    }

    struct Statistics
    {
        double _mean[3]{};
        double _standard_error[3]{};
    };

    Statistics Measure(const std::vector<LT::float3> &values)
    {
        Statistics statistics;
        for (const auto value : values)
        {
            statistics._mean[0] += value.x;
            statistics._mean[1] += value.y;
            statistics._mean[2] += value.z;
        }
        for (double &mean : statistics._mean)
            mean /= values.size();
        for (const auto value : values)
        {
            const double delta[3]{value.x - statistics._mean[0], value.y - statistics._mean[1],
                                  value.z - statistics._mean[2]};
            for (LT::uint channel = 0u; channel < 3u; ++channel)
                statistics._standard_error[channel] += delta[channel] * delta[channel];
        }
        for (double &standard_error : statistics._standard_error)
            standard_error = std::sqrt(standard_error / (values.size() * (values.size() - 1u)));
        return statistics;
    }

    void TestMediumSlabAndTerminalEmission()
    {
        std::vector<LT::CpuTraceTriangle> triangles;
        triangles.push_back(MakePlane(1.0f, 0u, true, 0u));
        triangles.push_back(MakePlane(0.8f, 0u, false, 1u));
        triangles.push_back(MakePlane(0.5f, 1u, false, 2u));
        LT::CpuTraceMaterial glass;
        glass._albedo = LT::float3(1.0f, 1.0f, 1.0f);
        glass._roughness = 0.0f;
        glass._ior = 1.5f;
        glass._transmission = 1.0f;
        glass._sigma_a = LT::float3(1.0f, 2.0f, 3.0f);
        glass._is_opaque = true;
        glass._has_transmission = true;
        LT::CpuTraceMaterial emitter;
        emitter._emission = LT::float3(1.0f, 0.5f, 0.25f);
        emitter._is_opaque = true;
        std::array<LT::CpuTraceMaterial, 2> materials{glass, emitter};

        LT::CpuTraceScene scene;
        Ailu::String error;
        LT::CpuTraceSceneInput input{triangles, materials, {}, 0x4d3643534c414255ull, {},
                                     LT::CpuTraceSceneProfile::kStandardSurface};
        Require(scene.Build(input, error), "standard-surface glass slab snapshot must build");
        const auto access = BuildStandardAccess(scene);
        LT::CpuTraceRay ray;
        ray._origin = LT::float3(0.0f, 0.0f, 2.0f);
        ray._direction = LT::float3(0.0f, 0.0f, -1.0f);
        ray._t_min = 1.0e-5f;
        ray._t_max = 4.0f;

        constexpr LT::uint kStableId = 0x6c617373u;
        constexpr LT::uint kSeed = 0x991u;
        LT::uint transmitting_sample_index = 0u;
        bool found_transmitting_seed = false;
        for (; transmitting_sample_index < 100000u; ++transmitting_sample_index)
        {
            LT::RandomState random_state = LT::InitSampleSeed(kStableId, transmitting_sample_index, kSeed);
            const float entry_lobe_u = LT::SampleUnit(random_state);
            const float entry_event_u = LT::SampleUnit(random_state);
            const float exit_lobe_u = LT::SampleUnit(random_state);
            const float exit_event_u = LT::SampleUnit(random_state);
            if (entry_lobe_u < 1.0f && exit_lobe_u < 1.0f && entry_event_u > float(FresnelOracle(1.0, 1.0, 1.5)) &&
                exit_event_u > float(FresnelOracle(1.0, 1.5, 1.0)))
            {
                found_transmitting_seed = true;
                break;
            }
        }
        Require(found_transmitting_seed, "fixed RNG search must find an entering and exiting smooth dielectric sample");
        auto settings = MakePathSettings(kSeed, 1u, 3u);
        settings._sample_begin = transmitting_sample_index;
        const auto result = LT::IntegratePathRadiance(access, ray, kStableId, settings);
        Require(result._success && result._sample_count == 1u,
                "CPU standard-surface smooth dielectric path must finish with finite samples");
        const double fresnel = FresnelOracle(1.0, 1.0, 1.5);
        const double eta_squared = 1.0 / (1.5 * 1.5);
        const double sigma[3]{1.0, 2.0, 3.0};
        const double emission[3]{1.0, 0.5, 0.25};
        bool passed = true;
        for (LT::uint channel = 0u; channel < 3u; ++channel)
        {
            const double segment_distance = 0.2 - 1.0 / 65536.0;
            const double expected = eta_squared * (1.0 / eta_squared) *
                std::exp(-sigma[channel] * segment_distance) * emission[channel];
            const double actual = channel == 0u ? result._radiance.x : channel == 1u ? result._radiance.y : result._radiance.z;
            s_glass_mean[channel] = actual;
            s_glass_expected[channel] = expected;
            s_glass_standard_error[channel] = 0.0;
            passed = passed && Near(actual, expected, 5.0e-5, 2.0e-4);
        }
        Require(passed, "smooth glass entry/exit, medium absorption and terminal-emitter energy differ from analytic slab oracle");

        LT::CpuIrradianceReceiver receiver;
        receiver._position = ray._origin;
        receiver._geometric_normal = receiver._shading_normal = LT::float3(0.0f, 0.0f, -1.0f);
        LT::CpuIrradianceSettings legacy_settings;
        legacy_settings._profile = LT::ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        legacy_settings._sample_count = 8u;
        const auto legacy = LT::IntegrateSingleBounceIndirect(access, receiver, 19u, legacy_settings);
        Require(!legacy._success && !legacy._error.empty(),
                "legacy specialized M3 integrator must reject the advanced standard-surface snapshot explicitly");

        auto single_settings = MakePathSettings(21u, 64u, 1u);
        single_settings._mode = LT::ECpuPathIntegratorMode::kSingleBounceIndirect;
        const auto single = LT::IntegrateSurfaceIrradiance(access, receiver, 19u, single_settings);
        Require(single._success && single._sample_count == single_settings._sample_count,
                "high-level shared single-bounce mode must accept a standard-surface snapshot");
    }

    void TestCoverageNullEventDepth()
    {
        std::vector<LT::CpuTraceTriangle> triangles;
        triangles.push_back(MakePlane(1.0f, 0u, true, 0u));
        triangles.push_back(MakePlane(0.5f, 1u, false, 1u));
        LT::CpuTraceMaterial coverage;
        coverage._opacity = 0.5f;
        coverage._alpha_blend = true;
        coverage._roughness = 0.0f;
        coverage._metallic = 1.0f;
        LT::CpuTraceMaterial emitter;
        emitter._emission = LT::float3(1.0f, 0.0f, 0.0f);
        std::array<LT::CpuTraceMaterial, 2> materials{coverage, emitter};
        LT::CpuTraceScene scene;
        Ailu::String error;
        LT::CpuTraceSceneInput input{triangles, materials, {}, 0x4d3643434f564552ull, {},
                                     LT::CpuTraceSceneProfile::kStandardSurface};
        Require(scene.Build(input, error), "standard-surface coverage snapshot must build");
        const auto access = BuildStandardAccess(scene);
        LT::CpuTraceRay ray;
        ray._origin = LT::float3(0.0f, 0.0f, 2.0f);
        ray._direction = LT::float3(0.0f, 0.0f, -1.0f);
        ray._t_min = 1.0e-5f;
        ray._t_max = 4.0f;

        std::vector<LT::float3> means;
        constexpr LT::uint kSeeds = 8u;
        constexpr LT::uint kSamplesPerSeed = 1024u;
        for (LT::uint seed_index = 0u; seed_index < kSeeds; ++seed_index)
        {
            const auto result = LT::IntegratePathRadiance(
                access, ray, 0x636f7665u, MakePathSettings(0x123u + seed_index * 17u, kSamplesPerSeed, 0u));
            Require(result._success && result._scatter_count == 0u,
                    "coverage null events must continue to the terminal emitter without consuming a scattering depth");
            means.push_back(result._radiance);
        }
        const Statistics measured = Measure(means);
        s_coverage_mean = measured._mean[0];
        s_coverage_standard_error = measured._standard_error[0];
        Require(std::abs(measured._mean[0] - 0.5) <= 5.0 * measured._standard_error[0] + 0.005 &&
                    measured._mean[1] == 0.0 && measured._mean[2] == 0.0,
                "coverage null-event mean must preserve expected visible emitter contribution");

        for (float opacity : {0.0f, 1.0f})
        {
            materials[0]._opacity = opacity;
            LT::CpuTraceScene endpoint_scene;
            const LT::CpuTraceSceneInput endpoint_input{triangles, materials, {},
                0x4d3643434f564552ull + LT::uint(opacity), {}, LT::CpuTraceSceneProfile::kStandardSurface};
            Require(endpoint_scene.Build(endpoint_input, error), "coverage endpoint snapshot must build");
            const auto endpoint_access = BuildStandardAccess(endpoint_scene);
            const auto endpoint_result = LT::IntegratePathRadiance(
                endpoint_access, ray, 0x636f7665u, MakePathSettings(0x67u, 8u, 0u));
            Require(endpoint_result._success &&
                        Near(endpoint_result._radiance.x, opacity == 0.0f ? 1.0 : 0.0) &&
                        endpoint_result._scatter_count == 0u,
                    "coverage opacity endpoints must respectively continue to emission or terminate with zero emission");
        }
    }

    void WriteCpuReport(const std::filesystem::path &root)
    {
        std::ofstream report(root / "dielectric-cpu.json");
        report << std::setprecision(10) << "{\n  \"passed\":true,\n  \"checks\":" << s_checks
               << ",\n  \"absolute_tolerance\":2e-5,\n  \"relative_tolerance\":2e-4,\n"
               << "  \"smooth_glass_path_mean\":[" << s_glass_mean[0] << ',' << s_glass_mean[1] << ',' << s_glass_mean[2]
               << "],\n  \"smooth_glass_path_reference\":[" << s_glass_expected[0] << ',' << s_glass_expected[1] << ','
               << s_glass_expected[2] << "],\n  \"smooth_glass_path_standard_error\":[" << s_glass_standard_error[0]
               << ',' << s_glass_standard_error[1] << ',' << s_glass_standard_error[2] << "],\n"
               << "  \"coverage_visible_mean\":" << s_coverage_mean
               << ",\n  \"coverage_visible_standard_error\":" << s_coverage_standard_error << ",\n"
               << "  \"scope\":\"shared dielectric CPU values checked against independent double analytic Fresnel, Snell and Beer-Lambert oracles\"\n}\n";
        if (!report.good())
            throw std::runtime_error("could not write dielectric CPU report");
    }
}

int main(int argc, char **argv)
{
    try
    {
        const std::filesystem::path root = argc > 1 ? argv[1] :
            "F:/AiluEngine/TestArtifacts/LightTransport_M6C_20261127_01/dielectric-cpu";
        if (!root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/"))
            throw std::runtime_error("dielectric CPU artifacts must be under F:/AiluEngine/TestArtifacts/");
        std::filesystem::create_directories(root);

        TestFresnelAndRefraction();
        TestGlassEvaluationAndSampling();
        TestCoverageAndMediumMath();
        TestMediumSlabAndTerminalEmission();
        TestCoverageNullEventDepth();

        WriteCpuReport(root);
        std::cout << "LightTransportDielectricSmoke PASS checks=" << s_checks << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportDielectricSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
