#include "Framework/Common/JobSystem.h"
#include "Render/LightTransport/CpuTransportJobs.h"

#include "Render/LightTransport/CpuTransportSceneAccess.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Ailu::Render::LightTransport
{
    namespace
    {
        constexpr uint kSamplesPerJob = 256u;
        constexpr uint kMaxConcurrentJobs = 128u;

        uint SamplesPerJob(uint requested)
        {
            return requested == 0u ? kSamplesPerJob : std::clamp(requested, 1u, 4096u);
        }

        uint MaxInFlight(const JobSystem &jobs)
        {
            return std::clamp(std::max(jobs.GetWorkerCount(), 1u) * 2u, 1u, kMaxConcurrentJobs);
        }

        void PublishReady(const std::shared_ptr<CpuSurfelFillJobState> &state) noexcept;
        void FinishLane(const std::shared_ptr<CpuSurfelFillJobState> &state);
        void RunSurfelLane(const std::shared_ptr<CpuSurfelFillJobState> &state) noexcept;
        bool DispatchLane(const std::shared_ptr<CpuSurfelFillJobState> &state);
        void FailState(const std::shared_ptr<CpuSurfelFillJobState> &state, String message);
    }

    struct CpuSurfelFillJobState
    {
        struct Chunk
        {
            double _sum[3]{};
            uint _sample_count = 0u;
            String _error;
            bool _success = false;
            bool _non_finite = false;
        };

        JobSystem *_jobs = nullptr;
        std::shared_ptr<const CpuTraceScene> _scene;
        Vector<SurfelReferencePoint> _points;
        SurfelReferenceSettings _settings;
        CpuTransportSceneAccess _scene_access;
        Vector<Chunk> _chunks;
        std::function<void()> _on_complete;
        std::function<void(u64, u64)> _on_progress;
        std::mutex _progress_mutex;
        std::chrono::steady_clock::time_point _start_time = std::chrono::steady_clock::now();
        std::atomic<u64> _next_chunk{0u};
        std::atomic<u64> _completed_samples{0u};
        std::atomic<uint> _active_lanes{0u};
        std::atomic<bool> _cancel_requested{false};
        u64 _scene_revision = 0u;
        u64 _point_revision = 0u;
        uint _chunks_per_point = 0u;
        uint _lane_count = 0u;
        u64 _total_samples = 0u;
        bool _initializing = true;
        bool _finalized = false;
        bool _taken = false;
        mutable std::mutex _mutex;
        SurfelReferenceFillResult _result;
    };

    namespace
    {
        void PublishReady(const std::shared_ptr<CpuSurfelFillJobState> &state) noexcept
        {
            std::function<void()> on_complete;
            try
            {
                std::lock_guard lock(state->_mutex);
                if (state->_finalized || state->_initializing || state->_active_lanes.load(std::memory_order_acquire) != 0u)
                    return;
                // Set terminal state before aggregation allocations so an allocation/validation exception cannot strand pollers.
                state->_finalized = true;
                try
                {
                    if (state->_cancel_requested.load(std::memory_order_acquire) && !state->_result._success)
                    {
                        if (state->_result._error.empty()) state->_result._error = "Surfel reference fill cancelled";
                        state->_result._error_count = std::max(1u, state->_result._error_count);
                    }
                    else if (state->_settings._mode == ESurfelReferenceMode::kCpuReference && state->_result._error.empty())
                    {
                        Vector<float3> irradiance(state->_points.size(), float3(0.0f, 0.0f, 0.0f));
                        Vector<uint> sample_counts(state->_points.size(), 0u);
                        bool failed = false;
                        uint error_count = 0u;
                        uint non_finite_count = 0u;
                        u64 total_samples = 0u;
                        for (uint point_index = 0u; point_index < state->_points.size(); ++point_index)
                        {
                            double sum[3]{};
                            for (uint chunk_index = 0u; chunk_index < state->_chunks_per_point; ++chunk_index)
                            {
                                const auto &chunk = state->_chunks[size_t(point_index) * state->_chunks_per_point + chunk_index];
                                if (!chunk._success)
                                {
                                    failed = true;
                                    if (state->_result._error.empty()) state->_result._error = chunk._error;
                                    ++error_count;
                                    non_finite_count += chunk._non_finite ? 1u : 0u;
                                    continue;
                                }
                                for (uint channel = 0u; channel < 3u; ++channel) sum[channel] += chunk._sum[channel];
                                sample_counts[point_index] += chunk._sample_count;
                                total_samples += chunk._sample_count;
                            }
                            if (sample_counts[point_index] != 0u)
                            {
                                const double inverse_count = 1.0 / static_cast<double>(sample_counts[point_index]);
                                irradiance[point_index] = float3(static_cast<float>(sum[0] * inverse_count),
                                                                 static_cast<float>(sum[1] * inverse_count),
                                                                 static_cast<float>(sum[2] * inverse_count));
                            }
                        }
                        if (failed)
                        {
                            state->_result._error_count = std::max(1u, error_count);
                            state->_result._non_finite_count = non_finite_count;
                        }
                        else
                        {
                            state->_result = FinalizeSurfelReferenceFill(
                                state->_points, std::span<const float3>(irradiance.data(), irradiance.size()),
                                std::span<const uint>(sample_counts.data(), sample_counts.size()), state->_settings, state->_scene_revision,
                                state->_point_revision, total_samples,
                                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state->_start_time).count());
                        }
                    }
                }
                catch (...)
                {
                    state->_result._success = false;
                    state->_result._points.clear();
                    state->_result._error_count = std::max(1u, state->_result._error_count);
                    try { state->_result._error = "Surfel result aggregation failed"; }
                    catch (...) {}
                }
                on_complete = std::move(state->_on_complete);
            }
            catch (...)
            {
                // Mutex/runtime failures are exceptional, but must never escape a JobSystem lane or strand normal pollers.
                try
                {
                    std::lock_guard lock(state->_mutex);
                    state->_result._success = false;
                    state->_result._error_count = std::max(1u, state->_result._error_count);
                    state->_finalized = true;
                    on_complete = std::move(state->_on_complete);
                }
                catch (...) { return; }
            }
            if (on_complete)
            {
                try { on_complete(); }
                catch (...) { /* Notifications cannot alter the ready result or escape to a JobSystem worker. */ }
            }
        }

        void FinishLane(const std::shared_ptr<CpuSurfelFillJobState> &state)
        {
            state->_active_lanes.fetch_sub(1u, std::memory_order_acq_rel);
            PublishReady(state);
        }

        void FailState(const std::shared_ptr<CpuSurfelFillJobState> &state, String message)
        {
            {
                std::lock_guard lock(state->_mutex);
                if (state->_result._error.empty()) state->_result._error = std::move(message);
            }
            state->_cancel_requested.store(true, std::memory_order_release);
        }

        bool DispatchLane(const std::shared_ptr<CpuSurfelFillJobState> &state)
        {
            try
            {
                WaitHandle handle = state->_jobs->Dispatch([state] { RunSurfelLane(state); });
                if (handle.IsReady()) handle.Get();
                return true;
            }
            catch (const std::exception &exception)
            {
                FailState(state, String("Surfel JobSystem dispatch failed: ") + exception.what());
                return false;
            }
            catch (...)
            {
                FailState(state, "Surfel JobSystem dispatch failed with an unknown exception");
                return false;
            }
        }

        void RunSurfelLane(const std::shared_ptr<CpuSurfelFillJobState> &state) noexcept
        {
            try
            {
                if (state->_cancel_requested.load(std::memory_order_acquire))
                {
                    FinishLane(state);
                    return;
                }
                const u64 chunk_index = state->_next_chunk.fetch_add(1u, std::memory_order_relaxed);
                if (chunk_index >= state->_chunks.size())
                {
                    FinishLane(state);
                    return;
                }
                const uint point_index = static_cast<uint>(chunk_index / state->_chunks_per_point);
                const uint point_chunk = static_cast<uint>(chunk_index % state->_chunks_per_point);
                const uint sample_begin = point_chunk * kSamplesPerJob;
                const uint sample_count = std::min(kSamplesPerJob, state->_settings._samples_per_surfel - sample_begin);
                auto partial = IntegrateSurfelReferenceSampleChunk(state->_scene_access, state->_points[point_index],
                                                                    state->_settings, sample_begin, sample_count);
                auto &chunk = state->_chunks[chunk_index];
                chunk._sum[0] = partial._sum[0];
                chunk._sum[1] = partial._sum[1];
                chunk._sum[2] = partial._sum[2];
                chunk._sample_count = partial._sample_count;
                chunk._success = partial._success;
                chunk._non_finite = partial._non_finite;
                chunk._error = std::move(partial._error);
                state->_completed_samples.fetch_add(chunk._sample_count, std::memory_order_relaxed);
                if (state->_on_progress)
                {
                    try
                    {
                        std::lock_guard progress_lock(state->_progress_mutex);
                        state->_on_progress(state->_completed_samples.load(std::memory_order_acquire), state->_total_samples);
                    }
                    catch (...) { /* Progress sinks are advisory and cannot fail the computation. */ }
                }
                if (!chunk._success)
                    FailState(state, chunk._error.empty() ? String("Surfel trace chunk failed") : chunk._error);
                if (!state->_cancel_requested.load(std::memory_order_acquire) &&
                    state->_next_chunk.load(std::memory_order_relaxed) < state->_chunks.size())
                {
                    if (DispatchLane(state))
                        return; // The queued one-chunk continuation inherits this lane's outstanding slot.
                }
                FinishLane(state);
            }
            catch (const std::exception &exception)
            {
                FailState(state, String("Surfel trace worker failed: ") + exception.what());
                FinishLane(state);
            }
            catch (...)
            {
                FailState(state, "Surfel trace worker failed with an unknown exception");
                FinishLane(state);
            }
        }
    }

    namespace
    {
        template<typename Result, typename Invoke, typename Reduce>
        Result RunParallelSamples(JobSystem &jobs, uint sample_begin, uint sample_count, uint samples_per_job,
                                  Result initial, Invoke &&invoke, Reduce &&reduce)
        {
            if (sample_count == 0u)
                return initial;
            samples_per_job = SamplesPerJob(samples_per_job);
            const uint chunk_count = (sample_count - 1u) / samples_per_job + 1u;
            std::vector<Result> partials(chunk_count);
            const uint wave_capacity = MaxInFlight(jobs);
            for (uint wave_begin = 0u; wave_begin < chunk_count; wave_begin += wave_capacity)
            {
                const uint wave_count = std::min(wave_capacity, chunk_count - wave_begin);
                std::vector<WaitHandle> handles;
                handles.reserve(wave_count);
                std::exception_ptr first_exception;
                for (uint offset = 0u; offset < wave_count; ++offset)
                {
                    const uint chunk_index = wave_begin + offset;
                    const uint sample_offset = chunk_index * samples_per_job;
                    const uint count = std::min(samples_per_job, sample_count - sample_offset);
                    try
                    {
                        // Capacity is reserved and WaitHandle move is noexcept, so every returned future stays tracked.
                        handles.emplace_back(jobs.Dispatch([&, chunk_index, sample_offset, count]
                        {
                            partials[chunk_index] = invoke(sample_begin + sample_offset, count);
                        }));
                    }
                    catch (...)
                    {
                        first_exception = std::current_exception();
                        break;
                    }
                }
                for (const WaitHandle &handle : handles)
                {
                    try { jobs.Wait(handle); }
                    catch (...) { if (!first_exception) first_exception = std::current_exception(); }
                    try { handle.Get(); }
                    catch (...) { if (!first_exception) first_exception = std::current_exception(); }
                }
                if (first_exception)
                {
                    initial._success = false;
                    initial._error = "JobSystem CPU trace chunk failed";
                    return initial;
                }
            }
            for (const Result &partial : partials)
                reduce(initial, partial);
            return initial;
        }

        template<typename Invoke>
        CpuPathIntegratorResult IntegratePathParallelImpl(JobSystem &jobs, const CpuTransportSceneAccess &scene_access,
                                                           uint stable_id, const CpuPathIntegratorSettings &settings,
                                                           uint samples_per_job, Invoke &&invoke)
        {
            CpuPathIntegratorResult initial;
            if (settings._sample_count == 0u || settings._sample_begin > std::numeric_limits<uint>::max() - settings._sample_count)
            {
                initial._error = "Parallel path integration requires a positive, non-overflowing sample range";
                return initial;
            }
            double partition_sums[4][3]{};
            initial = RunParallelSamples(jobs, settings._sample_begin, settings._sample_count, samples_per_job,
                                         std::move(initial),
                [&](uint begin, uint count)
                {
                    CpuPathIntegratorSettings chunk_settings = settings;
                    chunk_settings._sample_begin = begin;
                    chunk_settings._sample_count = count;
                    return invoke(scene_access, stable_id, chunk_settings);
                },
                [&](CpuPathIntegratorResult &total, const CpuPathIntegratorResult &partial)
                {
                    if (!partial._success)
                    {
                        total._error = partial._error;
                        total._success = false;
                        return;
                    }
                    for (uint channel = 0u; channel < 3u; ++channel) total._sum[channel] += partial._sum[channel];
                    for (uint channel = 0u; channel < 3u; ++channel)
                    {
                        partition_sums[0][channel] += double(partial._direct_radiance[channel]) * partial._sample_count;
                        partition_sums[1][channel] += double(partial._indirect_radiance[channel]) * partial._sample_count;
                        partition_sums[2][channel] += double(partial._direct_irradiance[channel]) * partial._sample_count;
                        partition_sums[3][channel] += double(partial._indirect_irradiance[channel]) * partial._sample_count;
                    }
                    total._sample_count += partial._sample_count;
                    total._scatter_count = partial._scatter_count;
                    total._final_rng_state = partial._final_rng_state;
                });
            if (!initial._error.empty() || initial._sample_count == 0u) return initial;
            const double inverse_count = 1.0 / static_cast<double>(initial._sample_count);
            initial._radiance = float3(static_cast<float>(initial._sum[0] / initial._sample_count),
                                       static_cast<float>(initial._sum[1] / initial._sample_count),
                                       static_cast<float>(initial._sum[2] / initial._sample_count));
            for (uint channel = 0u; channel < 3u; ++channel)
            {
                initial._direct_radiance[channel] = static_cast<float>(partition_sums[0][channel] * inverse_count);
                initial._indirect_radiance[channel] = static_cast<float>(partition_sums[1][channel] * inverse_count);
                initial._direct_irradiance[channel] = static_cast<float>(partition_sums[2][channel] * inverse_count);
                initial._indirect_irradiance[channel] = static_cast<float>(partition_sums[3][channel] * inverse_count);
            }
            initial._success = true;
            return initial;
        }
    }

    bool CpuSurfelFillJob::IsReady() const
    {
        if (_state == nullptr) return false;
        std::lock_guard lock(_state->_mutex);
        return _state->_finalized;
    }

    void CpuSurfelFillJob::Cancel()
    {
        if (_state != nullptr) _state->_cancel_requested.store(true, std::memory_order_release);
    }

    u64 CpuSurfelFillJob::CompletedSamples() const
    {
        return _state != nullptr ? _state->_completed_samples.load(std::memory_order_acquire) : 0u;
    }

    u64 CpuSurfelFillJob::TotalSamples() const
    {
        return _state != nullptr ? _state->_total_samples : 0u;
    }

    bool CpuSurfelFillJob::TryTakeResult(SurfelReferenceFillResult &result)
    {
        if (_state == nullptr) return false;
        std::lock_guard lock(_state->_mutex);
        if (!_state->_finalized || _state->_taken) return false;
        result = std::move(_state->_result);
        _state->_taken = true;
        return true;
    }

    CpuSurfelFillJob SubmitSurfelReferenceFill(JobSystem &jobs, Vector<SurfelReferencePoint> points,
                                               std::shared_ptr<const CpuTraceScene> scene, u64 scene_revision,
                                               u64 point_revision, const SurfelReferenceSettings &settings,
                                               std::function<void()> on_complete,
                                               std::function<void(u64, u64)> on_progress)
    {
        using Clock = std::chrono::steady_clock;
        auto state = std::make_shared<CpuSurfelFillJobState>();
        state->_jobs = &jobs;
        state->_scene = std::move(scene);
        state->_points = std::move(points);
        state->_settings = settings;
        state->_scene_revision = scene_revision;
        state->_point_revision = point_revision;
        state->_result._settings = settings;
        state->_result._scene_revision = scene_revision;
        state->_result._point_revision = point_revision;
        state->_on_complete = std::move(on_complete);
        state->_on_progress = std::move(on_progress);
        state->_start_time = Clock::now();
        state->_total_samples = settings._mode == ESurfelReferenceMode::kCpuReference
            ? static_cast<u64>(state->_points.size()) * settings._samples_per_surfel : 0u;

        const CpuTraceScene *scene_ptr = state->_scene.get();
        if (!ValidateSurfelReferenceFillInput(state->_points, scene_ptr, scene_revision, settings,
                                               state->_result._error, state->_result._error_count,
                                               state->_result._non_finite_count))
        {
            state->_result._settings = settings;
            state->_result._scene_revision = scene_revision;
            state->_result._point_revision = point_revision;
            state->_initializing = false;
            PublishReady(state);
            return CpuSurfelFillJob(std::move(state));
        }

        if (settings._mode == ESurfelReferenceMode::kCpuReference)
        {
            String error;
            if (!BuildCpuTransportSceneAccess(*scene_ptr, settings._constant_environment, settings._environment_enabled,
                                              state->_scene_access, error))
            {
                state->_result._settings = settings;
                state->_result._scene_revision = scene_revision;
                state->_result._point_revision = point_revision;
                state->_result._error = "CPU transport scene adapter rejected the snapshot: " + error;
                state->_result._error_count = 1u;
                state->_initializing = false;
                PublishReady(state);
                return CpuSurfelFillJob(std::move(state));
            }
            state->_chunks_per_point = (settings._samples_per_surfel + kSamplesPerJob - 1u) / kSamplesPerJob;
            const u64 chunk_count = static_cast<u64>(state->_points.size()) * state->_chunks_per_point;
            state->_chunks.resize(static_cast<size_t>(chunk_count));
            state->_lane_count = static_cast<uint>(std::min<u64>(chunk_count, MaxInFlight(jobs)));
        }
        else
        {
            state->_lane_count = 1u;
        }

        for (uint lane = 0u; lane < state->_lane_count; ++lane)
        {
            if (state->_cancel_requested.load(std::memory_order_acquire)) break;
            state->_active_lanes.fetch_add(1u, std::memory_order_relaxed);
            bool dispatched = false;
            try
            {
                WaitHandle handle = jobs.Dispatch([state]
                {
                    if (state->_settings._mode == ESurfelReferenceMode::kCpuReference)
                    {
                        RunSurfelLane(state);
                        return;
                    }
                    try
                    {
                        auto result = FillSurfelReference(state->_points, nullptr, state->_scene_revision,
                                                          state->_point_revision, state->_settings);
                        {
                            std::lock_guard lock(state->_mutex);
                            state->_result = std::move(result);
                        }
                    }
                    catch (const std::exception &exception)
                    {
                        FailState(state, String("Surfel fill worker failed: ") + exception.what());
                    }
                    catch (...)
                    {
                        FailState(state, "Surfel fill worker failed with an unknown exception");
                    }
                    FinishLane(state);
                });
                if (handle.IsReady()) handle.Get();
                dispatched = true;
            }
            catch (const std::exception &exception)
            {
                FailState(state, String("Surfel JobSystem dispatch failed: ") + exception.what());
            }
            catch (...)
            {
                FailState(state, "Surfel JobSystem dispatch failed with an unknown exception");
            }
            if (!dispatched)
                state->_active_lanes.fetch_sub(1u, std::memory_order_acq_rel);
        }
        {
            std::lock_guard lock(state->_mutex);
            state->_initializing = false;
        }
        PublishReady(state);
        return CpuSurfelFillJob(std::move(state));
    }

    CpuPathIntegratorResult IntegratePathRadianceParallel(JobSystem &jobs, const CpuTransportSceneAccess &scene_access,
                                                           const CpuTraceRay &ray, uint stable_id,
                                                           const CpuPathIntegratorSettings &settings, uint samples_per_job)
    {
        return IntegratePathParallelImpl(jobs, scene_access, stable_id, settings, samples_per_job,
                                         [&](const auto &access, uint id, const auto &chunk_settings)
                                         { return IntegratePathRadiance(access, ray, id, chunk_settings); });
    }

    CpuPathIntegratorResult IntegrateSurfaceIrradianceParallel(JobSystem &jobs, const CpuTransportSceneAccess &scene_access,
                                                                const CpuIrradianceReceiver &receiver, uint stable_id,
                                                                const CpuPathIntegratorSettings &settings, uint samples_per_job)
    {
        auto result = IntegratePathParallelImpl(jobs, scene_access, stable_id, settings, samples_per_job,
                                                [&](const auto &access, uint id, const auto &chunk_settings)
                                                { return IntegrateSurfaceIrradiance(access, receiver, id, chunk_settings); });
        if (result._success)
        {
            // IntegrateSurfaceIrradiance's public radiance field aliases its incident irradiance result.
            result._irradiance = result._radiance;
        }
        return result;
    }
}
