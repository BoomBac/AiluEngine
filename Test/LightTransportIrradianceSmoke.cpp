#include "Render/LightTransport/IrradianceIntegrator.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{
    using namespace Ailu::Render::LightTransport;

    constexpr std::array<uint, 8> kSeedSet{11u, 23u, 37u, 53u, 71u, 97u, 131u, 173u};
    constexpr std::array<uint, 4> kSppSet{64u, 256u, 4096u, 16384u};
    constexpr uint kReceiverStableId = 0x1839a5u;
    constexpr float kAbsoluteTolerance = 2.0e-4f;
    constexpr float kRelativeTolerance = 2.0e-2f;

    struct CheckState
    {
        uint _checks = 0u;
        uint _failures = 0u;
        std::vector<std::string> _messages;
    };

    struct Statistics
    {
        std::array<double, 3> _mean{};
        std::array<double, 3> _standard_error{};
    };

    void Check(CheckState &state, bool condition, const std::string &message)
    {
        ++state._checks;
        if (condition)
            return;
        ++state._failures;
        state._messages.push_back(message);
        std::cerr << "FAIL: " << message << '\n';
    }

    bool IsFinite(const float3 &value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    bool Near(float actual, float expected, float absolute_tolerance = kAbsoluteTolerance,
              float relative_tolerance = kRelativeTolerance)
    {
        return std::isfinite(actual) &&
               std::abs(actual - expected) <= absolute_tolerance + relative_tolerance * std::abs(expected);
    }

    CpuTraceTriangle MakeTriangle(const std::array<float3, 3> &positions, const float3 &normal,
                                  uint primitive_index, uint triangle_index, uint material_index)
    {
        CpuTraceTriangle triangle;
        for (uint corner = 0u; corner < 3u; ++corner)
        {
            triangle._positions[corner] = positions[corner];
            triangle._normals[corner] = normal;
        }
        triangle._primitive_index = primitive_index;
        triangle._triangle_index = triangle_index;
        triangle._material_index = material_index;
        return triangle;
    }

    void AppendXPlane(std::vector<CpuTraceTriangle> &triangles, float x, float extent, float3 normal,
                      uint primitive_index, uint material_index)
    {
        const float3 p0(x, -extent, -extent);
        const float3 p1(x, -extent, extent);
        const float3 p2(x, extent, extent);
        const float3 p3(x, extent, -extent);
        if (normal.x >= 0.0f)
        {
            triangles.push_back(MakeTriangle({p0, p3, p2}, normal, primitive_index, 0u, material_index));
            triangles.push_back(MakeTriangle({p0, p2, p1}, normal, primitive_index, 1u, material_index));
        }
        else
        {
            triangles.push_back(MakeTriangle({p0, p2, p3}, normal, primitive_index, 0u, material_index));
            triangles.push_back(MakeTriangle({p0, p1, p2}, normal, primitive_index, 1u, material_index));
        }
    }

    CpuTraceScene BuildScene(const std::vector<CpuTraceTriangle> &triangles,
                             const std::vector<CpuTraceMaterial> &materials,
                             const std::vector<CpuTraceLight> &lights)
    {
        CpuTraceScene scene;
        Ailu::String error;
        if (!scene.Build({triangles, materials, lights, 0x4d335f534e415053ull}, error))
            throw std::runtime_error("CpuTraceScene::Build failed: " + error);
        return scene;
    }

    CpuTransportSceneAccess BuildAccess(const CpuTraceScene &scene, float3 environment, bool environment_enabled)
    {
        CpuTransportSceneAccess access;
        Ailu::String error;
        if (!BuildCpuTransportSceneAccess(scene, environment, environment_enabled, access, error))
            throw std::runtime_error("BuildCpuTransportSceneAccess failed: " + error);
        return access;
    }

    CpuIrradianceReceiver MakeReceiver(float3 position, float3 normal, uint material_index)
    {
        CpuIrradianceReceiver receiver;
        receiver._position = position;
        receiver._geometric_normal = normal;
        receiver._shading_normal = normal;
        receiver._material_index = material_index;
        return receiver;
    }

    CpuIrradianceSettings MakeSettings(uint seed, uint sample_begin, uint sample_count, bool environment_nee = true)
    {
        CpuIrradianceSettings settings;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._seed = seed;
        settings._sample_begin = sample_begin;
        settings._sample_count = sample_count;
        settings._max_distance = 100000.0f;
        settings._ray_offset = 1e-4f;
        settings._environment_nee = environment_nee;
        return settings;
    }

    float3 ExpectedPanelIrradiance(float3 albedo, float3 incident_radiance)
    {
        return albedo * incident_radiance * 3.14159265358979323846f;
    }

    CpuTraceMaterial MakeMaterial(float3 albedo, float3 emission = float3(0.0f, 0.0f, 0.0f),
                                  float roughness = 0.5f, float metallic = 0.0f)
    {
        CpuTraceMaterial material;
        material._albedo = albedo;
        material._emission = emission;
        material._roughness = roughness;
        material._metallic = metallic;
        return material;
    }

    Statistics Measure(const std::vector<float3> &samples)
    {
        if (samples.size() < 2u)
            throw std::runtime_error("statistics require at least two independent seeds");
        Statistics result;
        for (const auto &sample : samples)
        {
            if (!IsFinite(sample))
                throw std::runtime_error("statistical sample contains a non-finite value");
            result._mean[0] += sample.x;
            result._mean[1] += sample.y;
            result._mean[2] += sample.z;
        }
        const double inverse_count = 1.0 / static_cast<double>(samples.size());
        for (double &mean : result._mean)
            mean *= inverse_count;
        for (const auto &sample : samples)
        {
            const std::array<double, 3> difference{sample.x - result._mean[0], sample.y - result._mean[1],
                                                   sample.z - result._mean[2]};
            for (uint channel = 0u; channel < 3u; ++channel)
                result._standard_error[channel] += difference[channel] * difference[channel];
        }
        for (double &standard_error : result._standard_error)
        {
            const double variance = standard_error / static_cast<double>(samples.size() - 1u);
            standard_error = std::sqrt(variance / static_cast<double>(samples.size()));
        }
        return result;
    }

    bool WithinPreRegisteredTolerance(double actual_mean, double reference_mean, double standard_error)
    {
        const double absolute_relative = kAbsoluteTolerance + kRelativeTolerance * std::abs(reference_mean);
        return std::abs(actual_mean - reference_mean) <= std::max(absolute_relative, 3.0 * standard_error);
    }

    float Channel(const float3 &value, uint channel)
    {
        return channel == 0u ? value.x : channel == 1u ? value.y : value.z;
    }

    uint NextOracleRandom(uint &state)
    {
        state ^= state << 13u;
        state ^= state >> 17u;
        state ^= state << 5u;
        return state;
    }

    double OracleUnit(uint &state)
    {
        return (static_cast<double>(NextOracleRandom(state)) + 0.5) / 4294967296.0;
    }

    float3 IntegrateRectangleOneTechniqueOracle(const CpuTransportSceneAccess &access, float3 receiver_position,
                                               float3 receiver_normal, float3 albedo, float3 light_position,
                                               float3 shape_u, float3 shape_v, float3 light_normal, float3 emission,
                                               uint seed, uint sample_count)
    {
        std::array<double, 3> sum{};
        uint state = seed == 0u ? 0x9e3779b9u : seed;
        constexpr double kPi = 3.14159265358979323846;
        const float3 area_vector = LT_Cross(shape_u, shape_v);
        const double area = std::sqrt(static_cast<double>(LT_Dot(area_vector, area_vector)));
        for (uint sample_index = 0u; sample_index < sample_count; ++sample_index)
        {
            const double radius = std::sqrt(OracleUnit(state));
            const double phi = 2.0 * kPi * OracleUnit(state);
            const double local_x = radius * std::cos(phi);
            const double local_y = radius * std::sin(phi);
            const double local_z = std::sqrt(std::max(0.0, 1.0 - radius * radius));
            const float3 tangent(0.0f, 1.0f, 0.0f);
            const float3 bitangent(0.0f, 0.0f, -1.0f);
            const float3 direction = receiver_normal * static_cast<float>(local_z) + tangent * static_cast<float>(local_x) +
                                   bitangent * static_cast<float>(local_y);
            CpuTraceRay primary_ray;
            primary_ray._origin = receiver_position;
            primary_ray._direction = direction;
            primary_ray._t_min = 1.0e-5f;
            primary_ray._t_max = 10000.0f;
            const CpuTransportPathHit primary_hit = TraceClosest(access, primary_ray);
            if (primary_hit._type != CpuTransportHitType::kSurface)
                continue;

            const double light_u = OracleUnit(state) - 0.5;
            const double light_v = OracleUnit(state) - 0.5;
            const float3 sampled_light = light_position + shape_u * static_cast<float>(light_u) + shape_v * static_cast<float>(light_v);
            const float3 to_light = sampled_light - primary_hit._surface._world_position;
            const double distance_squared = LT_Dot(to_light, to_light);
            const float3 wi = to_light / static_cast<float>(std::sqrt(distance_squared));
            const double surface_cosine = std::max(0.0, static_cast<double>(LT_Dot(primary_hit._surface._shading_normal, wi)));
            const double light_cosine = std::max(0.0, static_cast<double>(LT_Dot(light_normal, -wi)));
            if (surface_cosine == 0.0 || light_cosine == 0.0 ||
                IsOccluded(access, primary_hit._surface._world_position + wi * 1.0e-4f, wi,
                           static_cast<float>(std::sqrt(distance_squared)) - 2.0e-4f))
                continue;
            const double geometry = area * surface_cosine * light_cosine / distance_squared;
            const std::array<double, 3> contribution{
                static_cast<double>(albedo.x) * emission.x * geometry,
                static_cast<double>(albedo.y) * emission.y * geometry,
                static_cast<double>(albedo.z) * emission.z * geometry};
            for (uint channel = 0u; channel < 3u; ++channel)
                sum[channel] += contribution[channel];
        }
        const double inverse_count = 1.0 / static_cast<double>(sample_count);
        return float3(static_cast<float>(sum[0] * inverse_count), static_cast<float>(sum[1] * inverse_count),
                    static_cast<float>(sum[2] * inverse_count));
    }

    struct ConvergenceRecord
    {
        uint _sample_count = 0u;
        bool _environment_nee = false;
        Statistics _statistics;
        float3 _reference = float3(0.0f, 0.0f, 0.0f);
        bool _passed = false;
    };

    void TestConstantAndZeroOracle(CheckState &checks)
    {
        const auto receiver = MakeReceiver(float3(3.0f, -2.0f, 1.0f), float3(0.0f, 0.0f, 1.0f), 0u);
        const float3 incident(0.25f, 1.5f, 4.0f);
        for (const uint sample_count : {1u, 7u, 64u, 4096u})
        {
            const auto settings = MakeSettings(0x923u, 43u, sample_count);
            const auto result = IntegrateHemisphereConstantEnvironment(receiver, incident, kReceiverStableId, settings);
            const float3 expected = incident * 3.14159265358979323846f;
            Check(checks, result._success && result._sample_count == sample_count,
                  "constant hemisphere fixture succeeds and reports its actual sample count");
            Check(checks, IsFinite(result._irradiance) && Near(result._irradiance.x, expected.x, 2e-5f, 2e-6f) &&
                              Near(result._irradiance.y, expected.y, 2e-5f, 2e-6f) &&
                              Near(result._irradiance.z, expected.z, 2e-5f, 2e-6f),
                  "constant incident radiance integrates to pi times radiance without albedo");
        }

        auto invalid_settings = MakeSettings(17u, 0u, 0u);
        const auto invalid = IntegrateHemisphereConstantEnvironment(receiver, incident, kReceiverStableId, invalid_settings);
        Check(checks, !invalid._success && !invalid._error.empty(), "zero sample count is rejected with an explicit error");

        const auto empty_scene = BuildScene({}, {MakeMaterial(float3(0.7f, 0.3f, 0.1f))}, {});
        const auto empty_access = BuildAccess(empty_scene, incident, true);
        const auto indirect = IntegrateSingleBounceIndirect(empty_access, receiver, kReceiverStableId, MakeSettings(19u, 0u, 512u));
        Check(checks, indirect._success && indirect._sample_count == 512u && indirect._irradiance == float3(0.0f, 0.0f, 0.0f),
              "an unoccluded receiver sees nonzero environment as a direct miss, which pure single-bounce indirect excludes");

        CpuTraceLight point;
        point._id = 4u;
        point._type = CpuTraceLightType::kPoint;
        point._position = float3(1.0f, 0.0f, 0.0f);
        point._radiance = float3(20.0f, 10.0f, 5.0f);
        point._radius_or_sun_angle = 0.0f;
        const auto direct_only_scene = BuildScene({}, {MakeMaterial(float3(1.0f, 1.0f, 1.0f))}, {point});
        const auto direct_only_access = BuildAccess(direct_only_scene, float3(0.0f, 0.0f, 0.0f), false);
        const auto direct_miss = IntegrateSingleBounceIndirect(direct_only_access, receiver, kReceiverStableId,
                                                               MakeSettings(19u, 0u, 512u));
        Check(checks, direct_miss._success && direct_miss._irradiance == float3(0.0f, 0.0f, 0.0f),
              "visible point light only along an initial miss remains outside the indirect partition");
    }

    struct PanelFixture
    {
        CpuTraceScene _scene;
        CpuIrradianceReceiver _receiver;
        float3 _reference = float3(0.0f, 0.0f, 0.0f);
        float3 _environment = float3(0.0f, 0.0f, 0.0f);
        bool _environment_enabled = false;

        CpuTransportSceneAccess MakeAccess() const { return BuildAccess(_scene, _environment, _environment_enabled); }
    };

    PanelFixture MakeEnvironmentBounceFixture(float3 environment)
    {
        constexpr float kExtent = 10000.0f;
        const float3 albedo(0.8f, 0.25f, 0.1f);
        std::vector<CpuTraceTriangle> triangles;
        AppendXPlane(triangles, 1.0f, kExtent, float3(1.0f, 0.0f, 0.0f), 1u, 0u);
        PanelFixture fixture;
        fixture._scene = BuildScene(triangles, {MakeMaterial(albedo), MakeMaterial(float3(0.1f, 0.9f, 0.3f))}, {});
        fixture._environment = environment;
        fixture._environment_enabled = true;
        fixture._receiver = MakeReceiver(float3(0.0f, 0.0f, 0.0f), float3(1.0f, 0.0f, 0.0f), 0u);
        fixture._reference = ExpectedPanelIrradiance(albedo, environment);
        return fixture;
    }

    PanelFixture MakeTerminalEmitterFixture(float3 emission)
    {
        constexpr float kExtent = 10000.0f;
        const float3 albedo(0.65f, 0.35f, 0.2f);
        std::vector<CpuTraceTriangle> triangles;
        AppendXPlane(triangles, 1.0f, kExtent, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        AppendXPlane(triangles, -1.0f, kExtent, float3(1.0f, 0.0f, 0.0f), 2u, 1u);
        PanelFixture fixture;
        fixture._scene = BuildScene(triangles, {MakeMaterial(albedo), MakeMaterial(float3(0.0f, 0.0f, 0.0f), emission)}, {});
        fixture._receiver = MakeReceiver(float3(0.0f, 0.0f, 0.0f), float3(1.0f, 0.0f, 0.0f), 0u);
        fixture._reference = ExpectedPanelIrradiance(albedo, emission);
        return fixture;
    }

    PanelFixture MakeInitialEmitterFixture(float3 environment, float3 emission)
    {
        constexpr float kExtent = 10000.0f;
        const float3 albedo(0.4f, 0.7f, 0.2f);
        std::vector<CpuTraceTriangle> triangles;
        AppendXPlane(triangles, 1.0f, kExtent, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        PanelFixture fixture;
        fixture._scene = BuildScene(triangles, {MakeMaterial(albedo, emission)}, {});
        fixture._environment = environment;
        fixture._environment_enabled = true;
        fixture._receiver = MakeReceiver(float3(2.0f, 0.0f, 0.0f), float3(-1.0f, 0.0f, 0.0f), 0u);
        fixture._reference = ExpectedPanelIrradiance(albedo, environment);
        return fixture;
    }

    std::vector<float3> IntegrateSeeds(const CpuTransportSceneAccess &access, const CpuIrradianceReceiver &receiver,
                                     uint sample_count, bool environment_nee)
    {
        std::vector<float3> values;
        values.reserve(kSeedSet.size());
        for (const uint seed : kSeedSet)
        {
            const auto result = IntegrateSingleBounceIndirect(access, receiver, kReceiverStableId,
                                                              MakeSettings(seed, 0u, sample_count, environment_nee));
            if (!result._success || result._sample_count != sample_count || !IsFinite(result._irradiance))
                throw std::runtime_error("single-bounce convergence call failed: " + result._error);
            values.push_back(result._irradiance);
        }
        return values;
    }

    void WriteConvergenceCsv(const std::filesystem::path &path, const std::vector<ConvergenceRecord> &records)
    {
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output.good())
            throw std::runtime_error("could not write convergence report: " + path.string());
        output << "spp,environment_nee,reference_r,reference_g,reference_b,mean_r,mean_g,mean_b,se_r,se_g,se_b,passed\n";
        output << std::setprecision(12);
        for (const auto &record : records)
        {
            output << record._sample_count << ',' << (record._environment_nee ? "true" : "false") << ','
                   << record._reference.x << ',' << record._reference.y << ',' << record._reference.z << ','
                   << record._statistics._mean[0] << ',' << record._statistics._mean[1] << ',' << record._statistics._mean[2] << ','
                   << record._statistics._standard_error[0] << ',' << record._statistics._standard_error[1] << ','
                   << record._statistics._standard_error[2] << ',' << (record._passed ? "true" : "false") << '\n';
        }
        if (!output.good())
            throw std::runtime_error("failed writing convergence report");
    }

    void TestReproducibilityAndBatching(CheckState &checks, const PanelFixture &fixture)
    {
        const auto settings = MakeSettings(0xabad1deau, 128u, 4096u);
        const auto access = fixture.MakeAccess();
        const auto whole = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, settings);
        const auto repeated = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, settings);
        Check(checks, whole._success && repeated._success && whole._sample_count == settings._sample_count &&
                          whole._sum[0] == repeated._sum[0] && whole._sum[1] == repeated._sum[1] && whole._sum[2] == repeated._sum[2],
              "identical stable ID/seed/sample range/snapshot reproduces identical double sums");

        CpuIrradianceSettings first_settings = settings;
        CpuIrradianceSettings second_settings = settings;
        first_settings._sample_begin = settings._sample_begin;
        first_settings._sample_count = settings._sample_count / 2u;
        second_settings._sample_begin = settings._sample_begin + first_settings._sample_count;
        second_settings._sample_count = settings._sample_count - first_settings._sample_count;
        const auto first = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, first_settings);
        const auto second = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, second_settings);
        Check(checks, whole._success && first._success && second._success && first._sample_count + second._sample_count == whole._sample_count,
              "batched integration maintains and adds the exact sample count");
        if (whole._success && first._success && second._success)
        {
            const float3 batch_mean(static_cast<float>((first._sum[0] + second._sum[0]) / whole._sample_count),
                                  static_cast<float>((first._sum[1] + second._sum[1]) / whole._sample_count),
                                  static_cast<float>((first._sum[2] + second._sum[2]) / whole._sample_count));
            Check(checks, std::abs(batch_mean.x - whole._irradiance.x) <= 1e-12f &&
                              std::abs(batch_mean.y - whole._irradiance.y) <= 1e-12f &&
                              std::abs(batch_mean.z - whole._irradiance.z) <= 1e-12f,
                  "one-shot and adjacent sample-index batches have equivalent means");
        }

        const auto no_samples = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, MakeSettings(1u, 0u, 0u));
        Check(checks, !no_samples._success && !no_samples._error.empty(), "zero transport sample count is rejected");
    }

    void TestEnvironmentScatterAndConvergence(CheckState &checks, std::vector<ConvergenceRecord> &records)
    {
        const float3 environment(0.5f, 1.0f, 2.0f);
        const auto fixture = MakeEnvironmentBounceFixture(environment);
        const auto different_receiver = MakeReceiver(fixture._receiver._position, fixture._receiver._geometric_normal, 1u);
        const auto settings = MakeSettings(31u, 0u, 8192u, true);
        const auto access = fixture.MakeAccess();
        const auto indirect = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, settings);
        const auto other_albedo = IntegrateSingleBounceIndirect(access, different_receiver, kReceiverStableId, settings);
        Check(checks, indirect._success && other_albedo._success && indirect._sum[0] == other_albedo._sum[0] &&
                          indirect._sum[1] == other_albedo._sum[1] && indirect._sum[2] == other_albedo._sum[2],
              "same receiver point with a different receiver material index/albedo returns the same stored irradiance");

        for (const uint sample_count : kSppSet)
        {
            for (const bool environment_nee : {false, true})
            {
                const auto samples = IntegrateSeeds(access, fixture._receiver, sample_count, environment_nee);
                const Statistics statistics = Measure(samples);
                bool passed = true;
                for (uint channel = 0u; channel < 3u; ++channel)
                    passed = passed && WithinPreRegisteredTolerance(statistics._mean[channel],
                                                                    Channel(fixture._reference, channel),
                                                                    statistics._standard_error[channel]);
                records.push_back({sample_count, environment_nee, statistics, fixture._reference, passed});
                Check(checks, passed, "red Lambert wall with constant environment converges to pi * albedo * environment; env_nee=" +
                                         std::string(environment_nee ? "true" : "false") + " spp=" + std::to_string(sample_count));
            }
        }

        const auto no_environment_fixture = MakeEnvironmentBounceFixture(float3(0.0f, 0.0f, 0.0f));
        const auto no_environment_access = no_environment_fixture.MakeAccess();
        const auto zero = IntegrateSingleBounceIndirect(no_environment_access, no_environment_fixture._receiver,
                                                        kReceiverStableId, MakeSettings(77u, 0u, 1024u));
        Check(checks, zero._success && zero._irradiance == float3(0.0f, 0.0f, 0.0f),
              "zero environment and no light field produce zero irradiance");

        TestReproducibilityAndBatching(checks, fixture);
    }

    void TestInputValidationOcclusionAndGgx(CheckState &checks)
    {
        const float3 environment(0.5f, 1.0f, 2.0f);
        auto fixture = MakeEnvironmentBounceFixture(environment);
        auto access = fixture.MakeAccess();
        auto settings = MakeSettings(43u, 0u, 256u);
        settings._max_distance = 0.5f;
        const auto distance_limited = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, settings);
        Check(checks, distance_limited._success && distance_limited._irradiance == float3(0.0f, 0.0f, 0.0f),
              "maximum path distance excludes the receiver's more distant first surface");

        auto invalid_receiver = fixture._receiver;
        invalid_receiver._position.x = std::numeric_limits<float>::quiet_NaN();
        const auto nan_result = IntegrateSingleBounceIndirect(access, invalid_receiver, kReceiverStableId, MakeSettings(7u, 0u, 8u));
        Check(checks, !nan_result._success && !nan_result._error.empty(), "NaN receiver input is rejected with an explicit failure");
        auto invalid_distance = MakeSettings(7u, 0u, 8u);
        invalid_distance._max_distance = std::numeric_limits<float>::infinity();
        const auto distance_error = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, invalid_distance);
        Check(checks, !distance_error._success && !distance_error._error.empty(), "non-finite maximum distance is rejected");
        auto invalid_profile = MakeSettings(7u, 0u, 8u);
        invalid_profile._profile = static_cast<ECpuIrradianceProfile>(99u);
        const auto profile_error = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, invalid_profile);
        Check(checks, !profile_error._success && !profile_error._error.empty(), "unknown integrator profile is rejected");

        auto ggx_settings = MakeSettings(53u, 0u, 512u);
        ggx_settings._profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
        const auto ggx = IntegrateSingleBounceIndirect(access, fixture._receiver, kReceiverStableId, ggx_settings);
        Check(checks, ggx._success && IsFinite(ggx._irradiance) &&
                          (ggx._irradiance.x > 0.0f || ggx._irradiance.y > 0.0f || ggx._irradiance.z > 0.0f),
              "supported opaque GGX profile returns finite nonzero single-surface scatter");

        std::vector<CpuTraceTriangle> directional_triangles;
        AppendXPlane(directional_triangles, 1.0f, 1000.0f, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        CpuTraceLight directional;
        directional._type = CpuTraceLightType::kDirectional;
        directional._direction = float3(-1.0f, 0.0f, 0.0f);
        directional._radiance = float3(2.0f, 1.0f, 0.5f);
        directional._radius_or_sun_angle = 0.0f;
        const auto directional_scene = BuildScene(directional_triangles, {MakeMaterial(float3(0.8f, 0.4f, 0.2f))}, {directional});
        const auto directional_access = BuildAccess(directional_scene, float3(0.0f, 0.0f, 0.0f), false);
        const auto directional_result = IntegrateSingleBounceIndirect(directional_access,
            MakeReceiver(float3(0.0f, 0.0f, 0.0f), float3(1.0f, 0.0f, 0.0f), 0u), 0x761u, MakeSettings(73u, 0u, 64u));
        Check(checks, directional_result._success && IsFinite(directional_result._irradiance) &&
                          (directional_result._irradiance.x > 0.0f || directional_result._irradiance.y > 0.0f ||
                           directional_result._irradiance.z > 0.0f),
              "true directional delta NEE contributes nonzero energy despite its infinite source distance");

        std::vector<CpuTraceTriangle> triangles;
        AppendXPlane(triangles, 1.0f, 1000.0f, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        AppendXPlane(triangles, -0.5f, 1000.0f, float3(1.0f, 0.0f, 0.0f), 2u, 1u);
        CpuTraceLight rectangle;
        rectangle._type = CpuTraceLightType::kRectangle;
        rectangle._position = float3(-1.0f, 0.0f, 0.0f);
        rectangle._shape_u = float3(0.0f, 0.0f, 4.0f);
        rectangle._shape_v = float3(0.0f, 4.0f, 0.0f);
        rectangle._radiance = float3(1.0f, 2.0f, 3.0f);
        const auto blocked_scene = BuildScene(triangles,
            {MakeMaterial(float3(0.65f, 0.35f, 0.2f)), MakeMaterial(float3(1.0f, 1.0f, 1.0f))}, {rectangle});
        const auto blocked_access = BuildAccess(blocked_scene, float3(0.0f, 0.0f, 0.0f), false);
        Check(checks, IsOccluded(blocked_access, float3(1.0f, 0.0f, 0.0f), float3(-1.0f, 0.0f, 0.0f), 1.6f),
              "intervening geometry blocks a finite-light segment");
        const auto blocked = IntegrateSingleBounceIndirect(blocked_access, MakeReceiver(float3(0.0f, 0.0f, 0.0f),
            float3(1.0f, 0.0f, 0.0f), 0u), 0x84au, MakeSettings(61u, 0u, 2048u));
        Check(checks, blocked._success && blocked._irradiance == float3(0.0f, 0.0f, 0.0f),
              "occluder suppresses both direct-light and BSDF paths to the terminal rectangle");

        CpuTransportSceneAccess stale_access = access;
        CpuTraceSceneInput replacement_input{fixture._scene.Triangles(), fixture._scene.Materials(), fixture._scene.Lights(),
                                              fixture._scene.SnapshotRevision() + 1u};
        Ailu::String error;
        Check(checks, fixture._scene.Build(replacement_input, error), "fixture can publish a replacement CPU snapshot for stale-access test");
        const auto stale = IntegrateSingleBounceIndirect(stale_access, fixture._receiver, kReceiverStableId,
                                                          MakeSettings(67u, 0u, 8u));
        Check(checks, !stale._success && !stale._error.empty(), "access built from an older snapshot is rejected");
    }

    void TestInitialEmitterReflection(CheckState &checks)
    {
        const auto no_emission = MakeInitialEmitterFixture(float3(0.25f, 0.5f, 1.0f), float3(0.0f, 0.0f, 0.0f));
        const auto emitting = MakeInitialEmitterFixture(float3(0.25f, 0.5f, 1.0f), float3(20.0f, 8.0f, 4.0f));
        const auto settings = MakeSettings(111u, 0u, 8192u);
        const auto no_emission_access = no_emission.MakeAccess();
        const auto emitting_access = emitting.MakeAccess();
        const auto reference = IntegrateSingleBounceIndirect(no_emission_access, no_emission._receiver, 0x712u, settings);
        const auto initial_emitter = IntegrateSingleBounceIndirect(emitting_access, emitting._receiver, 0x712u, settings);
        Check(checks, reference._success && initial_emitter._success && reference._irradiance.x > 0.0f &&
                          Near(reference._irradiance.x, initial_emitter._irradiance.x, 1e-6f, 1e-6f) &&
                          Near(reference._irradiance.y, initial_emitter._irradiance.y, 1e-6f, 1e-6f) &&
                          Near(reference._irradiance.z, initial_emitter._irradiance.z, 1e-6f, 1e-6f),
              "an initially emissive but scattering surface keeps reflectance while its own emission is excluded");

        const auto emitter_only = MakeInitialEmitterFixture(float3(0.0f, 0.0f, 0.0f), float3(20.0f, 8.0f, 4.0f));
        auto no_env_access = emitter_only.MakeAccess();
        const auto excluded = IntegrateSingleBounceIndirect(no_env_access, emitter_only._receiver, 0x712u, settings);
        Check(checks, excluded._success && excluded._irradiance == float3(0.0f, 0.0f, 0.0f),
              "initial direct emitter radiance is excluded from the pure indirect partition");
    }

    void TestTerminalEmitterAndRectangleMIS(CheckState &checks, const std::filesystem::path &output_root)
    {
        const float3 emission(0.5f, 1.25f, 2.0f);
        const auto fixture = MakeTerminalEmitterFixture(emission);
        const auto settings = MakeSettings(0x58f21u, 0u, 16384u);
        std::vector<CpuTransportDiagnostic> diagnostics(settings._sample_count);
        const auto fixture_access = fixture.MakeAccess();
        const auto result = IntegrateSingleBounceIndirect(fixture_access, fixture._receiver, 0x84au, settings, diagnostics);
        Check(checks, result._success && result._sample_count == settings._sample_count && IsFinite(result._irradiance),
              "finite emissive rectangle single-bounce integration returns finite irradiance");
        Check(checks, Near(result._irradiance.x, fixture._reference.x, 2e-4f, 2e-2f) &&
                          Near(result._irradiance.y, fixture._reference.y, 2e-4f, 2e-2f) &&
                          Near(result._irradiance.z, fixture._reference.z, 2e-4f, 2e-2f),
              "one-surface Lambert scatter to an almost hemispheric finite emitter matches the independent analytic one-technique integral");

        uint valid_nee_diagnostics = 0u;
        for (const auto &diagnostic : diagnostics)
        {
            if (diagnostic._light_pdf > 0.0f && std::isfinite(diagnostic._mis_weight) &&
                diagnostic._mis_weight >= 0.0f && diagnostic._mis_weight <= 1.0f)
                ++valid_nee_diagnostics;
        }
        Check(checks, valid_nee_diagnostics > 0u,
              "finite emitter paired estimator records a valid light PDF, BSDF PDF and MIS weight");

        std::vector<CpuTraceTriangle> rectangle_scene_triangles;
        AppendXPlane(rectangle_scene_triangles, 1.0f, 1000.0f, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        CpuTraceLight rectangle;
        rectangle._type = CpuTraceLightType::kRectangle;
        rectangle._position = float3(-1.0f, 0.0f, 0.0f);
        rectangle._shape_u = float3(0.0f, 0.0f, 2.0f);
        rectangle._shape_v = float3(0.0f, 2.0f, 0.0f);
        rectangle._radiance = emission;
        const auto rectangle_scene = BuildScene(rectangle_scene_triangles, {MakeMaterial(float3(0.65f, 0.35f, 0.2f))}, {rectangle});
        const auto rectangle_access = BuildAccess(rectangle_scene, float3(0.0f, 0.0f, 0.0f), false);
        std::vector<CpuTransportDiagnostic> rectangle_diagnostics(settings._sample_count);
        const auto rectangle_result = IntegrateSingleBounceIndirect(rectangle_access, MakeReceiver(float3(0.0f, 0.0f, 0.0f),
            float3(1.0f, 0.0f, 0.0f), 0u), 0x84au, settings, rectangle_diagnostics);
        uint paired_rectangle_samples = 0u, rectangle_nee_samples = 0u, rectangle_bsdf_samples = 0u;
        for (const auto &diagnostic : rectangle_diagnostics)
        {
            rectangle_nee_samples += diagnostic._nee_contribution != float3(0.0f, 0.0f, 0.0f);
            rectangle_bsdf_samples += diagnostic._secondary_hit._type == CpuTransportHitType::kAnalyticLight &&
                                      diagnostic._terminal_contribution != float3(0.0f, 0.0f, 0.0f);
            if (diagnostic._secondary_hit._type == CpuTransportHitType::kAnalyticLight && diagnostic._light_pdf > 0.0f &&
                diagnostic._bsdf_pdf > 0.0f && diagnostic._terminal_mis_weight > 0.0f &&
                diagnostic._terminal_mis_weight < 1.0f)
                ++paired_rectangle_samples;
        }
        Check(checks, rectangle_result._success && paired_rectangle_samples > 0u && rectangle_nee_samples > 0u && rectangle_bsdf_samples > 0u,
              "4x4 finite rectangle records nonzero NEE, BSDF-hit, and paired MIS samples");

        std::vector<float3> paired_seed_values, oracle_seed_values;
        paired_seed_values.reserve(kSeedSet.size());
        oracle_seed_values.reserve(kSeedSet.size());
        for (const uint seed : kSeedSet)
        {
            const auto paired = IntegrateSingleBounceIndirect(rectangle_access, MakeReceiver(float3(0.0f, 0.0f, 0.0f),
                float3(1.0f, 0.0f, 0.0f), 0u), 0x84au, MakeSettings(seed, 0u, 16384u, true));
            const float3 oracle = IntegrateRectangleOneTechniqueOracle(rectangle_access, float3(0.0f, 0.0f, 0.0f),
                float3(1.0f, 0.0f, 0.0f), float3(0.65f, 0.35f, 0.2f), rectangle._position,
                rectangle._shape_u, rectangle._shape_v, float3(1.0f, 0.0f, 0.0f), emission, seed, 1048576u);
            Check(checks, paired._success && IsFinite(paired._irradiance) && IsFinite(oracle),
                  "finite rectangle paired-MIS and independent 1,048,576-sample direct-area oracle produce finite results");
            paired_seed_values.push_back(paired._irradiance);
            oracle_seed_values.push_back(oracle);
        }
        const Statistics paired_stats = Measure(paired_seed_values);
        const Statistics oracle_stats = Measure(oracle_seed_values);
        bool oracle_match = true;
        for (uint channel = 0u; channel < 3u; ++channel)
        {
            const double combined_se = std::hypot(paired_stats._standard_error[channel], oracle_stats._standard_error[channel]);
            const double bound = std::max(kAbsoluteTolerance + kRelativeTolerance * std::abs(oracle_stats._mean[channel]),
                                          3.0 * combined_se);
            oracle_match = oracle_match && std::abs(paired_stats._mean[channel] - oracle_stats._mean[channel]) <= bound;
        }
        Check(checks, oracle_match,
              "finite rectangle paired MIS agrees with independent 8-seed 1,048,576-sample direct-area oracle at preregistered tolerance");

        std::ofstream mis_summary(output_root / "irradiance-mis-summary.json", std::ios::trunc);
        mis_summary << std::setprecision(12) << "{\n  \"spp_per_seed\": 16384,\n  \"oracle_samples_per_seed\": 1048576,\n"
                    << "  \"seed_count\": " << kSeedSet.size() << ",\n  \"paired_path_counts\": {\"nee_contribution\": "
                    << rectangle_nee_samples << ", \"bsdf_emitter_hit\": " << rectangle_bsdf_samples
                    << ", \"paired_mis\": " << paired_rectangle_samples << "},\n  \"channels\": [\n";
        for (uint channel = 0u; channel < 3u; ++channel)
        {
            const double error = paired_stats._mean[channel] - oracle_stats._mean[channel];
            mis_summary << "    {\"channel\": " << channel << ", \"paired_mean\": " << paired_stats._mean[channel]
                        << ", \"paired_stderr\": " << paired_stats._standard_error[channel]
                        << ", \"oracle_mean\": " << oracle_stats._mean[channel]
                        << ", \"oracle_stderr\": " << oracle_stats._standard_error[channel]
                        << ", \"error\": " << error << ", \"passed\": "
                        << (oracle_match ? "true" : "false") << "}" << (channel == 2u ? "\n" : ",\n");
        }
        mis_summary << "  ]\n}\n";
        Check(checks, mis_summary.good(), "MIS estimate, independent oracle, standard errors, and path counts are reported");

        std::ofstream path_report(output_root / "irradiance-mis-paths.csv", std::ios::trunc);
        path_report << "sample_index,initial_hit,terminal_hit,initial_primitive,terminal_primitive,light_index,light_pmf,light_conditional_pdf,"
                       "light_pdf,bsdf_pdf,nee_mis_weight,terminal_mis_weight,nee_r,nee_g,nee_b,terminal_r,terminal_g,terminal_b,"
                       "ray0_x,ray0_y,ray0_z,ray1_x,ray1_y,ray1_z\n";
        path_report << std::setprecision(12);
        for (const auto &diagnostic : rectangle_diagnostics)
            path_report << diagnostic._sample_index << ',' << static_cast<uint>(diagnostic._initial_hit._type) << ','
                        << static_cast<uint>(diagnostic._secondary_hit._type) << ','
                        << diagnostic._initial_hit._trace_hit._primitive_index << ','
                        << diagnostic._secondary_hit._trace_hit._primitive_index << ',' << diagnostic._light_index << ','
                        << diagnostic._light_selection_pmf << ',' << diagnostic._light_conditional_pdf << ','
                        << diagnostic._light_pdf << ',' << diagnostic._bsdf_pdf << ',' << diagnostic._nee_mis_weight << ','
                        << diagnostic._terminal_mis_weight << ',' << diagnostic._nee_contribution.x << ','
                        << diagnostic._nee_contribution.y << ',' << diagnostic._nee_contribution.z << ','
                        << diagnostic._terminal_contribution.x << ',' << diagnostic._terminal_contribution.y << ','
                        << diagnostic._terminal_contribution.z << ',' << diagnostic._initial_ray._direction.x << ','
                        << diagnostic._initial_ray._direction.y << ',' << diagnostic._initial_ray._direction.z << ','
                        << diagnostic._secondary_ray._direction.x << ',' << diagnostic._secondary_ray._direction.y << ','
                        << diagnostic._secondary_ray._direction.z << '\n';
        Check(checks, path_report.good(), "per-sample MIS path diagnostics are written");

        CpuTraceLight dark_point;
        dark_point._id = 2u;
        dark_point._type = CpuTraceLightType::kPoint;
        dark_point._position = float3(-1.0f, 0.0f, 0.0f);
        dark_point._radiance = float3(0.0f, 0.0f, 0.0f);
        dark_point._radius_or_sun_angle = 0.0f;
        const auto two_light_scene = BuildScene(rectangle_scene_triangles, {MakeMaterial(float3(0.65f, 0.35f, 0.2f))},
                                                 {rectangle, dark_point});
        const auto two_light_access = BuildAccess(two_light_scene, float3(0.0f, 0.0f, 0.0f), false);
        const auto light_sample = SampleLight(two_light_access, float3(1.0f, 0.0f, 0.0f), 0.25f, float2(0.5f, 0.5f));
        Check(checks, light_sample._valid && std::abs(light_sample._selection_pmf - 0.5f) <= 1e-6f &&
                          std::abs(light_sample._pdf - light_sample._selection_pmf * light_sample._conditional_pdf) <= 1e-6f,
              "uniform two-light PMF includes zero-radiance emitters and multiplies selection PMF by conditional PDF");
        std::vector<float3> two_light_values;
        for (const uint seed : kSeedSet)
            two_light_values.push_back(IntegrateSingleBounceIndirect(two_light_access, MakeReceiver(float3(0.0f, 0.0f, 0.0f),
                float3(1.0f, 0.0f, 0.0f), 0u), 0x84au, MakeSettings(seed, 0u, 16384u, true))._irradiance);
        const Statistics two_light_stats = Measure(two_light_values);
        bool pmf_invariant = true;
        for (uint channel = 0u; channel < 3u; ++channel)
            pmf_invariant = pmf_invariant && std::abs(two_light_stats._mean[channel] - paired_stats._mean[channel]) <=
                std::max(kAbsoluteTolerance + kRelativeTolerance * std::abs(paired_stats._mean[channel]),
                         3.0 * std::hypot(two_light_stats._standard_error[channel], paired_stats._standard_error[channel]));
        Check(checks, pmf_invariant, "adding a zero-radiance light preserves finite-light energy within preregistered statistical tolerance");

        std::vector<CpuTraceTriangle> delta_triangles;
        AppendXPlane(delta_triangles, 1.0f, 10000.0f, float3(-1.0f, 0.0f, 0.0f), 1u, 0u);
        CpuTraceLight point_light;
        point_light._type = CpuTraceLightType::kPoint;
        point_light._position = float3(-1.0f, 0.0f, 0.0f);
        point_light._radiance = emission;
        point_light._radius_or_sun_angle = 0.0f;
        const auto delta_light_scene = BuildScene(delta_triangles, {MakeMaterial(float3(0.65f, 0.35f, 0.2f))}, {point_light});
        const auto delta_light_access = BuildAccess(delta_light_scene, float3(0.0f, 0.0f, 0.0f), false);
        const auto delta = IntegrateSingleBounceIndirect(delta_light_access, MakeReceiver(float3(0.0f, 0.0f, 0.0f),
            float3(1.0f, 0.0f, 0.0f), 0u), 0x84au,
                                                         MakeSettings(23u, 0u, 1024u));
        Check(checks, delta._success && IsFinite(delta._irradiance) &&
                          (delta._irradiance.x > 0.0f || delta._irradiance.y > 0.0f || delta._irradiance.z > 0.0f),
              "delta point-light NEE contributes without dividing by a continuous BSDF hit PDF");
    }

    void WriteSummary(const std::filesystem::path &path, const CheckState &checks,
                      const std::vector<ConvergenceRecord> &records)
    {
        std::ofstream output(path, std::ios::out | std::ios::trunc);
        if (!output.good())
            throw std::runtime_error("could not write irradiance summary: " + path.string());
        output << std::setprecision(12)
               << "{\n  \"checks\": " << checks._checks << ",\n  \"failures\": " << checks._failures << ",\n"
               << "  \"statistical_threshold\": {\"absolute\": " << kAbsoluteTolerance << ", \"relative\": "
               << kRelativeTolerance << ", \"combined_standard_errors\": 3},\n"
               << "  \"seed_count\": " << kSeedSet.size() << ",\n  \"sample_counts\": [64, 256, 4096, 16384],\n"
               << "  \"convergence_csv\": \"irradiance-convergence.csv\",\n  \"statistics\": [\n";
        for (size_t index = 0u; index < records.size(); ++index)
        {
            const auto &record = records[index];
            output << "    {\"spp\": " << record._sample_count << ", \"environment_nee\": "
                   << (record._environment_nee ? "true" : "false") << ", \"passed\": "
                   << (record._passed ? "true" : "false") << "}" << (index + 1u == records.size() ? "\n" : ",\n");
        }
        output << "  ]\n}\n";
        if (!output.good())
            throw std::runtime_error("failed writing irradiance summary");
    }
}

int main(int argc, char **argv)
{
    try
    {
        const std::filesystem::path output_root = argc > 1 ? argv[1] :
            std::filesystem::path("F:/AiluEngine/TestArtifacts/LightTransport_M3_20261126");
        std::filesystem::create_directories(output_root);
        CheckState checks;
        std::vector<ConvergenceRecord> convergence_records;
        TestConstantAndZeroOracle(checks);
        TestEnvironmentScatterAndConvergence(checks, convergence_records);
        TestInputValidationOcclusionAndGgx(checks);
        TestInitialEmitterReflection(checks);
        TestTerminalEmitterAndRectangleMIS(checks, output_root);
        WriteConvergenceCsv(output_root / "irradiance-convergence.csv", convergence_records);
        WriteSummary(output_root / "irradiance-summary.json", checks, convergence_records);
        std::cout << "LightTransportIrradianceSmoke checks=" << checks._checks << " failures=" << checks._failures
                  << " convergence_rows=" << convergence_records.size() << '\n';
        return checks._failures == 0u ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportIrradianceSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
