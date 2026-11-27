#include "LightTransportLightingCases.hlsli"
#include "Render/LightTransport/CpuEnvironmentSnapshot.h"
#include "LightTransportNumericGpu.h"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>

namespace
{
    namespace GPU = LightingNumericGpu;
    namespace LT = Ailu::Render::LightTransport;

    double Compare(const std::vector<GPU::Record> &actual, const std::vector<GPU::Record> &reference,
                    double absolute_tolerance = 2e-5, double relative_tolerance = 2e-4, unsigned *failures = nullptr)
    {
        GPU::Require(actual.size() == reference.size(), "numeric record counts differ");
        double maximum = 0.0;
        for (size_t record = 0u; record < actual.size(); ++record)
        {
            for (size_t component = 0u; component < 4u; ++component)
            {
                const float expected = reference[record][component];
                const float value = actual[record][component];
                const double error = std::abs(double(value) - expected);
                if (!std::isfinite(value) || !std::isfinite(expected) || error > absolute_tolerance + relative_tolerance * std::abs(double(expected)))
                {
                    if (failures)
                        ++*failures;
                    else
                        throw std::runtime_error("numeric mismatch at record=" + std::to_string(record) + " channel=" + std::to_string(component) +
                                                 " expected=" + std::to_string(expected) + " actual=" + std::to_string(value));
                }
                maximum = std::max(maximum, error);
            }
        }
        return maximum;
    }

    void WriteRecords(const std::filesystem::path &path, const std::vector<GPU::Record> &values)
    {
        std::ofstream file(path);
        file << std::setprecision(9) << "index,x,y,z,w\n";
        for (size_t index = 0u; index < values.size(); ++index)
            file << index << ',' << values[index][0] << ',' << values[index][1] << ',' << values[index][2] << ',' << values[index][3] << '\n';
        GPU::Require(file.good(), "could not write numeric records");
    }

    GPU::CubeInput MakeCubeInput(std::array<LT::CpuTextureMip, 6> &faces, bool black = false)
    {
        GPU::CubeInput input;
        input._resolution = LightingProbe::kLightingCubeResolution;
        for (unsigned face = 0u; face < 6u; ++face)
        {
            faces[face]._width = faces[face]._height = input._resolution;
            for (unsigned y = 0u; y < input._resolution; ++y)
                for (unsigned x = 0u; x < input._resolution; ++x)
                {
                    const auto value = black ? LightingProbe::ProbeVec4(0.0f, 0.0f, 0.0f, 1.0f) : LightingProbe::LightingCubeTexel(face, x, y);
                    input._texels.push_back({value.x, value.y, value.z, value.w});
                    faces[face]._texels.push_back(value);
                }
        }
        return input;
    }

    std::vector<GPU::Record> CdfRecords(const LT::CpuEnvironmentSnapshot &environment)
    {
        std::vector<GPU::Record> result;
        const unsigned resolution = environment._distribution_resolution;
        for (unsigned index = 0u; index < environment._cdf.size(); ++index)
        {
            const unsigned face = index / (resolution * resolution);
            const unsigned x = index % resolution, y = (index / resolution) % resolution;
            const auto color = environment._faces[face]._texels[size_t(y) * resolution + x];
            const float solid_angle = LT::CubeTexelSolidAngle(x, y, resolution);
            const float weight = LT::EnvironmentLuminance(LT::DecodeDistributionRadiance(color.xyz)) * solid_angle;
            result.push_back({environment._cdf[index], weight, solid_angle, float(face)});
        }
        return result;
    }
}

int main(int argc, char **argv)
{
    try
    {
        GPU::Require(argc == 6, "usage: LightTransportLightingGpuSmoke <F:output-root> <compute.dxil> <library.dxil> <cube.dxil> <cube-cdf.dxil>");
        const std::filesystem::path root = std::filesystem::absolute(argv[1]);
        GPU::Require(root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/"), "numeric artifacts must be in F:/AiluEngine/TestArtifacts/");
        std::filesystem::create_directories(root);
        std::vector<GPU::Record> cpu;
        for (unsigned index = 0u; index < LightingProbe::kLightingProbeCount; ++index)
        {
            const auto value = LightingProbe::EvaluateLightingProbe(index);
            cpu.push_back({value.x, value.y, value.z, value.w});
        }
        WriteRecords(root / "cpu.csv", cpu);
        GPU::Device device;
        const auto compute = GPU::Dispatch(device, GPU::ReadFile(argv[2]), false, LightingProbe::kLightingProbeCount);
        WriteRecords(root / "compute.csv", compute);
        const double compute_error = Compare(compute, cpu);
        bool dxr_passed = false;
        double dxr_error = 0.0, lanes_error = 0.0;
        if (device.DxrTier() != 0u)
        {
            const auto dxr = GPU::Dispatch(device, GPU::ReadFile(argv[3]), true, LightingProbe::kLightingProbeCount);
            WriteRecords(root / "dxr.csv", dxr);
            dxr_error = Compare(dxr, cpu);
            lanes_error = Compare(dxr, compute);
            dxr_passed = true;
        }
        std::array<LT::CpuTextureMip, 6> cube_faces;
        const auto cube_input = MakeCubeInput(cube_faces);
        LT::CpuEnvironmentSnapshot cube_environment;
        Ailu::String error;
        GPU::Require(LT::BuildCpuEnvironmentSnapshot(cube_faces, LightingProbe::kLightingCubeResolution, 0.37f, 2.5f, cube_environment, error), error.c_str());
        std::vector<GPU::Record> cube_expected;
        for (unsigned index = 0u; index < LightingProbe::kLightingCubeProbeCount; ++index)
        {
            const auto direction = LightingProbe::LightingCubeProbeDirection(index);
            const auto raw = LT::SampleCpuEnvironmentCube(cube_environment, direction);
            const auto evaluated = LT::EvaluateCpuEnvironment(cube_environment, direction);
            cube_expected.push_back({raw.x, raw.y, raw.z, 1.0f});
            cube_expected.push_back({evaluated.x, evaluated.y, evaluated.z, 1.0f});
        }
        const auto native_cube = GPU::Dispatch(device, GPU::ReadFile(argv[4]), false, unsigned(cube_expected.size()),
                                               &cube_input, LightingProbe::kLightingCubeProbeCount);
        WriteRecords(root / "cube-cpu.csv", cube_expected);
        WriteRecords(root / "cube-native.csv", native_cube);
        // Hardware interpolation has finite fractional precision; this bound is fixed before running the native comparison.
        unsigned cube_failures = 0u, cdf_failures = 0u, black_cdf_failures = 0u;
        const double cube_error = Compare(native_cube, cube_expected, 0.002, 0.0, &cube_failures);
        const auto cdf_expected = CdfRecords(cube_environment);
        const auto native_cdf = GPU::Dispatch(device, GPU::ReadFile(argv[5]), false, unsigned(cdf_expected.size()), &cube_input, 1u);
        WriteRecords(root / "cdf-cpu.csv", cdf_expected);
        WriteRecords(root / "cdf-native.csv", native_cdf);
        const double cdf_error = Compare(native_cdf, cdf_expected, 2e-5, 2e-4, &cdf_failures);
        std::array<LT::CpuTextureMip, 6> black_faces;
        const auto black_input = MakeCubeInput(black_faces, true);
        LT::CpuEnvironmentSnapshot black_environment;
        GPU::Require(LT::BuildCpuEnvironmentSnapshot(black_faces, LightingProbe::kLightingCubeResolution, 0.0f, 1.0f, black_environment, error), error.c_str());
        const auto black_expected = CdfRecords(black_environment);
        const auto black_native = GPU::Dispatch(device, GPU::ReadFile(argv[5]), false, unsigned(black_expected.size()), &black_input, 1u);
        WriteRecords(root / "cdf-black-cpu.csv", black_expected);
        WriteRecords(root / "cdf-black-native.csv", black_native);
        const double black_cdf_error = Compare(black_native, black_expected, 2e-5, 2e-4, &black_cdf_failures);
        const unsigned debug_errors = device.DebugErrorCount();
        std::ofstream report(root / "lighting-gpu.json");
        report << std::setprecision(10) << "{\n"
               << "  \"scope\":\"shared pure numeric CS/DXR and native TextureCube/CDF fixtures; no AS, TraceRay or production image claim\",\n"
               << "  \"records\":" << cpu.size() << ",\n  \"compute_passed\":true,\n  \"dxr_status\":\""
               << (dxr_passed ? "Passed" : "NotSupported") << "\",\n  \"dxr_tier\":" << device.DxrTier()
               << ",\n  \"cpu_compute_max_abs\":" << compute_error << ",\n  \"cpu_dxr_max_abs\":" << dxr_error
               << ",\n  \"compute_dxr_max_abs\":" << lanes_error << ",\n  \"native_cube_records\":" << cube_expected.size()
               << ",\n  \"native_cube_tolerance_abs\":0.002,\n  \"native_cube_max_abs\":" << cube_error
               << ",\n  \"native_cube_failed_scalars\":" << cube_failures
               << ",\n  \"native_cdf_failed_scalars\":" << cdf_failures
               << ",\n  \"native_black_cdf_failed_scalars\":" << black_cdf_failures
               << ",\n  \"native_cdf_max_abs\":" << cdf_error << ",\n  \"native_black_cdf_max_abs\":" << black_cdf_error
               << ",\n  \"debug_errors\":" << debug_errors << "\n}\n";
        GPU::Require(report.good(), "could not write numeric GPU report");
        GPU::Require(debug_errors == 0u, "D3D12 debug errors occurred");
        GPU::Require(cube_failures == 0u && cdf_failures == 0u && black_cdf_failures == 0u,
                     "native cube/CDF numeric gate failed; inspect lighting-gpu.json and per-lane CSV files");
        std::cout << "LightTransportLightingGpuSmoke Compute=Pass DXR=" << (dxr_passed ? "Pass" : "NotSupported")
                  << " records=" << cpu.size() << " max_abs=" << std::max(compute_error, dxr_error) << '\n';
        return dxr_passed ? 0 : 2;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportLightingGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
