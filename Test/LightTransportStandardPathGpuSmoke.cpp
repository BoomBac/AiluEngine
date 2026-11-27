#include "LightTransportNumericGpu.h"
#include "Render/LightTransport/CpuTraceScene.h"
#include "Render/LightTransport/CpuTransportSceneAccess.h"
#include "Render/LightTransport/PathIntegrator.h"

#include <array>
#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
    namespace GPU = LightingNumericGpu;
    namespace LT = Ailu::Render::LightTransport;

    constexpr unsigned kScenarioCount = 4u;
    constexpr unsigned kSamplesPerScenario = 64u;
    constexpr unsigned kQueryCount = kScenarioCount * kSamplesPerScenario;
    constexpr unsigned kRecordsPerQuery = 3u;
    constexpr unsigned kOutputRecordCount = kQueryCount * kRecordsPerQuery;
    constexpr LT::uint kStableId = 0x36a91u;
    constexpr LT::uint kSeed = 0x75c20u;
    constexpr LT::uint kMaximumDepth = 4u;
    constexpr double kAbsoluteTolerance = 2e-5;
    constexpr double kRelativeTolerance = 2e-4;

    std::string AdapterNameUtf8(const std::wstring &name)
    {
        const int required = WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (required <= 1)
            return {};
        std::string result(static_cast<size_t>(required), '\0');
        WideCharToMultiByte(CP_UTF8, 0, name.c_str(), -1, result.data(), required, nullptr, nullptr);
        result.pop_back();
        return result;
    }

    struct SampleRecord
    {
        std::array<float, 3> _radiance{};
        std::array<float, 3> _direct{};
        std::array<float, 3> _indirect{};
        LT::uint _scatter_count = 0u;
        LT::uint _final_rng = 0u;
        LT::uint _trace_count = 0u;
    };

    void Require(bool condition, const std::string &message)
    {
        GPU::Require(condition, message.c_str());
    }

    void AppendPlane(std::array<LT::CpuTraceTriangle, 6> &triangles, unsigned &triangle_count, float z,
                     LT::uint material_index, bool exclude_emitter, bool reverse_winding = false)
    {
        const LT::float3 positions[4] = {
            {-10.0f, -10.0f, z}, {10.0f, -10.0f, z}, {10.0f, 10.0f, z}, {-10.0f, 10.0f, z}};
        const unsigned indices[2][3] = {{0u, 1u, 2u}, {0u, 2u, 3u}};
        for (unsigned triangle_index = 0u; triangle_index < 2u; ++triangle_index)
        {
            auto &triangle = triangles[triangle_count];
            triangle._positions[0] = positions[indices[triangle_index][0]];
            triangle._positions[1] = positions[indices[triangle_index][reverse_winding ? 2u : 1u]];
            triangle._positions[2] = positions[indices[triangle_index][reverse_winding ? 1u : 2u]];
            const LT::float3 normal(0.0f, 0.0f, reverse_winding ? -1.0f : 1.0f);
            for (auto &triangle_normal : triangle._normals)
                triangle_normal = normal;
            triangle._material_index = material_index;
            triangle._primitive_index = 0u;
            triangle._submesh_index = material_index;
            triangle._triangle_index = triangle_index;
            if (exclude_emitter)
                triangle._emitter_membership = LT::CpuTraceEmitterMembership::kExcluded;
            ++triangle_count;
        }
    }

    LT::CpuTraceMaterial MakeEmitterMaterial()
    {
        LT::CpuTraceMaterial material;
        material._albedo = {1.0f, 1.0f, 1.0f};
        material._emission = {0.8f, 0.4f, 0.2f};
        material._roughness = 0.5f;
        material._metallic = 0.0f;
        material._opacity = 1.0f;
        material._ior = 1.5f;
        material._is_opaque = true;
        return material;
    }

    LT::CpuTraceScene BuildScene(unsigned scenario, Ailu::String &error)
    {
        std::array<LT::CpuTraceTriangle, 6> triangles{};
        unsigned triangle_count = 0u;
        std::array<LT::CpuTraceMaterial, 2> materials{};
        unsigned material_count = 2u;
        if (scenario == 0u)
        {
            auto &glass = materials[0];
            glass._albedo = {1.0f, 1.0f, 1.0f};
            glass._roughness = 0.0f;
            glass._metallic = 0.0f;
            glass._opacity = 1.0f;
            glass._ior = 1.5f;
            glass._transmission = 1.0f;
            glass._sigma_a = {0.2f, 0.3f, 0.4f};
            glass._has_transmission = true;
            glass._is_opaque = true;
            AppendPlane(triangles, triangle_count, 1.0f, 0u, false);
            AppendPlane(triangles, triangle_count, 0.5f, 0u, false, true);
        }
        else
        {
            auto &coverage = materials[0];
            coverage._albedo = {1.0f, 1.0f, 1.0f};
            coverage._roughness = 0.5f;
            coverage._opacity = scenario == 1u ? 0.0f : scenario == 2u ? 0.5f : 1.0f;
            coverage._ior = 1.5f;
            coverage._alpha_blend = true;
            coverage._is_opaque = false;
            AppendPlane(triangles, triangle_count, 1.0f, 0u, false);
        }
        materials[1] = MakeEmitterMaterial();
        AppendPlane(triangles, triangle_count, 0.0f, 1u, true);

        LT::CpuTraceScene scene;
        LT::CpuTraceSceneInput input;
        input._triangles = std::span<const LT::CpuTraceTriangle>(triangles.data(), triangle_count);
        input._materials = std::span<const LT::CpuTraceMaterial>(materials.data(), material_count);
        input._lights = {};
        input._snapshot_revision = 0x6c000u + scenario;
        input._profile = LT::CpuTraceSceneProfile::kStandardSurface;
        Require(scene.Build(input, error), std::string("CpuTraceScene::Build: ") + error.c_str());
        return scene;
    }

    std::array<SampleRecord, kQueryCount> IntegrateCpu()
    {
        std::array<SampleRecord, kQueryCount> records{};
        for (unsigned scenario = 0u; scenario < kScenarioCount; ++scenario)
        {
            Ailu::String error;
            auto scene = BuildScene(scenario, error);
            LT::CpuTransportSceneAccess scene_access;
            Require(LT::BuildCpuTransportSceneAccess(scene, LT::float3::kZero, false, scene_access, error),
                    std::string("BuildCpuTransportSceneAccess: ") + error.c_str());
            LT::CpuPathIntegratorSettings settings;
            settings._mode = LT::ECpuPathIntegratorMode::kPathRadiance;
            settings._profile = LT::ECpuIrradianceProfile::kStandardSurface;
            settings._seed = kSeed;
            settings._sample_count = 1u;
            settings._max_scatter_depth = scenario == 0u ? kMaximumDepth : 0u;
            settings._max_distance = 100.0f;
            settings._ray_offset = 1.0f / 65536.0f;
            settings._environment_nee = false;
            LT::CpuTraceRay ray;
            ray._origin = {0.0f, 0.0f, 2.0f};
            ray._direction = {0.0f, 0.0f, -1.0f};
            ray._t_min = 0.001f;
            ray._t_max = 100.0f;
            for (unsigned sample_index = 0u; sample_index < kSamplesPerScenario; ++sample_index)
            {
                settings._sample_begin = sample_index;
                const auto result = LT::IntegratePathRadiance(scene_access, ray, kStableId, settings);
                Require(result._success, std::string("IntegratePathRadiance: ") + result._error.c_str());
                auto &record = records[scenario * kSamplesPerScenario + sample_index];
                record._radiance = {result._radiance.x, result._radiance.y, result._radiance.z};
                record._direct = {result._direct_radiance.x, result._direct_radiance.y, result._direct_radiance.z};
                record._indirect = {result._indirect_radiance.x, result._indirect_radiance.y, result._indirect_radiance.z};
                record._scatter_count = result._scatter_count;
                record._final_rng = result._final_rng_state;
            }
        }
        return records;
    }

    void WriteRecords(const std::filesystem::path &path, const std::array<SampleRecord, kQueryCount> &records)
    {
        std::ofstream file(path);
        file << std::setprecision(10) << "scenario,sample,r,g,b,direct_r,direct_g,direct_b,indirect_r,indirect_g,indirect_b,scatter_count,rng\n";
        for (unsigned query = 0u; query < records.size(); ++query)
        {
            const auto &record = records[query];
            file << query / kSamplesPerScenario << ',' << query % kSamplesPerScenario;
            for (float component : record._radiance) file << ',' << component;
            for (float component : record._direct) file << ',' << component;
            for (float component : record._indirect) file << ',' << component;
            file << ',' << record._scatter_count << ',' << record._final_rng << '\n';
        }
        Require(file.good(), "CPU path records could not be written");
    }

    void WriteGpuRecords(const std::filesystem::path &path, const std::vector<GPU::Record> &records)
    {
        std::ofstream file(path);
        file << std::setprecision(10) << "query,record,x,y,z,w\n";
        for (unsigned query = 0u; query < kQueryCount; ++query)
            for (unsigned record_index = 0u; record_index < kRecordsPerQuery; ++record_index)
            {
                const auto &record = records[query * kRecordsPerQuery + record_index];
                file << query << ',' << record_index << ',' << record[0] << ',' << record[1] << ',' << record[2] << ',' << record[3] << '\n';
            }
        Require(file.good(), "GPU path records could not be written");
    }

    double Compare(const std::array<SampleRecord, kQueryCount> &cpu, const std::vector<GPU::Record> &gpu)
    {
        Require(gpu.size() == kOutputRecordCount, "GPU path record count differs from the registered fixture");
        double maximum_error = 0.0;
        unsigned compared_channels = 0u;
        for (unsigned query = 0u; query < kQueryCount; ++query)
        {
            const auto &expected = cpu[query];
            const auto &radiance = gpu[query * 3u + 0u];
            const auto &direct = gpu[query * 3u + 1u];
            const auto &indirect = gpu[query * 3u + 2u];
            const float expected_components[9] = {expected._radiance[0], expected._radiance[1], expected._radiance[2],
                                                  expected._direct[0], expected._direct[1], expected._direct[2],
                                                  expected._indirect[0], expected._indirect[1], expected._indirect[2]};
            const float actual_components[9] = {radiance[0], radiance[1], radiance[2], direct[0], direct[1], direct[2],
                                                indirect[0], indirect[1], indirect[2]};
            for (unsigned component = 0u; component < 9u; ++component)
            {
                const double expected_value = expected_components[component];
                const double actual_value = actual_components[component];
                const double error = std::abs(actual_value - expected_value);
                Require(std::isfinite(expected_value) && std::isfinite(actual_value) &&
                            error <= kAbsoluteTolerance + kRelativeTolerance * std::abs(expected_value),
                        "CPU/GPU standard path radiance mismatch at query " + std::to_string(query) +
                            " component " + std::to_string(component));
                maximum_error = std::max(maximum_error, error);
                ++compared_channels;
            }
            const LT::uint actual_scatter_count = std::bit_cast<LT::uint>(radiance[3]);
            const LT::uint actual_rng = std::bit_cast<LT::uint>(direct[3]);
            const LT::uint actual_trace_count = std::bit_cast<LT::uint>(indirect[3]);
            Require(actual_scatter_count == expected._scatter_count, "CPU/GPU path scatter count mismatch at query " + std::to_string(query));
            Require(actual_rng == expected._final_rng, "CPU/GPU path RNG state mismatch at query " + std::to_string(query));
            Require(actual_trace_count >= 1u, "GPU path trace fixture did not record a primary query");
        }
        return compared_channels == 0u ? 0.0 : maximum_error;
    }
}

int main(int argc, char **argv)
{
    try
    {
        Require(argc == 3, "usage: LightTransportStandardPathGpuSmoke <F:output-root> <path.dxil>");
        const std::filesystem::path root = std::filesystem::absolute(argv[1]);
        Require(root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/"),
                "standard path artifacts must be under F:/AiluEngine/TestArtifacts/");
        std::filesystem::create_directories(root);
        const auto cpu = IntegrateCpu();
        WriteRecords(root / "standard-path-cpu.csv", cpu);
        GPU::Device device;
        const auto gpu = GPU::Dispatch(device, GPU::ReadFile(argv[2]), false, kOutputRecordCount, nullptr, kQueryCount);
        WriteGpuRecords(root / "standard-path-compute.csv", gpu);
        const double maximum_error = Compare(cpu, gpu);
        const unsigned debug_errors = device.DebugErrorCount();
        Require(debug_errors == 0u, "D3D12 debug errors occurred during standard path dispatch");
        std::ofstream report(root / "standard-path-compute.json");
        report << std::setprecision(10) << "{\n"
               << "  \"passed\":true,\n  \"adapter\":\"" << AdapterNameUtf8(device.AdapterName()) << "\",\n"
               << "  \"scenarios\":4,\n  \"samples_per_scenario\":64,\n  \"queries\":" << kQueryCount << ",\n"
               << "  \"records_per_query\":3,\n  \"compared_radiance_components\":" << kQueryCount * 9u << ",\n"
               << "  \"rng_and_scatter_exact\":true,\n  \"absolute_tolerance\":2e-5,\n  \"relative_tolerance\":2e-4,\n"
               << "  \"maximum_radiance_abs_error\":" << maximum_error << ",\n"
               << "  \"dxr_status\":\"NotRun\",\n"
               << "  \"scope\":\"shared path_integrator over test-only procedural planes in Compute, "
               << "compared against CpuTraceScene StandardSurface triangles; no production GPU AS or raster image claim\"\n}\n";
        Require(report.good(), "standard path report could not be written");
        std::cout << "LightTransportStandardPathGpuSmoke PASS adapter=" << AdapterNameUtf8(device.AdapterName())
                  << " queries=" << kQueryCount << " max_abs=" << maximum_error << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportStandardPathGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
