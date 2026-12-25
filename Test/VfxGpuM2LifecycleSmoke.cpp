#include "FrameResourceValidation.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"


#include "Assets/AssetDatabase.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/TransformMath.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/FrameAllocator.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShaderInterop.h"
#include "Render/Texture.h"
#include "Render/Vfx/VfxGpuRuntime.h"
#include "Render/RenderPipeline.h"
#include "Render/Vfx/VfxGpuAbi.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxSystem.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <d3d12sdklayers.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <limits>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
namespace fs = std::filesystem;

namespace
{
    struct TestLogScope
    {
        TestLogScope() { LogMgr::Init(); }
        ~TestLogScope() { LogMgr::Shutdown(); }
    };

    fs::path s_output_root;
    u32 s_capture_count = 0u;

    struct NativeMessageState
    {
        std::mutex _mutex;
        Vector<String> _errors;
        std::atomic<u64> _seen{0u};
        u64 _warnings = 0u;
        u64 _native_errors = 0u;
        u64 _cache_misses = 0u;
        u64 _fixture_clear_warnings = 0u;
        std::ofstream _log;

        bool HasErrors()
        {
            std::lock_guard lock(_mutex);
            return !_errors.empty();
        }
    };

    struct Pixel
    {
        f32 _r = 0.0f;
        f32 _g = 0.0f;
        f32 _b = 0.0f;
        f32 _a = 0.0f;
    };

    void Require(bool condition, StringView message)
    {
        if (!condition) throw std::runtime_error(String(message));
    }

    void WriteText(const fs::path &path, StringView contents)
    {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        Require(file && static_cast<bool>(file.write(contents.data(), static_cast<std::streamsize>(contents.size()))),
                "failed to write isolated VFX render fixture");
    }

    void CALLBACK OnD3DMessage(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR description, void *context)
    {
        auto &state = *static_cast<NativeMessageState *>(context);
        state._seen.fetch_add(1u, std::memory_order_relaxed);
        std::lock_guard lock(state._mutex);
        state._log << std::format("severity={} id={} {}\n", static_cast<u32>(severity), static_cast<u32>(id), description ? description : "<empty>");
        if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++state._native_errors;
        if (severity == D3D12_MESSAGE_SEVERITY_WARNING)
        {
            ++state._warnings;
            // Cache misses create a new PSO; non-default fixture clears intentionally differ from optimized clear values.
            if (static_cast<u32>(id) == 971u)
            {
                ++state._cache_misses;
                return;
            }
            if (static_cast<u32>(id) == 820u)
            {
                ++state._fixture_clear_warnings;
                return;
            }
        }
        if (severity > D3D12_MESSAGE_SEVERITY_WARNING) return;
        state._errors.emplace_back(
                std::format("id={} severity={} {}", static_cast<u32>(id), static_cast<u32>(severity), description ? description : "<empty>"));
    }

    class D3DMessageProbe final
    {
    public:
        D3DMessageProbe(RHI::DX12::D3DContext &context, NativeMessageState &state, const fs::path &report,
                        StringView scope = "vfx_execution_after_startup_before_device_teardown")
            : _state(state), _report(report), _scope(scope)
        {
            auto *device = context.GetDevice();
            Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
            Require(device && SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&queue))), "ID3D12InfoQueue is unavailable");
            queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
            queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
            _state._log.open(report.string() + ".messages.log", std::ios::binary | std::ios::trunc);
            Require(_state._log.good(), "could not open native validation log");
            // Start after startup synchronization; finish before device teardown so this tooling lease cannot report itself as live.
            _capture = std::make_unique<RHI::DX12::D3DDebugMessageCapture>(device, context.DebugMessagePreservation(), OnD3DMessage, &_state);
        }
        void Finish()
        {
            if (_finished) return;
            _capture->Finish();
            _finished = true;
            std::lock_guard lock(_state._mutex);
            _state._log.flush();
            Require(_state._log.good(), "native validation log write failed");
            WriteText(_report,
                      std::format(R"({{"completed":true,"scope":"{}","transport":"{}","errors":{},"unclassified_warnings":{},"warnings":{},"messages":{}}})",
                                  _scope, _capture->Transport(), _state._native_errors, _state._errors.size() - _state._native_errors, _state._warnings,
                                  _state._seen.load()));
        }
        const char *Transport() const { return _capture->Transport(); }
        D3DMessageProbe(const D3DMessageProbe &) = delete;
        D3DMessageProbe &operator=(const D3DMessageProbe &) = delete;

    private:
        NativeMessageState &_state;
        fs::path _report;
        String _scope;
        std::unique_ptr<RHI::DX12::D3DDebugMessageCapture> _capture;
        bool _finished = false;
    };

    struct SceneFixture
    {
        Ref<SceneManagement::Scene> _scene;
        ECS::VfxSystem *_system = nullptr;
        ECS::Entity _entity{};
        SceneFixture(StringView name, const VfxEffectDesc &desc, bool preview)
        {
            auto asset = MakeRef<VfxAsset>(String(name));
            asset->SetDescription(desc);
            auto &resources = AssetSystem::Get();
            auto saved = resources.Authoring().CreateAndSave(String("project://Vfx/") + String(name) + ".alasset", asset);
            Require(saved._success, "GPU fixture asset normal authoring failed: " + saved._code + ": " + saved._message);
            _scene = MakeRef<SceneManagement::Scene>(String(name), false);
            _entity = _scene->AddObject("GpuVfxOwner");
            auto &registry = _scene->GetRegister();
            auto &component = registry.AddComponent<ECS::VfxComponent>(_entity);
            component._asset_guid = saved._guid;
            component._play_on_awake = false;
            auto *transform = registry.GetComponent<ECS::TransformComponent>(_entity);
            transform->SetLocalPosition(Vector3f(0.0f, 0.0f, 2.0f));
            registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
            _system = registry.GetSystem<ECS::VfxSystem>();
            Require(_system != nullptr, "production VFX scene system missing");
            String error;
            if (preview)
            {
                auto pinned = resources.LoadSnapshot<VfxAsset>(saved._guid);
                Require(pinned != nullptr && _system->BindPreview(registry, _entity, pinned, 1u, 1u, VfxSimulationConfig{}, false, 0u, error),
                        "GPU preview bind failed: " + error);
            }
            else
            {
                Require(_system->Control(registry, _entity, ECS::EVfxPlaybackAction::kPlay, error), "GPU scene play failed: " + error);
            }
        }
        void Update(f32 delta)
        {
            _system->Update(_scene->GetRegister(), delta);
        }
        void Control(ECS::EVfxPlaybackAction action)
        {
            String error;
            Require(_system->Control(_scene->GetRegister(), _entity, action, error), "GPU scene control failed: " + error);
        }
    };

    VfxEffectDesc Effect(u32 capacity, u32 burst, f32 lifetime = 1.0f, f32 burst_time = 0.0f)
    {
        VfxEffectDesc effect;
        effect._seed = 1234u;
        auto &e = effect._emitters.front();
        e._backend = EVfxBackend::kGpu;
        e._space = EVfxSimulationSpace::kWorld;
        e._capacity = capacity;
        e._duration = 4.0f;
        e._bounds = VfxEmitterBounds{Vector3f(-16.0f), Vector3f(16.0f)};
        e._emission._rate = 0.0f;
        e._emission._bursts = {{burst_time, burst}};
        e._initialize._lifetime = {lifetime, lifetime};
        e._initialize._speed = {0.0f, 0.0f};
        e._initialize._size_x = e._initialize._size_y = {0.5f, 0.5f};
        e._initialize._color = Vector4f(0.5f, 0.25f, 0.125f, 0.1f);
        e._renderers.front()._blend = EVfxBlendMode::kAdditive;
        e._renderers.front()._sort = EVfxSortMode::kNone;
        return effect;
    }

    void FinishGpuFrame()
    {
        auto &graphics = GraphicsContext::Get();
        graphics.EndFrame();
        graphics.WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
    }

    void FlushReadbacks()
    {
        // A buffer readback callback retires on subsequent native frame processing.
        // This is an intentionally synchronous smoke oracle, not a steady-state runtime path.
        for (u32 i = 0; i < 4u; ++i)
            FinishGpuFrame();
    }

    GpuParticleState ParticleState(const VfxGpuRuntime::Readback &readback, u32 index)
    {
        GpuParticleState p{};
        Require((static_cast<size_t>(index) + 1u) * sizeof(p) <= readback._particles.size(),
                "GPU particle readback has not completed or slot is invalid");
        std::memcpy(&p, readback._particles.data() + index * sizeof(p), sizeof(p));
        return p;
    }

    VfxGpuRuntime::Readback VerifyPool(VfxGpuRuntime &runtime, u32 capacity, u32 alive, u32 spawned, u32 died, u32 dropped, StringView label)
    {
        FlushReadbacks();
        auto rb = runtime.LatestReadback();
        Require(rb._counts.size() == 16u && rb._alive.size() == capacity && rb._free.size() == capacity &&
                rb._particles.size() == capacity * sizeof(GpuParticleState), "GPU counter/alive/free/state readbacks incomplete");
        WriteText(s_output_root / (String(label) + ".json"),
                  std::format("{{\"epoch\":{},\"alive\":{},\"free\":{},\"requested\":{},\"accepted\":{},\"died_tick\":{},\"dropped_tick\":{},"
                              "\"invalid_tick\":{},\"serial_lo\":{},\"serial_hi\":{},\"spawned_total\":{},\"died_total\":{},\"dropped_total\":{}}}",
                              rb._epoch, rb._counts[0], rb._counts[2], rb._counts[3], rb._counts[4], rb._counts[5], rb._counts[6],
                              rb._counts[7], rb._counts[8], rb._counts[9], rb._counts[13], rb._counts[14], rb._counts[15]));
        Require(rb._counts[0] == alive && rb._counts[2] == capacity - alive && rb._counts[7] == 0 &&
                rb._counts[13] == spawned && rb._counts[14] == died && rb._counts[15] == dropped,
                "GPU alive/free/spawn/death/drop invariants failed; inspect " + String(label));
        Require(rb._counts[8] == spawned && rb._counts[9] == 0u, "GPU serial was not advanced only by accepted births");
        Vector<u8> slots(capacity, 0u);
        Vector<u8> serials(spawned, 0u);
        for (u32 i = 0; i < alive; ++i)
        {
            const u32 slot = rb._alive[i];
            Require(slot < capacity && !slots[slot], "GPU alive slot duplicated or out of range");
            slots[slot] = 1u;
            auto particle = ParticleState(rb, slot);
            Require(particle._serial_hi == 0u && particle._serial_lo < spawned && !serials[particle._serial_lo],
                    "GPU alive particle serial duplicated or out of range");
            serials[particle._serial_lo] = 1u;
            Require(std::isfinite(particle._age) && particle._age >= 0.0f && particle._age < particle._lifetime &&
                    std::isfinite(particle._position[0]) && std::isfinite(particle._position[1]) && std::isfinite(particle._position[2]),
                    "GPU alive particle contains invalid state");
        }
        for (u32 i = 0; i < capacity - alive; ++i)
        {
            const u32 slot = rb._free[i];
            Require(slot < capacity && !slots[slot], "GPU free stack repeated/live/out of range");
            slots[slot] = 1u;
        }
        Require(std::all_of(slots.begin(), slots.end(), [](u8 slot) { return slot == 1u; }), "GPU alive/free partition has holes");
        return rb;
    }

    ECS::VfxRuntimeSnapshot Snapshot(SceneFixture &fixture)
    {
        ECS::VfxRuntimeSnapshot snapshot;
        String error;
        Require(fixture._system->Inspect(fixture._scene->GetRegister(), fixture._entity, snapshot, error),
                "GPU runtime Inspect failed: " + error);
        Require(snapshot._gpu_backend && snapshot._available, "GPU backend identity is not available");
        return snapshot;
    }

    VfxGpuTelemetry Telemetry(SceneFixture &fixture)
    {
        auto snapshot = Snapshot(fixture);
        Require(snapshot._gpu_emitters.size() == 1u, "expected exactly one generation-qualified emitter telemetry record");
        return snapshot._gpu_emitters.front();
    }

    VfxGpuTelemetry RequireCompleted(SceneFixture &fixture, u64 tick, u32 expected_alive)
    {
        const auto snapshot = Snapshot(fixture);
        Require(snapshot._gpu_counts_available && snapshot._gpu_emitters.size() == 1u,
                "asynchronous GPU counts have not completed");
        const auto telemetry = snapshot._gpu_emitters.front();
        Require(telemetry._scheduled_valid && telemetry._submitted_valid && telemetry._completed_valid &&
                telemetry._actual_counts_available && telemetry._scheduled_tick == tick &&
                telemetry._submitted_tick == tick && telemetry._completed_tick == tick,
                "completed GPU tick differs from requested simulation tick");
        Require(telemetry._alive == expected_alive && telemetry._free_count + telemetry._alive == telemetry._capacity &&
                telemetry._invalid == 0u && snapshot._diagnostics._alive == expected_alive,
                "completed GPU count partition disagrees with Scene Inspect");
        Require(telemetry._allocation_sampled && telemetry._allocation_coverage_complete &&
                telemetry._allocation_sample_logical_bytes == telemetry._logical_bytes && telemetry._allocation_buffer_count == 6u &&
                telemetry._managed_allocation_count == telemetry._allocation_buffer_count &&
                telemetry._managed_committed_bytes + telemetry._managed_placed_bytes >= telemetry._logical_bytes,
                "opt-in managed persistent allocation sample is missing or disagrees with expected six distinct buffers");
        const auto receipt_dir = s_output_root / "managed-allocation-receipts";
        fs::create_directories(receipt_dir);
        WriteText(receipt_dir / std::format("{}-{}-{}.json", telemetry._emitter_id.ToString(), telemetry._epoch, tick),
            std::format(R"({{"epoch":{},"completed_tick":{},"sample_frame":{},"logical_bytes":{},"managed_placed_bytes":{},"managed_committed_bytes":{},"allocation_count":{},"resident_bytes":null}})",
                        telemetry._epoch, tick, telemetry._allocation_sample_frame, telemetry._allocation_sample_logical_bytes,
                        telemetry._managed_placed_bytes, telemetry._managed_committed_bytes, telemetry._managed_allocation_count));
        return telemetry;
    }

    void RunM2Cases(NativeMessageState &messages, std::unique_ptr<D3DMessageProbe> &probe, const fs::path &report)
    {
        auto &graphics = GraphicsContext::Get();
        FinishGpuFrame();
        probe = std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics), messages, report);
        VfxGpuRuntime runtime;
        runtime.SetReadbackEnabled(true);

        // Before any native GPU submission there is no actual count, even for valid tick zero.
        auto effect = Effect(16u, 1u, 0.025f);
        effect._emitters.front()._loop = true;
        {
            runtime.SetReadbackEnabled(false);
            SceneFixture fixture("M2AllocationOptOut", effect, false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            FlushReadbacks();
            Require(!Telemetry(fixture)._allocation_sampled, "ordinary GPU dispatch sampled physical allocations without opt-in");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
            runtime.SetReadbackEnabled(true);
        }
        {
            SceneFixture fixture("M2TelemetryDrain", effect, false);
            fixture.Update(0.0f);
            auto before = Telemetry(fixture);
            Require(before._scheduled_valid && before._scheduled_tick == 0u && !before._completed_valid &&
                    !Snapshot(fixture)._gpu_counts_available, "unsubmitted initial tick was reported as GPU-complete");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            // Restart while previous native readback belongs to the old generation. Completing the
            // old submission must not mutate the new mailbox, even if a live old callback survives.
            fixture.Control(ECS::EVfxPlaybackAction::kRestart);
            fixture.Update(0.0f);
            auto restarted = Telemetry(fixture);
            Require(restarted._epoch != before._epoch && !restarted._completed_valid,
                    "restart did not allocate a new unknown generation");
            FlushReadbacks();
            Require(!Telemetry(fixture)._completed_valid && !Snapshot(fixture)._gpu_counts_available,
                    "stale GPU callback completed a new generation");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16, 1, 1, 0, 0, "m2-restart-completed");
            RequireCompleted(fixture, 0, 1);

            fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16, 1, 1, 0, 0, "m2-before-drain");
            RequireCompleted(fixture, 1, 1);
            fixture.Control(ECS::EVfxPlaybackAction::kStopEmitting);
            fixture.Update(1.0f/60.0f);
            Require(Snapshot(fixture)._state == EVfxInstanceState::kDraining, "drain finished before native zero count");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            Require(Snapshot(fixture)._state == EVfxInstanceState::kDraining, "submission alone completed drain");
            VerifyPool(runtime, 16, 0, 1, 1, 0, "m2-completed-drain");
            const auto dead = RequireCompleted(fixture, 2, 0);
            fixture.Update(0.0f);
            auto final = Snapshot(fixture);
            Require(final._state == EVfxInstanceState::kFinished && final._gpu_counts_available &&
                    final._gpu_emitters.front()._epoch == dead._epoch && final._gpu_emitters.front()._completed_tick == 2,
                    "completed actual zero did not finish/retain final telemetry");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            Require(runtime.GetDiagnostics()._pool_count == 0 && runtime.GetDiagnostics()._logical_pool_bytes == 0,
                    "drained generation retained native pool");
        }

        // Actual GPU fixed-step parity under three different incoming owner/render rates.
        // Every incoming frame is submitted, not just the final combined timeline.
        GpuParticleState reference{};
        for (const u32 fps: {30u,60u,120u})
        {
            auto movement = Effect(16,1,4.0f);
            auto &emitter = movement._emitters.front();
            emitter._initialize._speed = {.4f,.4f};
            emitter._initialize._direction = Vector3f(1,0,0);
            emitter._update._acceleration = Vector3f(.25f,0,0);
            emitter._update._drag = .1f;
            SceneFixture fixture(std::format("M2Fps{}", fps), movement, false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime,16,1,1,0,0,std::format("m2-fps{}-init",fps));
            runtime.SetReadbackEnabled(false);
            for (u32 frame=0; frame<fps/2; ++frame)
            {
                fixture.Update(1.0f/static_cast<f32>(fps));
                runtime.SetReadbackEnabled(frame+1 == fps/2);
                runtime.BeginFrame();
                runtime.PrepareScene(*fixture._scene);
                FinishGpuFrame();
            }
            const auto rb = VerifyPool(runtime,16,1,1,0,0,std::format("m2-fps{}-final",fps));
            const auto state = ParticleState(rb, rb._alive[0]);
            RequireCompleted(fixture, 30u, 1);
            Require(std::abs(state._age-.5f)<1e-4f, "FPS fixture age did not reach the same fixed tick");
            if (fps == 30)
                reference = state;
            else
                for (u32 axis=0; axis<3; ++axis)
                    Require(std::abs(reference._position[axis]-state._position[axis]) < 1e-5f &&
                            std::abs(reference._velocity[axis]-state._velocity[axis]) < 1e-5f,
                            "30/60/120 FPS incoming frame grouping changed actual GPU motion");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
            runtime.SetReadbackEnabled(true);
        }

        // Same asset identity, real authoring publication + save + reload, changed capacity.
        {
            auto initial = Effect(16,1,4.0f);
            initial._emitters.front()._initialize._shape._type = EVfxShape::kBox;
            initial._emitters.front()._initialize._shape._size = Vector3f(1.f);
            SceneFixture fixture("M2Reload", initial, false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            auto old = VerifyPool(runtime,16,1,1,0,0,"m2-reload-old");
            auto old_state = ParticleState(old,old._alive[0]);
            const auto old_telemetry = RequireCompleted(fixture,0,1);
            auto &resources = AssetSystem::Get();
            auto &registry = fixture._scene->GetRegister();
            auto *component = registry.GetComponent<ECS::VfxComponent>(fixture._entity);
            const auto guid = component->_asset_guid;
            const auto handle = resources.GetHandle<VfxAsset>(guid);
            auto held_old_snapshot = handle.Resolve();
            Require(held_old_snapshot && held_old_snapshot->GetDescription()._emitters.front()._capacity == 16, "old asset snapshot missing");
            const auto revision = handle.GetRevision();
            auto changed = initial;
            changed._emitters.front()._capacity = 256;
            changed._emitters.front()._emission._bursts = {{0.0f, 2u}};
            auto candidate = MakeRef<VfxAsset>("M2Reload");
            candidate->SetDescription(changed);
            String error;
            Require(resources.Authoring().PublishEditedAsset(guid, std::static_pointer_cast<Object>(candidate),
                        resources.Authoring().EditState(guid)._revision, revision, error), "real VFX authoring publish failed: " + error);
            Require(resources.Authoring().Save(guid), "real VFX authoring save failed");
            const auto pre_reload_revision=handle.GetRevision();
            Require(resources.ReloadAsset(guid) && handle.GetRevision()>pre_reload_revision,
                    "real asset reload at standalone destructive boundary did not publish");
            Require(held_old_snapshot->GetDescription()._emitters.front()._capacity==16 &&
                    handle.Resolve()->GetDescription()._emitters.front()._capacity==256,
                    "same-identity hot reload mutated held old snapshot");
            fixture.Update(0.0f);
            const auto unknown = Telemetry(fixture);
            Require(unknown._epoch != old_telemetry._epoch && unknown._capacity == 256 &&
                    !unknown._completed_valid && unknown._snapshot_revision > old_telemetry._snapshot_revision,
                    "same scene hot reload reused old GPU epoch/capacity");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            auto reloaded = VerifyPool(runtime,256,2,2,0,0,"m2-reload-new");
            const auto reloaded_telemetry = RequireCompleted(fixture,0,2);
            Require(runtime.GetDiagnostics()._pool_count==1 && reloaded._epoch != old._epoch,
                    "old pool still resident as active after reload");
            // Component override restarts without touching the asset description/identity.
            component->_has_seed_override = true;
            component->_seed_override = 987654u;
            const auto previous_revision = handle.GetRevision();
            fixture.Update(0.0f);
            Require(Telemetry(fixture)._epoch != reloaded_telemetry._epoch && !Telemetry(fixture)._completed_valid,
                    "component seed override failed to invalidate epoch");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            auto seed = VerifyPool(runtime,256,2,2,0,0,"m2-component-seed");
            RequireCompleted(fixture,0,2);
            Require(ParticleState(seed,seed._alive[0])._seed != old_state._seed && handle.GetRevision()==previous_revision,
                    "component seed override did not change random state or mutated asset");

            // Healthy device logical invalidation/re-enable test, not actual removal injection.
            const auto old_device = Telemetry(fixture);
            runtime.InvalidateDeviceResources();
            Require(runtime.GetDiagnostics()._pool_count==0 && Telemetry(fixture)._restart_required,
                    "device invalidation failed to retire native pools or notify owner");
            fixture.Update(0.0f);
            const auto fresh = Telemetry(fixture);
            Require(fresh._epoch != old_device._epoch && !fresh._completed_valid, "device restart reused old completed epoch");
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            Require(runtime.GetDiagnostics()._pool_count==0, "invalidated backend allocated before explicit restore");
            runtime.ResumeAfterDeviceRestore();
            // If the runtime consumed the new initial plan while invalidated, this will detect the lost birth.
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime,256,2,2,0,0,"m2-restored");
            RequireCompleted(fixture,0,2);
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
            Require(runtime.GetDiagnostics()._pool_count==0 && runtime.GetDiagnostics()._logical_pool_bytes==0, "explicit release leaked active pool");
        }

        {
            SceneFixture fixture("M2WeakScene", Effect(16,1), false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime,16,1,1,0,0,"m2-weak-scene");
            auto weak = std::weak_ptr<SceneManagement::Scene>(fixture._scene);
            fixture._scene.reset();
            Require(weak.expired(), "GPU runtime unexpectedly retained Scene ownership");
            runtime.BeginFrame();
            Require(runtime.GetDiagnostics()._pool_count==0 && runtime.GetDiagnostics()._logical_pool_bytes==0,
                    "weak scene token did not retire native runtime pool");
        }
        // Real Scene::Shutdown uses the production pipeline instance's runtime release hook.
        {
            // Bare Application does not install a pipeline; register the same production owner used by Editor/Player.
            // Scoped destructor unregisters it, including exception paths.
            auto pipeline = std::make_unique<RenderPipeline>();
            RenderPipeline::Register(pipeline.get());
            Require(pipeline && pipeline->GetVfxGpuRuntime(), "application does not own production GPU VFX runtime");
            auto &owned_runtime = *pipeline->GetVfxGpuRuntime();
            owned_runtime.SetReadbackEnabled(true);
            SceneFixture fixture("M2SceneShutdown", Effect(16,1), false);
            fixture.Update(0.0f);
            owned_runtime.BeginFrame();
            owned_runtime.PrepareScene(*fixture._scene);
            VerifyPool(owned_runtime,16,1,1,0,0,"m2-scene-shutdown");
            Require(owned_runtime.GetDiagnostics()._pool_count==1, "production runtime pool missing before Scene shutdown");
            SceneManagement::SceneShutdownContext shutdown;
            fixture._scene->Shutdown(shutdown);
            Require(owned_runtime.GetDiagnostics()._pool_count==0 && owned_runtime.GetDiagnostics()._logical_pool_bytes==0,
                    "Scene::Shutdown did not release production runtime pool");
            owned_runtime.SetReadbackEnabled(false);
            FlushReadbacks();
            GraphicsContext::Get().WaitForGpu();
        }
        FlushReadbacks();
    }
}// namespace
int wmain(int argc, wchar_t **argv)
{
    TestLogScope log_scope;
    Application app;
    bool app_initialized = false;
    NativeMessageState native_messages;
    std::unique_ptr<D3DMessageProbe> native_probe;
    try
    {
        Require(argc == 3 || argc == 4, "usage: VfxGpuM2LifecycleSmoke <fresh-output-directory> <engine-res-root> [M1-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxGpuM2LifecycleSmoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuM2LifecycleSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuM2LifecycleSmoke requires a fresh artifact directory");
        s_output_root = output;
        fs::create_directories(output / L"Engine");
        WriteText(output / "engine-resource-root.txt", engine_res.generic_string());
        fs::create_directories(output / L"project" / L"Assets");
        fs::create_directories(output / L"project" / L"Library");
        fs::current_path(output);
        WriteText(output / L"project" / L"Library" / L"AssetDatabase.json", R"({"assets":[]})");
        WriteText(output / L"project" / L"Smoke.ailuproject",
                  R"({"_file_version":1,"_project_name":"VFX Render Smoke",)"
                  R"("_project_guid":"a1f0c02a-475a-4237-9736-a31fa182ed2f","_startup_scene":"Assets/Scenes/Smoke.almap"})");
        WriteText(output / L"Engine" / L"assetdb.alasset", R"({"assets":[]})");
        WriteText(output / L"EngineConfig.json",
                  R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,"MaxRenderObjectPerTask":512,"isMultiThreadRender":false,
                     "enable_graphics_job":false,"EnableCpuStateBatchedSubmission":true,"EnableIncrementalGraphicsBinding":true,
                     "_enable_d3d12_debug_layer":true,"_enable_async_pso_compilation":false,"_enable_rdc":false,"_enable_pix":false})");
        if (argc == 4)
        {
            const fs::path seed = fs::weakly_canonical(fs::path(argv[3]));
            const fs::path m1_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan");
            const auto rel = seed.lexically_relative(m1_root);
            Require(!rel.empty() && !rel.is_absolute() && *rel.begin() != L".." && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing isolated VFX artifact source");
            fs::create_directories(output / "Cache");
            fs::copy(seed / "shader_artifacts", output / "Cache" / "shader_artifacts", fs::copy_options::recursive);
            WriteText(output / "cache-seed.txt", seed.generic_string());
        }
        Application::SetAppCachePath((output / L"Cache").wstring());
        const fs::path native_report = output / L"D3D12Validation.json";
        Require(std::getenv("AILU_D3D12_VALIDATION_REPORT") == nullptr, "another native validation capture was configured");
        Application::SetEngineConfigPath((output / L"EngineConfig.json").wstring());
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        Require(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "DX12 debug layer is unavailable");
        debug->EnableDebugLayer();
        ApplicationDesc app_desc;
        app_desc._window_width = app_desc._window_height = app_desc._gameview_width = app_desc._gameview_height = 64u;
        ApplicationInitContext init;
        init._project_file_path = (output / L"project" / L"Smoke.ailuproject").wstring();
        init._runtime_engine_root = engine_res.wstring();
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._batch = true;
        init._enable_audio = false;
        Require(app.Initialize(app_desc, init) == 0, "DX12 offscreen application initialization failed");
        app_initialized = true;
        Require(!g_engine_config._enable_async_pso_compilation,
                "controlled pixel fixture requires synchronous PSO compilation before native capture");
        app.SetMultiThreadRendering(false);
        Profiler::Initialize();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        JobSystem::Get().Wait();
        GraphicsContext::Get().WaitForGpu();
        RunM2Cases(native_messages, native_probe, native_report);
        Require(!native_messages.HasErrors(), "D3D12 debug layer reported a resource/state error while executing VFX passes");
        GraphicsContext::Get().WaitForGpu();
        native_probe->Finish();
        native_probe.reset();
        app.Finalize();
        app_initialized = false;
        Require(!native_messages.HasErrors(), "native VFX execution produced an error or an unclassified warning; inspect message log");
        const u64 native_message_count = native_messages._seen.load();
        const u64 cache_miss_warnings = native_messages._cache_misses;
        Require(native_message_count == native_messages._warnings && native_message_count == cache_miss_warnings + native_messages._fixture_clear_warnings,
                "native validation classification does not account for every captured message");
        std::ifstream native_file(native_report, std::ios::binary);
        const String native_text((std::istreambuf_iterator<char>(native_file)), std::istreambuf_iterator<char>());
        const bool native_callback_transport = native_text.find(R"("transport":"info_queue_callback")") != String::npos;
        const fs::path report_path = output / L"VfxGpuM2LifecycleSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(
            R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"native_transport":"{}",)json"
            R"json("native_messages":{},"native_errors":0,"actual_fence_telemetry":true,"restart_stale_mailbox":true,)json"
            R"json("stop_emitting_completed_zero":true,"fixed_tick_fps_30_60_120":true,"asset_author_reload_capacity":true,)json"
            R"json("component_seed_override":true,"explicit_scene_release":true,"weak_scene_release":true,"scene_shutdown_hook":true,)json"
            R"json("device_logical_invalidate_restore":true,"managed_allocation_sample_opt_in":true,"resident_bytes":"UNAVAILABLE",)json"
            R"json("actual_device_removal":"NOT_RUN","visual_acceptance":"NOT_RUN"}})json",
            native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuM2LifecycleSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuM2LifecycleSmoke FAIL: " << error.what() << '\n';
        if (native_probe) try
            {
                native_probe->Finish();
            }
            catch (const std::exception &capture_error)
            {
                std::cerr << "Native capture failure: " << capture_error.what() << '\n';
            }
        native_probe.reset();
        if (app_initialized) app.Finalize();
        if (native_messages.HasErrors())
        {
            std::lock_guard lock(native_messages._mutex);
            for (const String &message: native_messages._errors) std::cerr << "D3D12: " << message << '\n';
        }
        return 1;
    }
}
