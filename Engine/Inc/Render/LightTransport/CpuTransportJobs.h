#pragma once

#include "Framework/Common/JobSystem.h"
#include "Render/LightTransport/PathIntegrator.h"
#include "Render/LightTransport/SurfelReferenceFill.h"

#include <functional>
#include <memory>

namespace Ailu::Render::LightTransport
{
    struct CpuSurfelFillJobState;

    // A polling handle; it never waits and it does not own a Feature, Scene, Editor object or callback target.
    class AILU_API CpuSurfelFillJob
    {
    public:
        CpuSurfelFillJob() = default;

        bool IsValid() const { return _state != nullptr; }
        bool IsReady() const;
        void Cancel();
        u64 CompletedSamples() const;
        u64 TotalSamples() const;
        // Transfers the completed result once. Failed/cancelled jobs also return a result with _success=false.
        bool TryTakeResult(SurfelReferenceFillResult &result);

    private:
        friend AILU_API CpuSurfelFillJob SubmitSurfelReferenceFill(
            JobSystem &, Vector<SurfelReferencePoint>, std::shared_ptr<const CpuTraceScene>, u64, u64,
            const SurfelReferenceSettings &, std::function<void()>, std::function<void(u64, u64)>);
        explicit CpuSurfelFillJob(std::shared_ptr<CpuSurfelFillJobState> state) : _state(std::move(state)) {}
        std::shared_ptr<CpuSurfelFillJobState> _state;
    };

    // Copies all inputs before returning. Workers only use owned point data, an immutable scene snapshot and job state.
    // Completion is polled from the owner thread. Notifications only signal/query progress; they must not access the Feature.
    AILU_API CpuSurfelFillJob SubmitSurfelReferenceFill(
        JobSystem &jobs, Vector<SurfelReferencePoint> points, std::shared_ptr<const CpuTraceScene> scene,
        u64 scene_revision, u64 point_revision, const SurfelReferenceSettings &settings,
        std::function<void()> on_complete = {}, std::function<void(u64, u64)> on_progress = {});

    // Synchronous explicit parallel variants; every dispatched handle is joined and its exception observed before return.
    AILU_API CpuPathIntegratorResult IntegratePathRadianceParallel(
        JobSystem &jobs, const CpuTransportSceneAccess &scene_access, const CpuTraceRay &ray, uint stable_id,
        const CpuPathIntegratorSettings &settings, uint samples_per_job = 256u);
    AILU_API CpuPathIntegratorResult IntegrateSurfaceIrradianceParallel(
        JobSystem &jobs, const CpuTransportSceneAccess &scene_access, const CpuIrradianceReceiver &receiver,
        uint stable_id, const CpuPathIntegratorSettings &settings, uint samples_per_job = 256u);
}
