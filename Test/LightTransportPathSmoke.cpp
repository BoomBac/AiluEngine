#include "Render/LightTransport/PathIntegrator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using namespace Ailu::Render::LightTransport;

    constexpr uint kProbeSampleCount = 64u;
    constexpr uint kProbeSeed = 0x2468ace0u;
    constexpr uint kProbeStableId = 0x13579bdu;
    constexpr double kExactAbsoluteTolerance = 2.0e-5;
    constexpr double kExactRelativeTolerance = 2.0e-4;
    constexpr double kStatisticalAbsoluteTolerance = 2.0e-4;
    constexpr double kStatisticalRelativeTolerance = 2.0e-2;

    struct Checks
    {
        uint _count = 0u;
        uint _failures = 0u;
    };

    struct Statistics
    {
        std::array<double, 3> _mean{};
        std::array<double, 3> _standard_error{};
    };

    struct MetricRecord
    {
        std::string _name;
        std::array<double, 3> _mean{};
        std::array<double, 3> _standard_error{};
        std::array<double, 3> _reference{};
        std::array<double, 3> _absolute_error{};
        bool _passed = false;
    };

    void Check(Checks &checks, bool passed, const char *message)
    {
        ++checks._count;
        if (passed)
            return;
        ++checks._failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    bool NearExact(float value, float expected)
    {
        return std::isfinite(value) && std::abs(value - expected) <=
               kExactAbsoluteTolerance + kExactRelativeTolerance * std::abs(expected);
    }

    bool IsFinite(float3 value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    double Channel(float3 value, uint channel)
    {
        return channel == 0u ? value.x : channel == 1u ? value.y : value.z;
    }

    CpuTraceTriangle MakeTriangle(float3 a, float3 b, float3 c, uint triangle_index, uint material_index, float3 normal)
    {
        CpuTraceTriangle triangle;
        triangle._positions[0] = a;
        triangle._positions[1] = b;
        triangle._positions[2] = c;
        triangle._normals[0] = normal;
        triangle._normals[1] = normal;
        triangle._normals[2] = normal;
        triangle._primitive_index = 0u;
        triangle._triangle_index = triangle_index;
        triangle._material_index = material_index;
        return triangle;
    }

    void AppendProbePlanes(std::vector<CpuTraceTriangle> &triangles, uint material_index)
    {
        const float3 p0(-1.0f, -1.0f, 0.0f);
        const float3 p1(1.0f, -1.0f, 0.0f);
        const float3 p2(1.0f, 1.0f, 0.0f);
        const float3 p3(-1.0f, 1.0f, 0.0f);
        const float3 c0(-1.0f, -1.0f, 1.0f);
        const float3 c1(1.0f, -1.0f, 1.0f);
        const float3 c2(1.0f, 1.0f, 1.0f);
        const float3 c3(-1.0f, 1.0f, 1.0f);
        triangles.push_back(MakeTriangle(c0, c2, c1, 0u, material_index, float3(0.0f, 0.0f, -1.0f)));
        triangles.push_back(MakeTriangle(c0, c3, c2, 1u, material_index, float3(0.0f, 0.0f, -1.0f)));
        triangles.push_back(MakeTriangle(p0, p1, p2, 2u, material_index, float3(0.0f, 0.0f, 1.0f)));
        triangles.push_back(MakeTriangle(p0, p2, p3, 3u, material_index, float3(0.0f, 0.0f, 1.0f)));
    }

    CpuTraceScene BuildScene(const std::vector<CpuTraceTriangle> &triangles,
                             const std::vector<CpuTraceMaterial> &materials,
                             const std::vector<CpuTraceLight> &lights)
    {
        CpuTraceScene scene;
        Ailu::String error;
        if (!scene.Build({triangles, materials, lights, 0x4d3550415448ull}, error))
            throw std::runtime_error("CpuTraceScene::Build failed: " + error);
        return scene;
    }

    CpuTransportSceneAccess BuildAccess(const CpuTraceScene &scene, float3 environment, bool enabled)
    {
        CpuTransportSceneAccess access;
        Ailu::String error;
        if (!BuildCpuTransportSceneAccess(scene, environment, enabled, access, error))
            throw std::runtime_error("BuildCpuTransportSceneAccess failed: " + error);
        return access;
    }

    Statistics Measure(const std::vector<float3> &values)
    {
        if (values.size() < 2u)
            throw std::runtime_error("statistics require at least two seeds");
        Statistics result;
        for (const float3 value : values)
        {
            if (!IsFinite(value))
                throw std::runtime_error("statistics contain a non-finite value");
            result._mean[0] += value.x;
            result._mean[1] += value.y;
            result._mean[2] += value.z;
        }
        const double inverse_count = 1.0 / static_cast<double>(values.size());
        for (double &mean : result._mean)
            mean *= inverse_count;
        for (const float3 value : values)
        {
            const double delta[3]{value.x - result._mean[0], value.y - result._mean[1], value.z - result._mean[2]};
            for (uint channel = 0u; channel < 3u; ++channel)
                result._standard_error[channel] += delta[channel] * delta[channel];
        }
        for (double &standard_error : result._standard_error)
            standard_error = std::sqrt(standard_error / static_cast<double>(values.size() - 1u) * inverse_count);
        return result;
    }

    bool WithinStatisticalTolerance(double actual, double expected, double standard_error)
    {
        return std::abs(actual - expected) <=
               std::max(kStatisticalAbsoluteTolerance + kStatisticalRelativeTolerance * std::abs(expected),
                        3.0 * standard_error);
    }

    CpuPathIntegratorSettings MakeSettings(ECpuIrradianceProfile profile, uint seed, uint count,
                                           ECpuPathIntegratorMode mode)
    {
        CpuPathIntegratorSettings settings;
        settings._mode = mode;
        settings._profile = profile;
        settings._seed = seed;
        settings._sample_count = count;
        settings._max_scatter_depth = 2u;
        settings._max_distance = 10000.0f;
        settings._ray_offset = 1e-4f;
        settings._environment_nee = false;
        return settings;
    }

    void TestPathProbe(const std::filesystem::path &output_path, Checks &checks)
    {
        std::vector<CpuTraceTriangle> triangles;
        AppendProbePlanes(triangles, 0u);
        CpuTraceMaterial material;
        material._albedo = float3(0.7f, 0.7f, 0.7f);
        material._roughness = 0.5f;
        material._metallic = 0.0f;
        const CpuTraceScene scene = BuildScene(triangles, {material}, {});
        const CpuTransportSceneAccess access = BuildAccess(scene, float3(0.25f, 0.5f, 1.0f), true);
        CpuTraceRay ray;
        ray._origin = float3(0.05f, 0.1f, 0.5f);
        ray._direction = float3(0.0f, 0.0f, 1.0f);
        ray._t_min = 1e-5f;
        ray._t_max = 10000.0f;
        CpuTraceHit primary_hit;
        const bool has_primary_hit = scene.TraceClosest(ray, primary_hit);
        Check(checks, has_primary_hit && primary_hit._source_triangle_index == 1u &&
                      primary_hit._front_face && NearExact(primary_hit._t, 0.5f) &&
                      NearExact(primary_hit._barycentrics.x, 0.025f) && NearExact(primary_hit._barycentrics.y, 0.525f),
              "fixed path fixture has the expected primary triangle, t, face and barycentrics");

        std::ofstream output(output_path, std::ios::out | std::ios::trunc);
        if (!output.good())
            throw std::runtime_error("could not create CPU path parity JSON: " + output_path.string());
        output << std::setprecision(10) << "{\n  \"primary_hit\": {\"kind\": "
               << (has_primary_hit ? 2u : 0u) << ", \"triangle\": " << primary_hit._source_triangle_index
               << ", \"surface_token\": " << primary_hit._source_triangle_index
               << ", \"t\": " << primary_hit._t << ", \"front_face\": "
               << (primary_hit._front_face ? 1u : 0u) << ", \"barycentrics\": ["
               << primary_hit._barycentrics.x << ", " << primary_hit._barycentrics.y << "]},\n"
               << "  \"profiles\": {\n";

        uint two_scatter_samples[2]{};
        uint profile_index = 0u;
        for (const auto [profile, label] : std::array{
                 std::pair{ECpuIrradianceProfile::kLambertReference, "lambert"},
                 std::pair{ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter, "opaque_ggx"}})
        {
            output << "    \"" << label << "\": {\"samples\": [\n";
            for (uint sample_index = 0u; sample_index < kProbeSampleCount; ++sample_index)
            {
                auto settings = MakeSettings(profile, kProbeSeed, 1u, ECpuPathIntegratorMode::kPathRadiance);
                settings._sample_begin = sample_index;
                const CpuPathIntegratorResult result = IntegratePathRadiance(access, ray, kProbeStableId, settings);
                Check(checks, result._success && IsFinite(result._radiance) && IsFinite(result._direct_radiance) &&
                              IsFinite(result._indirect_radiance),
                      "fixed path sample succeeds with finite partitions");
                Check(checks, result._success && NearExact(result._radiance.x,
                              result._direct_radiance.x + result._indirect_radiance.x) &&
                              NearExact(result._radiance.y, result._direct_radiance.y + result._indirect_radiance.y) &&
                              NearExact(result._radiance.z, result._direct_radiance.z + result._indirect_radiance.z),
                      "path radiance equals its direct and indirect partitions");
                two_scatter_samples[profile_index] += result._scatter_count == 2u ? 1u : 0u;
                output << "      {\"radiance\": [" << result._radiance.x << ", " << result._radiance.y << ", "
                       << result._radiance.z << "], \"direct\": [" << result._direct_radiance.x << ", "
                       << result._direct_radiance.y << ", " << result._direct_radiance.z
                       << "], \"indirect\": [" << result._indirect_radiance.x << ", "
                       << result._indirect_radiance.y << ", " << result._indirect_radiance.z
                       << "], \"scatter_count\": " << result._scatter_count << ", \"final_rng\": "
                       << result._final_rng_state << "}"
                       << (sample_index + 1u == kProbeSampleCount ? "\n" : ",\n");
            }
            output << "    ]}" << (profile_index == 0u ? ",\n" : "\n");
            ++profile_index;
        }
        output << "  }\n}\n";
        if (!output.good())
            throw std::runtime_error("failed while writing CPU path parity JSON");
        Check(checks, two_scatter_samples[0] > 0u && two_scatter_samples[1] > 0u,
              "both shared BSDF profiles exercise a nonzero two-scatter path");

        auto replay_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, kProbeSeed, 4u,
                                            ECpuPathIntegratorMode::kPathRadiance);
        replay_settings._sample_begin = 8u;
        const CpuPathIntegratorResult replay_a = IntegratePathRadiance(access, ray, kProbeStableId, replay_settings);
        const CpuPathIntegratorResult replay_b = IntegratePathRadiance(access, ray, kProbeStableId, replay_settings);
        Check(checks, replay_a._success && replay_b._success &&
                      replay_a._radiance.x == replay_b._radiance.x && replay_a._radiance.y == replay_b._radiance.y &&
                      replay_a._radiance.z == replay_b._radiance.z &&
                      replay_a._final_rng_state == replay_b._final_rng_state,
              "fixed path seed and sample range reproduce the same radiance and RNG state");

        auto invalid_settings = replay_settings;
        invalid_settings._sample_count = 0u;
        Check(checks, !IntegratePathRadiance(access, ray, kProbeStableId, invalid_settings)._success,
              "path integration rejects an empty sample range");
        invalid_settings = replay_settings;
        invalid_settings._sample_begin = std::numeric_limits<uint>::max();
        invalid_settings._sample_count = 1u;
        Check(checks, !IntegratePathRadiance(access, ray, kProbeStableId, invalid_settings)._success,
              "path integration rejects a uint32-overflowing sample range");
        CpuTraceRay invalid_ray = ray;
        invalid_ray._direction = float3(0.0f, 0.0f, 2.0f);
        Check(checks, !IntegratePathRadiance(access, invalid_ray, kProbeStableId, replay_settings)._success,
              "path integration rejects non-normalized rays");
        invalid_ray = ray;
        invalid_ray._mask = 0u;
        Check(checks, !IntegratePathRadiance(access, invalid_ray, kProbeStableId, replay_settings)._success,
              "path integration rejects an empty ray mask");
        CpuTraceRay shortened_ray = ray;
        shortened_ray._t_max = 0.25f;
        auto miss_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, kProbeSeed, 1u,
                                          ECpuPathIntegratorMode::kPathRadiance);
        const CpuPathIntegratorResult shortened = IntegratePathRadiance(access, shortened_ray, kProbeStableId,
                                                                        miss_settings);
        Check(checks, shortened._success && shortened._scatter_count == 0u &&
                      NearExact(shortened._radiance.x, 0.25f) && NearExact(shortened._radiance.y, 0.5f) &&
                      NearExact(shortened._radiance.z, 1.0f),
              "path adapter preserves the initial finite ray t_max");
        CpuTraceRay raised_t_min_ray = ray;
        raised_t_min_ray._t_min = 0.6f;
        const CpuPathIntegratorResult raised_t_min = IntegratePathRadiance(
            access, raised_t_min_ray, kProbeStableId, miss_settings);
        Check(checks, raised_t_min._success && raised_t_min._scatter_count == 0u &&
                      NearExact(raised_t_min._radiance.x, 0.25f) &&
                      NearExact(raised_t_min._radiance.y, 0.5f) && NearExact(raised_t_min._radiance.z, 1.0f),
              "path adapter preserves the initial finite ray t_min");
    }

    CpuIrradianceReceiver MakeReceiver(float3 position, float3 normal)
    {
        CpuIrradianceReceiver receiver;
        receiver._position = position;
        receiver._geometric_normal = normal;
        receiver._shading_normal = normal;
        return receiver;
    }

    void TestDirectAndFullIrradiance(Checks &checks, std::vector<MetricRecord> &metrics)
    {
        const float3 environment(0.25f, 0.5f, 1.0f);
        const CpuTraceScene empty_scene = BuildScene({}, {}, {});
        const CpuTransportSceneAccess environment_access = BuildAccess(empty_scene, environment, true);
        const CpuIrradianceReceiver receiver = MakeReceiver(float3(0.0f, 0.0f, 0.0f), float3(0.0f, 0.0f, 1.0f));
        auto direct_off_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 37u, 64u,
                                                ECpuPathIntegratorMode::kDirectIrradiance);
        direct_off_settings._environment_nee = false;
        const CpuPathIntegratorResult direct_off = IntegrateSurfaceIrradiance(
            environment_access, receiver, 0x84au, direct_off_settings);
        Check(checks, direct_off._success && NearExact(direct_off._direct_irradiance.x, kTransportPi * environment.x) &&
                      NearExact(direct_off._direct_irradiance.y, kTransportPi * environment.y) &&
                      NearExact(direct_off._direct_irradiance.z, kTransportPi * environment.z) &&
                      NearExact(direct_off._indirect_irradiance.x, 0.0f),
              "receiver direct irradiance without environment NEE has the analytic cosine integral");

        std::vector<float3> environment_nee_values;
        for (const uint seed : std::array<uint, 8>{11u, 23u, 37u, 53u, 71u, 97u, 131u, 173u})
        {
            auto settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, seed, 4096u,
                                         ECpuPathIntegratorMode::kDirectIrradiance);
            settings._environment_nee = true;
            const CpuPathIntegratorResult result = IntegrateSurfaceIrradiance(environment_access, receiver, 0x84au, settings);
            Check(checks, result._success && IsFinite(result._direct_irradiance) &&
                          NearExact(result._indirect_irradiance.x, 0.0f),
                  "direct-only environment NEE returns finite values without indirect leakage");
            environment_nee_values.push_back(result._direct_irradiance);
        }
        const Statistics environment_stats = Measure(environment_nee_values);
        bool environment_nee_converged = true;
        for (uint channel = 0u; channel < 3u; ++channel)
            environment_nee_converged = environment_nee_converged && WithinStatisticalTolerance(
                environment_stats._mean[channel], kTransportPi * Channel(environment, channel),
                environment_stats._standard_error[channel]);
        Check(checks, environment_nee_converged,
              "receiver environment NEE and complementary cosine rays converge to analytic irradiance");
        MetricRecord environment_record;
        environment_record._name = "constant_environment_direct_nee";
        environment_record._mean = environment_stats._mean;
        environment_record._standard_error = environment_stats._standard_error;
        for (uint channel = 0u; channel < 3u; ++channel)
        {
            environment_record._reference[channel] = kTransportPi * Channel(environment, channel);
            environment_record._absolute_error[channel] =
                std::abs(environment_record._mean[channel] - environment_record._reference[channel]);
        }
        environment_record._passed = environment_nee_converged;
        metrics.push_back(environment_record);

        auto full_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 23u, 64u,
                                          ECpuPathIntegratorMode::kFullIrradiance);
        full_settings._max_scatter_depth = 0u;
        full_settings._environment_nee = false;
        const CpuPathIntegratorResult full_environment = IntegrateSurfaceIrradiance(
            environment_access, receiver, 0x84au, full_settings);
        Check(checks, full_environment._success && NearExact(full_environment._irradiance.x, direct_off._irradiance.x) &&
                      NearExact(full_environment._irradiance.y, direct_off._irradiance.y) &&
                      NearExact(full_environment._irradiance.z, direct_off._irradiance.z),
              "full irradiance with zero real-scatter budget equals direct irradiance");

        CpuTraceLight point_light;
        point_light._type = CpuTraceLightType::kPoint;
        point_light._position = float3(0.0f, 0.0f, 2.0f);
        point_light._radiance = float3(4.0f, 2.0f, 1.0f);
        point_light._radius_or_sun_angle = 0.0f;
        const CpuTraceScene point_scene = BuildScene({}, {}, {point_light});
        const CpuTransportSceneAccess point_access = BuildAccess(point_scene, float3(0.0f, 0.0f, 0.0f), false);
        auto point_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 17u, 64u,
                                           ECpuPathIntegratorMode::kDirectIrradiance);
        point_settings._environment_nee = false;
        const CpuPathIntegratorResult point_direct = IntegrateSurfaceIrradiance(point_access, receiver, 0x84au, point_settings);
        Check(checks, point_direct._success && NearExact(point_direct._direct_irradiance.x, 1.0f) &&
                      NearExact(point_direct._direct_irradiance.y, 0.5f) && NearExact(point_direct._direct_irradiance.z, 0.25f),
              "delta point-light NEE returns analytic incident irradiance without a continuous BSDF PDF");

        CpuTraceLight rectangle;
        rectangle._type = CpuTraceLightType::kRectangle;
        rectangle._position = float3(0.4f, 0.2f, 2.0f);
        rectangle._shape_u = float3(1.0f, 0.0f, 0.0f);
        rectangle._shape_v = float3(0.0f, 1.0f, 0.0f);
        rectangle._radiance = float3(2.0f, 1.0f, 0.5f);
        const CpuTraceScene rectangle_scene = BuildScene({}, {}, {rectangle});
        const CpuTransportSceneAccess rectangle_access = BuildAccess(rectangle_scene, float3(0.0f, 0.0f, 0.0f), false);
        const CpuIrradianceReceiver offset_receiver = MakeReceiver(float3(0.2f, -0.1f, 0.0f), float3(0.0f, 0.0f, 1.0f));
        std::vector<float3> rectangle_values;
        for (const uint seed : std::array<uint, 8>{11u, 23u, 37u, 53u, 71u, 97u, 131u, 173u})
        {
            auto settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, seed, 4096u,
                                         ECpuPathIntegratorMode::kDirectIrradiance);
            settings._environment_nee = false;
            const CpuPathIntegratorResult result = IntegrateSurfaceIrradiance(
                rectangle_access, offset_receiver, 0x84au, settings);
            Check(checks, result._success && IsFinite(result._direct_irradiance) &&
                          NearExact(result._indirect_irradiance.x, 0.0f),
                  "finite rectangle NEE and terminal path return finite direct-only irradiance");
            rectangle_values.push_back(result._direct_irradiance);
        }
        const Statistics rectangle_stats = Measure(rectangle_values);
        std::array<double, 3> rectangle_reference{};
        constexpr uint kAreaGridSize = 512u;
        const double cell_area = 1.0 / static_cast<double>(kAreaGridSize * kAreaGridSize);
        const double receiver_x = offset_receiver._position.x;
        const double receiver_y = offset_receiver._position.y;
        for (uint y = 0u; y < kAreaGridSize; ++y)
        {
            const double light_y = 0.2 - 0.5 + (static_cast<double>(y) + 0.5) / kAreaGridSize;
            for (uint x = 0u; x < kAreaGridSize; ++x)
            {
                const double light_x = 0.4 - 0.5 + (static_cast<double>(x) + 0.5) / kAreaGridSize;
                const double dx = light_x - receiver_x;
                const double dy = light_y - receiver_y;
                const double distance_squared = dx * dx + dy * dy + 4.0;
                const double geometry = 4.0 / (distance_squared * distance_squared);
                for (uint channel = 0u; channel < 3u; ++channel)
                    rectangle_reference[channel] += Channel(rectangle._radiance, channel) * geometry * cell_area;
            }
        }
        MetricRecord rectangle_record;
        rectangle_record._name = "finite_rectangle_direct_mis";
        rectangle_record._mean = rectangle_stats._mean;
        rectangle_record._standard_error = rectangle_stats._standard_error;
        rectangle_record._reference = rectangle_reference;
        rectangle_record._passed = true;
        for (uint channel = 0u; channel < 3u; ++channel)
        {
            rectangle_record._absolute_error[channel] =
                std::abs(rectangle_stats._mean[channel] - rectangle_reference[channel]);
            rectangle_record._passed = rectangle_record._passed && WithinStatisticalTolerance(
                rectangle_stats._mean[channel], rectangle_reference[channel], rectangle_stats._standard_error[channel]);
        }
        Check(checks, rectangle_record._passed,
              "finite rectangle NEE plus BSDF-terminal MIS agrees with independent area integration from an offset receiver");
        metrics.push_back(rectangle_record);
    }

    void TestScatterDepthAndVisibility(Checks &checks, std::vector<MetricRecord> &metrics)
    {
        std::vector<CpuTraceTriangle> cavity_triangles;
        AppendProbePlanes(cavity_triangles, 0u);
        CpuTraceMaterial material;
        material._albedo = float3(0.8f, 0.8f, 0.8f);
        material._roughness = 1.0f;
        CpuTraceLight point_light;
        point_light._type = CpuTraceLightType::kPoint;
        point_light._position = float3(0.0f, 0.0f, 0.5f);
        point_light._radiance = float3(0.25f, 0.5f, 1.0f);
        point_light._radius_or_sun_angle = 0.0f;
        const CpuTraceScene cavity_scene = BuildScene(cavity_triangles, {material}, {point_light});
        const CpuTransportSceneAccess cavity_access = BuildAccess(cavity_scene, float3(0.0f, 0.0f, 0.0f), false);
        const CpuIrradianceReceiver receiver = MakeReceiver(float3(0.0f, 0.0f, 0.25f), float3(0.0f, 0.0f, 1.0f));
        std::array<CpuPathIntegratorResult, 3> depth_results;
        for (uint real_scatter_depth = 0u; real_scatter_depth < depth_results.size(); ++real_scatter_depth)
        {
            auto settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 23u, 512u,
                                         ECpuPathIntegratorMode::kFullIrradiance);
            settings._max_scatter_depth = real_scatter_depth;
            settings._environment_nee = false;
            depth_results[real_scatter_depth] = IntegrateSurfaceIrradiance(
                cavity_access, receiver, 0x84au, settings);
            Check(checks, depth_results[real_scatter_depth]._success &&
                          IsFinite(depth_results[real_scatter_depth]._irradiance),
                  "full irradiance depth sweep returns finite samples");
        }
        Check(checks, depth_results[0]._indirect_irradiance.x == 0.0f &&
                      depth_results[0]._indirect_irradiance.y == 0.0f &&
                      depth_results[0]._indirect_irradiance.z == 0.0f,
              "zero real-scatter budget does not leak receiver direct light into indirect irradiance");
        Check(checks, depth_results[1]._indirect_irradiance.x > 0.0f &&
                      depth_results[2]._indirect_irradiance.x > depth_results[1]._indirect_irradiance.x,
              "depth sweep adds positive first-surface NEE and a second real-surface scattering contribution");

        CpuIrradianceSettings m3_settings;
        m3_settings._profile = ECpuIrradianceProfile::kLambertReference;
        m3_settings._seed = 23u;
        m3_settings._sample_begin = 0u;
        m3_settings._sample_count = 512u;
        m3_settings._max_distance = 10000.0f;
        m3_settings._ray_offset = 1e-4f;
        m3_settings._environment_nee = false;
        const CpuIrradianceResult m3_single = IntegrateSingleBounceIndirect(
            cavity_access, receiver, 0x84au, m3_settings);
        auto single_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 23u, 512u,
                                            ECpuPathIntegratorMode::kSingleBounceIndirect);
        const CpuPathIntegratorResult shared_single = IntegrateSurfaceIrradiance(
            cavity_access, receiver, 0x84au, single_settings);
        Check(checks, m3_single._success && shared_single._success &&
                      NearExact(m3_single._irradiance.x, shared_single._irradiance.x) &&
                      NearExact(m3_single._irradiance.y, shared_single._irradiance.y) &&
                      NearExact(m3_single._irradiance.z, shared_single._irradiance.z) &&
                      NearExact(shared_single._direct_irradiance.x, 0.0f),
              "SingleBounceIndirect wrapper reproduces the existing M3 shared integrator exactly");

        std::vector<float3> m3_by_seed;
        std::vector<float3> full_by_seed;
        std::vector<float3> full_minus_m3;
        for (const uint seed : std::array<uint, 8>{11u, 23u, 37u, 53u, 71u, 97u, 131u, 173u})
        {
            m3_settings._seed = seed;
            m3_settings._sample_count = 2048u;
            const CpuIrradianceResult m3 = IntegrateSingleBounceIndirect(
                cavity_access, receiver, 0x84au, m3_settings);
            auto full_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, seed, 2048u,
                                              ECpuPathIntegratorMode::kFullIrradiance);
            full_settings._max_scatter_depth = 1u;
            full_settings._environment_nee = false;
            const CpuPathIntegratorResult full = IntegrateSurfaceIrradiance(
                cavity_access, receiver, 0x84au, full_settings);
            Check(checks, m3._success && full._success,
                  "M3 and FullIrradiance statistical samples both succeed");
            m3_by_seed.push_back(m3._irradiance);
            full_by_seed.push_back(full._indirect_irradiance);
            full_minus_m3.push_back(full._indirect_irradiance - m3._irradiance);
        }
        const Statistics m3_stats = Measure(m3_by_seed);
        const Statistics full_stats = Measure(full_by_seed);
        const Statistics difference_stats = Measure(full_minus_m3);
        MetricRecord scatter_record;
        scatter_record._name = "m3_vs_full_one_scatter_indirect";
        scatter_record._mean = difference_stats._mean;
        scatter_record._standard_error = difference_stats._standard_error;
        scatter_record._reference = {0.0, 0.0, 0.0};
        scatter_record._passed = true;
        for (uint channel = 0u; channel < 3u; ++channel)
        {
            scatter_record._absolute_error[channel] = std::abs(difference_stats._mean[channel]);
            const double combined_error = std::hypot(m3_stats._standard_error[channel],
                                                       full_stats._standard_error[channel]);
            scatter_record._passed = scatter_record._passed && WithinStatisticalTolerance(
                difference_stats._mean[channel], 0.0, combined_error);
        }
        Check(checks, scatter_record._passed,
              "FullIrradiance one-scatter indirect converges to M3 SingleBounceIndirect");
        metrics.push_back(scatter_record);

        std::vector<CpuTraceTriangle> blocked_triangles;
        const float3 p0(-1.0f, -1.0f, 1.0f);
        const float3 p1(1.0f, -1.0f, 1.0f);
        const float3 p2(1.0f, 1.0f, 1.0f);
        const float3 p3(-1.0f, 1.0f, 1.0f);
        blocked_triangles.push_back(MakeTriangle(p0, p1, p2, 0u, 0u, float3(0.0f, 0.0f, -1.0f)));
        blocked_triangles.push_back(MakeTriangle(p0, p2, p3, 1u, 0u, float3(0.0f, 0.0f, -1.0f)));
        CpuTraceLight blocked_point_light = point_light;
        blocked_point_light._position = float3(0.0f, 0.0f, 2.0f);
        const CpuTraceScene blocked_scene = BuildScene(blocked_triangles, {material}, {blocked_point_light});
        const CpuTransportSceneAccess blocked_access = BuildAccess(blocked_scene, float3(0.0f, 0.0f, 0.0f), false);
        auto direct_settings = MakeSettings(ECpuIrradianceProfile::kLambertReference, 17u, 128u,
                                           ECpuPathIntegratorMode::kDirectIrradiance);
        direct_settings._environment_nee = false;
        const CpuPathIntegratorResult blocked = IntegrateSurfaceIrradiance(
            blocked_access, receiver, 0x84au, direct_settings);
        Check(checks, blocked._success && NearExact(blocked._direct_irradiance.x, 0.0f) &&
                      NearExact(blocked._direct_irradiance.y, 0.0f) && NearExact(blocked._direct_irradiance.z, 0.0f),
              "surface visibility blocks direct delta-light irradiance");
    }

    void WriteSummary(const std::filesystem::path &path, const Checks &checks,
                      const std::vector<MetricRecord> &metrics)
    {
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output.good())
            throw std::runtime_error("could not write CPU path validation summary: " + path.string());
        output << std::setprecision(12)
               << "{\n  \"checks\": " << checks._count << ",\n  \"failures\": " << checks._failures
               << ",\n  \"thresholds\": {\"exact_absolute\": " << kExactAbsoluteTolerance
               << ", \"exact_relative\": " << kExactRelativeTolerance
               << ", \"statistical_absolute\": " << kStatisticalAbsoluteTolerance
               << ", \"statistical_relative\": " << kStatisticalRelativeTolerance
               << ", \"combined_standard_errors\": 3},\n  \"measurements\": [\n";
        for (size_t index = 0u; index < metrics.size(); ++index)
        {
            const MetricRecord &metric = metrics[index];
            output << "    {\"name\": \"" << metric._name << "\", \"passed\": "
                   << (metric._passed ? "true" : "false") << ", \"mean\": ["
                   << metric._mean[0] << ", " << metric._mean[1] << ", " << metric._mean[2]
                   << "], \"standard_error\": [" << metric._standard_error[0] << ", "
                   << metric._standard_error[1] << ", " << metric._standard_error[2]
                   << "], \"reference\": [" << metric._reference[0] << ", "
                   << metric._reference[1] << ", " << metric._reference[2]
                   << "], \"absolute_error\": [" << metric._absolute_error[0] << ", "
                   << metric._absolute_error[1] << ", " << metric._absolute_error[2] << "]}"
                   << (index + 1u == metrics.size() ? "\n" : ",\n");
        }
        output << "  ]\n}\n";
        if (!output.good())
            throw std::runtime_error("failed writing CPU path validation summary");
    }
}

int main(int argc, char **argv)
{
    try
    {
        const std::filesystem::path output_root = argc > 1 ? argv[1] :
            std::filesystem::path("F:/AiluEngine/TestArtifacts/LightTransport_M5_20261126");
        std::filesystem::create_directories(output_root);
        Checks checks;
        std::vector<MetricRecord> metrics;
        TestPathProbe(output_root / "light-transport-cpu-path.json", checks);
        TestDirectAndFullIrradiance(checks, metrics);
        TestScatterDepthAndVisibility(checks, metrics);
        WriteSummary(output_root / "light-transport-cpu-validation.json", checks, metrics);
        std::cout << "LightTransportPathSmoke checks=" << checks._count << " failures=" << checks._failures << '\n';
        return checks._failures == 0u ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportPathSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
