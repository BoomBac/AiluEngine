#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/LightTransport/CpuTransportJobs.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render::LightTransport;
    using Clock = std::chrono::steady_clock;

    struct CheckState
    {
        uint _count = 0u;
        uint _failures = 0u;
    };

    void Check(CheckState &checks, bool passed, const char *message)
    {
        ++checks._count;
        if (passed)
            return;
        ++checks._failures;
        std::cerr << "FAIL: " << message << '\n';
    }

    bool Near(float actual, float expected)
    {
        return std::isfinite(actual) && std::isfinite(expected) &&
               std::abs(actual - expected) <= 2.0e-5f + 2.0e-4f * std::abs(expected);
    }

    bool Near(float3 actual, float3 expected)
    {
        return Near(actual.x, expected.x) && Near(actual.y, expected.y) && Near(actual.z, expected.z);
    }

    CpuTraceScene BuildScene()
    {
        constexpr float kExtent = 1000.0f;
        std::array<CpuTraceTriangle, 2> triangles{};
        const std::array<float3, 4> corners{{float3(-kExtent, -kExtent, 0.0f), float3(kExtent, -kExtent, 0.0f),
                                             float3(kExtent, kExtent, 0.0f), float3(-kExtent, kExtent, 0.0f)}};
        const std::array<std::array<uint, 3>, 2> indices{{{{0u, 2u, 1u}}, {{0u, 3u, 2u}}}};
        for (uint triangle_index = 0u; triangle_index < 2u; ++triangle_index)
        {
            auto &triangle = triangles[triangle_index];
            for (uint corner = 0u; corner < 3u; ++corner)
            {
                triangle._positions[corner] = corners[indices[triangle_index][corner]];
                triangle._normals[corner] = float3(0.0f, 0.0f, -1.0f);
            }
            triangle._primitive_index = 17u;
            triangle._triangle_index = triangle_index;
            triangle._material_index = 0u;
        }
        CpuTraceMaterial material;
        material._albedo = float3(0.65f, 0.35f, 0.2f);
        material._roughness = 0.55f;
        material._metallic = 0.0f;
        CpuTraceScene scene;
        String error;
        if (!scene.Build({triangles, std::span<const CpuTraceMaterial>(&material, 1u), {}, 0x4a4f4253u}, error))
            throw std::runtime_error("CPU JobSystem fixture scene failed to build: " + error);
        return scene;
    }

    CpuTransportSceneAccess BuildAccess(const CpuTraceScene &scene)
    {
        CpuTransportSceneAccess access;
        String error;
        if (!BuildCpuTransportSceneAccess(scene, float3(1.25f, 0.7f, 0.35f), true, access, error))
            throw std::runtime_error("CPU JobSystem fixture access failed to build: " + error);
        return access;
    }

    CpuTraceRay MakeRay()
    {
        CpuTraceRay ray;
        ray._origin = float3(0.13f, -0.21f, -0.7f);
        ray._direction = float3(0.0f, 0.0f, 1.0f);
        ray._t_min = 1e-5f;
        ray._t_max = 20.0f;
        return ray;
    }

    CpuPathIntegratorSettings MakePathSettings(uint sample_count, uint sample_begin = 13u)
    {
        CpuPathIntegratorSettings settings;
        settings._mode = ECpuPathIntegratorMode::kPathRadiance;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._seed = 0x1234abcdu;
        settings._sample_begin = sample_begin;
        settings._sample_count = sample_count;
        settings._max_scatter_depth = 2u;
        settings._environment_nee = false;
        return settings;
    }

    void TestParallelIntegrators(CheckState &checks, JobSystem &jobs, const CpuTransportSceneAccess &access,
                                 const std::filesystem::path &output_root)
    {
        const CpuTraceRay ray = MakeRay();
        auto path_settings = MakePathSettings(32768u);
        const auto serial_path = IntegratePathRadiance(access, ray, 0x9876u, path_settings);
        const auto parallel_path = IntegratePathRadianceParallel(jobs, access, ray, 0x9876u, path_settings, 256u);
        std::ofstream comparison(output_root / "path-partition-comparison.json");
        comparison << std::setprecision(9) << "{\"serial_radiance\":[" << serial_path._radiance.x << ',' << serial_path._radiance.y
                   << ',' << serial_path._radiance.z << "],\"parallel_radiance\":[" << parallel_path._radiance.x << ','
                   << parallel_path._radiance.y << ',' << parallel_path._radiance.z << "],\"serial_indirect\":["
                   << serial_path._indirect_radiance.x << ',' << serial_path._indirect_radiance.y << ',' << serial_path._indirect_radiance.z
                   << "],\"parallel_indirect\":[" << parallel_path._indirect_radiance.x << ',' << parallel_path._indirect_radiance.y
                   << ',' << parallel_path._indirect_radiance.z << "],\"serial_rng\":" << serial_path._final_rng_state
                   << ",\"parallel_rng\":" << parallel_path._final_rng_state << ",\"serial_scatter\":" << serial_path._scatter_count
                   << ",\"parallel_scatter\":" << parallel_path._scatter_count << "}\n";
        Check(checks, comparison.good(), "path partition comparison is saved for serial/parallel diagnosis");
        Check(checks, serial_path._success && parallel_path._success && serial_path._sample_count == path_settings._sample_count &&
                          parallel_path._sample_count == path_settings._sample_count,
              "serial and JobSystem path radiance finish the same requested sample range");
        Check(checks, serial_path._success && parallel_path._success && Near(serial_path._radiance, parallel_path._radiance) &&
                          Near(serial_path._direct_radiance, parallel_path._direct_radiance) &&
                          Near(serial_path._indirect_radiance, parallel_path._indirect_radiance) &&
                          serial_path._final_rng_state == parallel_path._final_rng_state &&
                          serial_path._scatter_count == parallel_path._scatter_count,
              "parallel path radiance matches serial values, partitions, final sample RNG and scatter diagnostics");

        JobSystem second_jobs(1u);
        const auto one_worker_path = IntegratePathRadianceParallel(second_jobs, access, ray, 0x9876u, path_settings, 256u);
        Check(checks, one_worker_path._success && Near(one_worker_path._radiance, parallel_path._radiance) &&
                          one_worker_path._final_rng_state == parallel_path._final_rng_state,
              "parallel path integration is deterministic with one and four worker configurations");

        CpuIrradianceReceiver receiver;
        receiver._position = float3(0.13f, 0.0f, -0.7f);
        receiver._geometric_normal = float3(0.0f, 0.0f, 1.0f);
        receiver._shading_normal = receiver._geometric_normal;
        CpuPathIntegratorSettings irradiance_settings;
        irradiance_settings._mode = ECpuPathIntegratorMode::kSingleBounceIndirect;
        irradiance_settings._profile = ECpuIrradianceProfile::kLambertReference;
        irradiance_settings._seed = 0x9345u;
        irradiance_settings._sample_begin = 5u;
        irradiance_settings._sample_count = 16384u;
        irradiance_settings._max_scatter_depth = 1u;
        irradiance_settings._environment_nee = true;
        const auto serial_irradiance = IntegrateSurfaceIrradiance(access, receiver, 0x7755u, irradiance_settings);
        const auto parallel_irradiance = IntegrateSurfaceIrradianceParallel(
            jobs, access, receiver, 0x7755u, irradiance_settings, 256u);
        Check(checks, serial_irradiance._success && parallel_irradiance._success &&
                          serial_irradiance._sample_count == irradiance_settings._sample_count &&
                          parallel_irradiance._sample_count == irradiance_settings._sample_count,
              "serial and parallel receiver integrations finish the requested sample range");
        Check(checks, serial_irradiance._success && parallel_irradiance._success &&
                          Near(serial_irradiance._irradiance, parallel_irradiance._irradiance) &&
                          Near(serial_irradiance._direct_irradiance, parallel_irradiance._direct_irradiance) &&
                          Near(serial_irradiance._indirect_irradiance, parallel_irradiance._indirect_irradiance) &&
                          serial_irradiance._final_rng_state == parallel_irradiance._final_rng_state,
              "parallel receiver irradiance matches serial values and final sample RNG");
        Check(checks, serial_irradiance._success && parallel_irradiance._success &&
                          (serial_irradiance._irradiance.x > 0.0f || serial_irradiance._irradiance.y > 0.0f ||
                           serial_irradiance._irradiance.z > 0.0f) &&
                          Near(serial_irradiance._irradiance, parallel_irradiance._irradiance),
              "receiver oriented toward the plane produces nonzero single-bounce environment irradiance");

        for (const auto mode : {ECpuPathIntegratorMode::kDirectIrradiance, ECpuPathIntegratorMode::kFullIrradiance})
        {
            auto mode_settings = irradiance_settings;
            mode_settings._mode = mode;
            mode_settings._profile = ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
            mode_settings._sample_count = 1024u;
            const auto serial = IntegrateSurfaceIrradiance(access, receiver, 0x7755u, mode_settings);
            const auto parallel = IntegrateSurfaceIrradianceParallel(jobs, access, receiver, 0x7755u, mode_settings);
            Check(checks, serial._success && parallel._success && Near(serial._irradiance, parallel._irradiance) &&
                              Near(serial._direct_irradiance, parallel._direct_irradiance) &&
                              Near(serial._indirect_irradiance, parallel._indirect_irradiance) &&
                              serial._final_rng_state == parallel._final_rng_state && serial._scatter_count == parallel._scatter_count,
                  "parallel direct/full receiver integration preserves partitions and last-sample diagnostics");
        }

        constexpr uint kBenchmarkSamples = 65536u;
        auto benchmark_settings = MakePathSettings(kBenchmarkSamples);
        std::vector<double> serial_ms;
        std::vector<double> parallel_ms;
        for (uint repeat = 0u; repeat < 3u; ++repeat)
        {
            auto begin = Clock::now();
            const auto serial = IntegratePathRadiance(access, ray, 0xabcdu, benchmark_settings);
            serial_ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
            begin = Clock::now();
            const auto parallel = IntegratePathRadianceParallel(jobs, access, ray, 0xabcdu, benchmark_settings, 256u);
            parallel_ms.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
            Check(checks, serial._success && parallel._success && Near(serial._radiance, parallel._radiance),
                  "large-workload throughput benchmark retains the same radiance result");
        }
        const auto median = [](std::vector<double> values)
        {
            std::sort(values.begin(), values.end());
            return values[values.size() / 2u];
        };
        std::ofstream metrics(output_root / "parallel-trace-benchmark.json", std::ios::out | std::ios::trunc);
        const double serial_median = median(serial_ms);
        const double parallel_median = median(parallel_ms);
        metrics << std::setprecision(9) << "{\"passed\":true,\"workers\":" << jobs.GetWorkerCount()
                << ",\"samples\":" << kBenchmarkSamples << ",\"repeats\":3,\"serial_median_ms\":" << serial_median
                << ",\"parallel_median_ms\":" << parallel_median << ",\"speedup\":"
                << (parallel_median > 0.0 ? serial_median / parallel_median : 0.0) << "}\n";
        Check(checks, metrics.good(), "parallel tracing benchmark writes its measured throughput");
    }

    void TestAsyncSurfelFill(CheckState &checks)
    {
        JobSystem jobs(4u);
        auto scene = std::make_shared<const CpuTraceScene>(BuildScene());
        std::vector<SurfelReferencePoint> std_points{
            {501u, float3(0.0f, 0.0f, -0.7f), float3(0.0f, 0.0f, 1.0f)},
            {777u, float3(0.2f, -0.1f, -0.7f), float3(0.0f, 0.0f, 1.0f)}};
        Vector<SurfelReferencePoint> points(std_points.begin(), std_points.end());
        SurfelReferenceSettings settings;
        settings._mode = ESurfelReferenceMode::kCpuReference;
        settings._profile = ECpuIrradianceProfile::kLambertReference;
        settings._seed = 0x5511u;
        settings._samples_per_surfel = 4096u;
        settings._environment_enabled = true;
        settings._constant_environment = float3(1.0f, 0.5f, 0.25f);
        settings._max_total_samples = kMaxSurfelReferenceTotalSamples;
        const u64 revision = scene->SnapshotRevision();
        const auto serial_oracle = FillSurfelReference(std_points, scene.get(), revision, 818u, settings);
        Check(checks, serial_oracle._success && serial_oracle._points.size() == std_points.size() &&
                          serial_oracle._points[0]._irradiance.x > 0.0f,
              "serial Surfel fill provides the asynchronous result oracle");
        std::mutex progress_mutex;
        std::vector<u64> progress_samples;
        auto progress = [&progress_mutex, &progress_samples](u64 completed, u64 total)
        {
            std::lock_guard lock(progress_mutex);
            if (completed > total)
                throw std::runtime_error("Surfel JobSystem progress exceeded total work");
            progress_samples.push_back(completed);
        };

        const auto submitted_at = Clock::now();
        auto handle = SubmitSurfelReferenceFill(jobs, std::move(points), scene, revision, 818u, settings, {}, progress);
        const double submit_ms = std::chrono::duration<double, std::milli>(Clock::now() - submitted_at).count();
        Check(checks, handle.IsValid() && handle.TotalSamples() == 8192u,
              "asynchronous Surfel submission copies the requested samples and point set into its job state");
        Check(checks, submit_ms < 250.0, "asynchronous Surfel submission returns promptly without tracing all samples");

        const auto deadline = Clock::now() + std::chrono::seconds(30);
        while (!handle.IsReady() && Clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        Check(checks, handle.IsReady(), "asynchronous Surfel request eventually reaches a terminal result");
        SurfelReferenceFillResult result;
        Check(checks, handle.TryTakeResult(result) && result._success && result._points.size() == 2u &&
                          result._total_samples == 8192u && result._input_point_hash == result._output_point_hash,
              "asynchronous Surfel request publishes a complete owned result with exact geometry hash/sample count");
        Check(checks, result._success && result._points[0]._stable_id == 501u && result._points[1]._stable_id == 777u &&
                          result._points[0]._sample_count == 4096u && result._points[1]._sample_count == 4096u,
              "parallel Surfel fill preserves input point order, stable IDs and per-point work count");
        bool matches_serial = result._success && serial_oracle._success && result._points.size() == serial_oracle._points.size();
        for (size_t point_index = 0u; matches_serial && point_index < result._points.size(); ++point_index)
        {
            const auto &async_point = result._points[point_index];
            const auto &serial_point = serial_oracle._points[point_index];
            matches_serial = async_point._stable_id == serial_point._stable_id &&
                             async_point._sample_count == serial_point._sample_count &&
                             Near(async_point._irradiance, serial_point._irradiance);
        }
        Check(checks, matches_serial,
              "asynchronous parallel Surfel irradiance and per-point sample counts match the serial oracle");
        bool progress_valid = false;
        {
            std::lock_guard lock(progress_mutex);
            progress_valid = !progress_samples.empty() && progress_samples.back() == 8192u &&
                             std::is_sorted(progress_samples.begin(), progress_samples.end());
        }
        Check(checks, progress_valid && handle.CompletedSamples() == 8192u,
              "parallel Surfel fill reports monotonic bounded progress through its completed sample total");

        JobSystem blocked_jobs(1u);
        std::promise<void> worker_started;
        std::promise<void> release_worker;
        auto release = release_worker.get_future().share();
        auto blocker = blocked_jobs.Dispatch([&worker_started, release] { worker_started.set_value(); release.wait(); });
        worker_started.get_future().wait();
        auto cancel_points = Vector<SurfelReferencePoint>{SurfelReferencePoint{901u, float3(0.0f, 0.0f, -0.7f),
                                                                                 float3(0.0f, 0.0f, -1.0f)}};
        SurfelReferenceSettings cancel_settings = settings;
        cancel_settings._samples_per_surfel = 1024u;
        auto cancelled = SubmitSurfelReferenceFill(blocked_jobs, std::move(cancel_points), scene, revision, 819u, cancel_settings);
        Check(checks, cancelled.IsValid() && !cancelled.IsReady(),
              "queued Surfel work stays pending while its only worker is occupied");
        cancelled.Cancel();
        release_worker.set_value();
        blocked_jobs.Wait(blocker);
        blocker.Get();
        const auto cancel_deadline = Clock::now() + std::chrono::seconds(5);
        while (!cancelled.IsReady() && Clock::now() < cancel_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        SurfelReferenceFillResult cancelled_result;
        Check(checks, cancelled.IsReady() && cancelled.TryTakeResult(cancelled_result) && !cancelled_result._success &&
                          !cancelled_result._error.empty(),
              "cancelled queued Surfel work terminates with an explicit failure result");

        auto expired_scene = std::make_shared<const CpuTraceScene>(BuildScene());
        Vector<SurfelReferencePoint> ownership_points{SurfelReferencePoint{123u, float3(0.0f, 0.0f, -0.7f),
                                                                            float3(0.0f, 0.0f, -1.0f)}};
        auto owned_handle = SubmitSurfelReferenceFill(jobs, std::move(ownership_points), expired_scene,
                                                      expired_scene->SnapshotRevision(), 820u, cancel_settings);
        expired_scene.reset();
        const auto owned_deadline = Clock::now() + std::chrono::seconds(10);
        while (!owned_handle.IsReady() && Clock::now() < owned_deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        SurfelReferenceFillResult owned_result;
        Check(checks, owned_handle.IsReady() && owned_handle.TryTakeResult(owned_result) && owned_result._success,
              "Surfel worker owns its immutable scene snapshot beyond the submitter scene reference lifetime");
    }
}

int main(int argc, char **argv)
{
    const std::filesystem::path output_root = argc > 1 ? argv[1] :
        "F:/AiluEngine/TestArtifacts/LightTransport_CPU_Jobs";
    std::filesystem::create_directories(output_root);
    std::filesystem::current_path(output_root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();

    CheckState checks;
    int exit_code = 0;
    try
    {
        const CpuTraceScene scene = BuildScene();
        const CpuTransportSceneAccess access = BuildAccess(scene);
        JobSystem jobs(4u);
        TestParallelIntegrators(checks, jobs, access, output_root);
        TestAsyncSurfelFill(checks);
        std::ofstream summary(output_root / "cpu-jobs.json", std::ios::out | std::ios::trunc);
        summary << "{\"checks\":" << checks._count << ",\"failures\":" << checks._failures
                << ",\"result\":\"" << (checks._failures == 0u ? "PASS" : "FAIL") << "\"}\n";
        if (!summary.good())
            throw std::runtime_error("failed to write CPU JobSystem summary");
        std::cout << "LightTransportCpuJobsSmoke checks=" << checks._count << " failures=" << checks._failures << '\n';
        exit_code = checks._failures == 0u ? 0 : 1;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportCpuJobsSmoke FAIL: " << error.what() << '\n';
        exit_code = 1;
    }

    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
