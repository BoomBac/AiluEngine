#include "LightTransportDielectricCases.hlsli"
#include "LightTransportNumericGpu.h"

#include <cmath>
#include <iomanip>
#include <iostream>

namespace
{
    namespace GPU = LightingNumericGpu;
    namespace LT = Ailu::Render::LightTransport;
    namespace Probe = LightTransportDielectricProbe;

    double Compare(const std::vector<GPU::Record> &actual, const std::vector<GPU::Record> &expected)
    {
        GPU::Require(actual.size() == expected.size(), "dielectric probe record counts differ");
        double maximum = 0.0;
        for (size_t index = 0u; index < actual.size(); ++index)
            for (size_t channel = 0u; channel < 4u; ++channel)
            {
                const double value = actual[index][channel];
                const double reference = expected[index][channel];
                const double error = std::abs(value - reference);
                if (!std::isfinite(value) || !std::isfinite(reference) ||
                    error > 2e-5 + 2e-4 * std::abs(reference))
                    throw std::runtime_error("dielectric numeric mismatch at record=" + std::to_string(index) +
                                             " channel=" + std::to_string(channel) + " expected=" +
                                             std::to_string(reference) + " actual=" + std::to_string(value));
                maximum = std::max(maximum, error);
            }
        return maximum;
    }

    void WriteCsv(const std::filesystem::path &path, const std::vector<GPU::Record> &values)
    {
        std::ofstream file(path);
        file << std::setprecision(10) << "index,x,y,z,w\n";
        for (size_t index = 0u; index < values.size(); ++index)
            file << index << ',' << values[index][0] << ',' << values[index][1] << ','
                 << values[index][2] << ',' << values[index][3] << '\n';
        GPU::Require(file.good(), "could not write dielectric probe CSV");
    }
}

int main(int argc, char **argv)
{
    try
    {
        GPU::Require(argc == 4, "usage: LightTransportDielectricGpuSmoke <F:output-root> <compute.dxil> <library.dxil>");
        const std::filesystem::path root = std::filesystem::absolute(argv[1]);
        GPU::Require(root.generic_string().starts_with("F:/AiluEngine/TestArtifacts/"),
                     "dielectric numeric artifacts must be in F:/AiluEngine/TestArtifacts/");
        std::filesystem::create_directories(root);

        std::vector<GPU::Record> cpu;
        cpu.reserve(Probe::kDielectricProbeCount);
        for (LT::uint index = 0u; index < Probe::kDielectricProbeCount; ++index)
        {
            const auto value = Probe::EvaluateDielectricProbe(index);
            cpu.push_back({value.x, value.y, value.z, value.w});
        }

        GPU::Device device;
        const auto compute = GPU::Dispatch(device, GPU::ReadFile(argv[2]), false, Probe::kDielectricProbeCount);
        const double compute_error = Compare(compute, cpu);
        WriteCsv(root / "cpu.csv", cpu);
        WriteCsv(root / "compute.csv", compute);

        bool dxr_passed = false;
        double dxr_error = 0.0;
        if (device.DxrTier() != 0u)
        {
            const auto dxr = GPU::Dispatch(device, GPU::ReadFile(argv[3]), true, Probe::kDielectricProbeCount);
            dxr_error = Compare(dxr, cpu);
            WriteCsv(root / "dxr.csv", dxr);
            dxr_passed = true;
        }

        const unsigned debug_errors = device.DebugErrorCount();
        std::ofstream report(root / "dielectric-gpu.json");
        report << std::setprecision(10)
               << "{\n  \"scope\":\"shared BSDF pure numeric CS/DXR; no AS, TraceRay or production image claim\",\n"
               << "  \"records\":" << cpu.size() << ",\n  \"compute_passed\":true,\n"
               << "  \"dxr_status\":\"" << (dxr_passed ? "Passed" : "NotSupported") << "\",\n"
               << "  \"dxr_tier\":" << device.DxrTier() << ",\n  \"cpu_compute_max_abs\":" << compute_error
               << ",\n  \"cpu_dxr_max_abs\":" << dxr_error << ",\n  \"debug_errors\":" << debug_errors << "\n}\n";
        GPU::Require(report.good(), "could not write dielectric GPU report");
        GPU::Require(debug_errors == 0u, "D3D12 debug errors occurred");
        std::cout << "LightTransportDielectricGpuSmoke Compute=Pass DXR="
                  << (dxr_passed ? "Pass" : "NotSupported") << " records=" << cpu.size()
                  << " max_abs=" << std::max(compute_error, dxr_error) << '\n';
        return dxr_passed ? 0 : 2;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportDielectricGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
