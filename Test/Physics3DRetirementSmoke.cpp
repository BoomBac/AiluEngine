#include "Framework/Common/Application.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Physics/3D/Physics3DRuntime.h"
#include "Physics/3D/Physics3DSystem.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RenderPipeline.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Scene/Scene.h"
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;
    using namespace Ailu::SceneManagement;
    using Clock = std::chrono::steady_clock;
    constexpr float kFixedDeltaTime = 1.0f / 60.0f;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    class RetirementApplication final : public Application
    {
    public:
        using Application::BeginFrame;
        using Application::EndFrame;
    };

    // Keep the production Render() wait/release and frame-resource paths. Empty camera input avoids scene drawing and image acceptance.
    class RetirementPipeline final : public RenderPipeline
    {
    public:
        void Setup() override
        {
            RenderPipeline::Setup();
            _cameras.clear();
        }
    };

    struct BorrowState
    {
        std::atomic<bool> _entered{false}, _release{false}, _finished{false};
        std::atomic<bool> _valid_before{false}, _valid_after{false}, _worker_thread{false};
        std::atomic<u32> _sequence{0u}, _retire_sequence{0u}, _read_sequence{0u};
        std::atomic<u32> _body_count_after{0u}, _world_count_after{0u};
        std::atomic<u64> _step_count_after{0u};
    };

    struct ReleaseGate
    {
        std::shared_ptr<BorrowState> _state;
        ~ReleaseGate() { _state->_release.store(true); }
    };

    ECS::Entity AddBody(Scene &scene)
    {
        const auto entity = scene.AddObject("RetirementBody");
        auto &registry = scene.GetRegister();
        registry.GetComponent<ECS::TransformComponent>(entity)->SetLocalPosition(Vector3f(0, 5, 0));
        auto &collider = registry.AddComponent<ECS::CCollider>(entity);
        collider._type = ECS::EColliderType::kBox;
        collider._param = Vector3f(0.5f);
        collider._is_trigger = false;
        registry.AddComponent<ECS::CRigidBody>(entity);
        return entity;
    }

    void FinishFrame(RetirementApplication &application, RenderPipeline &pipeline)
    {
        GraphicsContext::Get().EndFrame();
        application.EndFrame(); // Seal the submission frame before joining the streaming render worker.
        pipeline.SetRenderThreadFramePending(true);
        application.WaitForRender();
        pipeline.SetRenderThreadFramePending(false);
        Require(application.State() == EApplicationState::EApplicationState_Running, "Render worker stopped unexpectedly");
    }

    void ExerciseRetirement(RetirementApplication &application, RetirementPipeline &pipeline, Physics3DRuntime &runtime,
                            Scene *borrowed_scene, ECS::Entity entity, const std::function<void()> &retire,
                            const char *kind, u32 iteration, std::ofstream &report)
    {
        auto *system = borrowed_scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
        Require(system != nullptr && system->HasBody(entity) && system->GetBodyCount() == 1u, "Borrowed scene has no real 3D body");
        const u32 body_count_before = system->GetBodyCount();
        const u32 world_count_before = runtime.GetWorldCount();
        const u64 step_count_before = system->GetStepCount();
        Require(world_count_before > 0u, "Borrowed scene has no attached Jolt world");
        // EndFrame may drain shader updates synchronously. Complete startup notifications before submitting deliberately blocked work.
        GraphicsContext::Get().ProcessPendingShaderUpdates();
        auto state = std::make_shared<BorrowState>();
        ReleaseGate release_gate{state};
        const auto main_thread = std::this_thread::get_id();
        // EndFrame normally drains initial shader notifications. Settle them before inserting an intentionally blocked callback.
        GraphicsContext::Get().ProcessPendingShaderUpdates();
        Require(!GraphicsPipelineStateMgr::Get().HasPendingShaderCompiles(), "Initial shader notifications must settle before the retirement gate");
        GraphicsContext::Get().BeginSubmissionFrame(GraphicsContext::Get().GetFrameCount());
        auto command = CommandBufferPool::Get("Physics3D retired Scene borrow");
        command->RecordNativeCallback([state, borrowed_scene, entity, &runtime, main_thread](RHICommandBuffer *)
        {
            state->_worker_thread.store(std::this_thread::get_id() != main_thread);
            auto *borrowed_system = borrowed_scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
            state->_valid_before.store(borrowed_scene->IsValidEntity(entity) && borrowed_system != nullptr && borrowed_system->HasBody(entity));
            state->_entered.store(true);
            const auto deadline = Clock::now() + std::chrono::seconds(10);
            while (!state->_release.load() && Clock::now() < deadline) std::this_thread::yield();
            if (state->_release.load())
            {
                // This read deliberately occurs after ExitPlay/CloseTemporaryScene, while the real recording worker still borrows the Scene.
                borrowed_system = borrowed_scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                const auto *transform = borrowed_scene->GetRegister().GetComponent<ECS::TransformComponent>(entity);
                state->_valid_after.store(state->_retire_sequence.load() != 0u && borrowed_scene->IsValidEntity(entity) &&
                    borrowed_system != nullptr && borrowed_system->HasBody(entity) && transform != nullptr &&
                    std::isfinite(transform->GetLocalPosition().y));
                if (borrowed_system != nullptr)
                {
                    state->_body_count_after.store(borrowed_system->GetBodyCount());
                    state->_step_count_after.store(borrowed_system->GetStepCount());
                }
                state->_world_count_after.store(runtime.GetWorldCount());
                state->_read_sequence.store(state->_sequence.fetch_add(1u) + 1u);
            }
            state->_finished.store(true);
        });
        GraphicsContext::Get().ExecuteCommandBuffer(command);
        CommandBufferPool::Release(command);
        GraphicsContext::Get().EndFrame();
        application.EndFrame();
        pipeline.SetRenderThreadFramePending(true);
        const auto enter_deadline = Clock::now() + std::chrono::seconds(5);
        while (!state->_entered.load() && Clock::now() < enter_deadline) std::this_thread::yield();
        Require(state->_entered.load() && state->_worker_thread.load() && state->_valid_before.load() && !state->_finished.load(),
                "Native callback must be live and held on the real render worker before retirement begins");

        const auto retire_begin = Clock::now();
        retire();
        state->_retire_sequence.store(state->_sequence.fetch_add(1u) + 1u);
        const u32 retained_world_count = runtime.GetWorldCount();
        std::cout << "RETIRE_DIAGNOSTIC kind=" << kind << " iteration=" << iteration << " worlds_before=" << world_count_before
                  << " worlds_retained=" << retained_world_count << " callback_finished=" << state->_finished.load()
                  << " multi_thread=" << application._is_multi_thread_rendering.load() << " retire_ms="
                  << std::chrono::duration<double, std::milli>(Clock::now() - retire_begin).count() << std::endl;
        Require(retained_world_count >= world_count_before, "Retirement released a world before the recording join");
        Require(!state->_finished.load(), "Blocked recording callback expired before the retirement join");
        std::jthread release_worker([state]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            state->_release.store(true);
        });
        const auto wait_begin = Clock::now();
        // Do not call ReleaseRetiredRuntimeScene directly: production Render must wait for this callback and retire its Scene itself.
        pipeline.Render();
        const double wait_ms = std::chrono::duration<double, std::milli>(Clock::now() - wait_begin).count();
        const u32 return_sequence = state->_sequence.fetch_add(1u) + 1u;
        const u32 world_count_after = runtime.GetWorldCount();
        Require(state->_finished.load() && state->_valid_after.load(), "Recording did not safely read the retired Scene/body");
        Require(state->_body_count_after.load() == body_count_before && state->_step_count_after.load() == step_count_before,
                "Retirement changed or advanced the borrowed body during recording");
        Require(state->_world_count_after.load() == retained_world_count && world_count_after + 1u == retained_world_count,
                "Production recording join did not destroy exactly the retired Scene's Jolt world");
        Require(state->_retire_sequence.load() < state->_read_sequence.load() && state->_read_sequence.load() < return_sequence,
                "Retirement/read/join ordering was not observed");
        report << kind << ',' << iteration << ',' << world_count_before << ',' << retained_world_count << ',' << world_count_after << ','
               << body_count_before << ',' << state->_body_count_after.load() << ',' << step_count_before << ','
               << state->_step_count_after.load() << ',' << state->_retire_sequence.load() << ',' << state->_read_sequence.load() << ','
               << return_sequence << ',' << wait_ms << ",1\n" << std::flush;
        FinishFrame(application, pipeline);
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 2 || argc > 3)
    {
        std::cerr << "Usage: Physics3DRetirementSmoke NEW_OUTPUT_DIRECTORY [ITERATIONS=10]\n";
        return 2;
    }
    RetirementApplication application;
    bool initialized = false, log_initialized = false;
    std::atomic<u32> d3d_errors{0u};
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> debug_queue;
    Microsoft::WRL::ComPtr<ID3D12InfoQueue1> debug_observer;
    DWORD debug_callback_cookie = 0u;
    bool debug_callback_registered = false;
    std::unique_ptr<RHI::DX12::D3DDebugMessageCapture> debug_capture;
    std::filesystem::path directory;
    std::ofstream summary;
    try
    {
        directory = std::filesystem::path(argv[1]).lexically_normal();
        const auto normalized = directory.generic_wstring();
        const std::wstring artifact_root = L"F:/AiluEngine/TestArtifacts/";
        Require(directory.is_absolute() && normalized.size() > artifact_root.size() &&
                _wcsnicmp(normalized.c_str(), artifact_root.c_str(), artifact_root.size()) == 0,
                "Output directory must be a task directory under F:/AiluEngine/TestArtifacts/");
        const u32 iterations = argc == 3 ? static_cast<u32>(std::stoul(argv[2])) : 10u;
        Require(iterations >= 2u && iterations <= 1000u, "Iterations must be between 2 and 1000");
        Require(!std::filesystem::exists(directory / L"retirement.csv") && !std::filesystem::exists(directory / L"summary.txt") &&
                !std::filesystem::exists(directory / L"Smoke.ailuproject") && !std::filesystem::exists(directory / L"EngineConfig.json"),
                "Refusing to overwrite retirement evidence");
        std::filesystem::create_directories(directory / L"Assets");
        std::filesystem::create_directories(directory / L"Library");
        Require(!std::filesystem::exists(directory / L"Library/AssetDatabase.json"), "Refusing to overwrite the fixture asset database");
        {
            std::ofstream database(directory / L"Library/AssetDatabase.json");
            database << R"({"assets":[]})";
            Require(database.good(), "Write valid empty project Catalog fixture before normal Application startup");
        }
        std::filesystem::current_path(directory);
        Application::SetAppCachePath((directory / L"Cache").wstring());
        const auto project = directory / L"Smoke.ailuproject", config = directory / L"EngineConfig.json";
        std::ofstream(project) << R"({"_file_version":1,"_project_name":"Physics3D Retirement Smoke",
            "_project_guid":"e95e3ca7-1551-4c0d-b03e-b060f83c828c"})";
        std::ofstream(config) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,
            "MaxRenderObjectPerTask":512,"isMultiThreadRender":true,"enable_graphics_job":true,"_enable_async_pso_compilation":true,
            "_enable_d3d12_debug_layer":true,"_enable_rdc":false,"_enable_pix":false})";
        summary.open(directory / L"summary.txt");
        LogMgr::Init();
        log_initialized = true;
        pow2::Assert::SetLoggingHandler();
        Application::SetEngineConfigPath(config.wstring());
        Microsoft::WRL::ComPtr<ID3D12Debug> debug;
        Require(SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))), "D3D12 debug layer is required for retirement acceptance");
        debug->EnableDebugLayer();
        ApplicationInitContext init;
        init._project_file_path = project.wstring();
        init._enable_audio = false;
        init._batch = true;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        ApplicationDesc desc;
        desc._window_width = desc._gameview_width = 64u;
        desc._window_height = desc._gameview_height = 64u;
        Require(application.Initialize(desc, init) == 0, "Application initialization failed");
        initialized = true;
        auto *runtime = application.GetPhysics3DRuntime();
        Require(runtime != nullptr && runtime->IsInitialized(), "Application has no initialized production Physics3D runtime");
        auto *device = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get()).GetDevice();
        Require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&debug_queue))), "D3D12 debug-message queue is unavailable");
        debug_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false);
        debug_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false);
        const auto observe_errors = [](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID, LPCSTR, void *context)
        {
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR)
            {
                static_cast<std::atomic<u32> *>(context)->fetch_add(1u);
            }
        };
        const char *validation_report = std::getenv("AILU_D3D12_VALIDATION_REPORT");
        if (validation_report != nullptr && *validation_report != '\0')
        {
            // NativeValidation owns the preservation lease and full lifecycle report. Observe without changing its queue/filter state.
            Require(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&debug_observer))),
                    "NativeValidation retirement acceptance requires the read-only InfoQueue1 callback observer");
            Require(SUCCEEDED(debug_observer->RegisterMessageCallback(observe_errors, D3D12_MESSAGE_CALLBACK_IGNORE_FILTERS,
                                                                      &d3d_errors, &debug_callback_cookie)),
                    "Register independent retirement error observer while preserving NativeValidation capture");
            debug_callback_registered = true;
        }
        else
        {
            debug_capture = std::make_unique<RHI::DX12::D3DDebugMessageCapture>(device,
                static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get()).DebugMessagePreservation(), observe_errors, &d3d_errors);
        }
        std::ofstream report(directory / L"retirement.csv");
        report << "kind,iteration,worlds_before_retire,worlds_retained,worlds_after_join,bodies_before,bodies_in_retired_callback,"
                  "steps_before,steps_in_retired_callback,retire_sequence,callback_read_sequence,render_return_sequence,render_wait_ms,worker_thread\n";
        report << std::setprecision(9);
        {
            auto pipeline = std::make_unique<RetirementPipeline>();
            RenderPipeline::Register(pipeline.get());
            struct StopWorker
            {
                Application &_application;
                ~StopWorker() { _application.SetMultiThreadRendering(false); RenderPipeline::Register(nullptr); }
            } stop_worker{application};
            // Establish a real Application frame before enabling the production Render() previous-frame wait gate.
            application.BeginFrame();
            application.EndFrame();
            Require(application.GetFrameCount() > 0u, "Application frame counter did not advance");
            auto source = MakeRef<Scene>("RetirementSource");
            Require(source->GetRegister().GetSystem<ECS::Physics3DSystem>() != nullptr,
                    "Production Scene constructor did not register Physics3DSystem");
            const auto source_entity = AddBody(*source);
            SceneMgr::Get().OpenTemporaryScene(source);
            source.reset();
            application.SetMultiThreadRendering(true);
            for (u32 iteration = 0u; iteration < iterations; ++iteration)
            {
                const auto worlds_before_play = runtime->GetWorldCount();
                SceneMgr::Get().EnterPlayMode();
                auto *scene = SceneMgr::Get().ActiveScene();
                scene->FixedUpdate(kFixedDeltaTime);
                auto *system = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                Require(system != nullptr && system->GetStepCount() > 0u && runtime->GetWorldCount() == worlds_before_play + 1u,
                        "Play clone did not create and step its own production world");
                ExerciseRetirement(application, *pipeline, *runtime, scene, source_entity,
                    [] { SceneMgr::Get().ExitPlayMode(); }, "runtime", iteration, report);
                Require(runtime->GetWorldCount() == worlds_before_play, "Runtime retirement leaked a world");
            }
            for (u32 iteration = 0u; iteration < iterations; ++iteration)
            {
                auto *scene = SceneMgr::Get().ActiveScene();
                scene->EnablePhysics3D(*runtime);
                ECS::Entity entity = source_entity;
                if (iteration != 0u) entity = AddBody(*scene);
                scene->SetPhysics3DSimulating(false);
                scene->GetRegister().GetSystem<ECS::Physics3DSystem>()->Synchronize(scene->GetRegister());
                scene->FixedUpdate(kFixedDeltaTime);
                auto *system = scene->GetRegister().GetSystem<ECS::Physics3DSystem>();
                Require(system != nullptr && system->GetStepCount() == 0u, "Temporary edit scene advanced physics");
                ExerciseRetirement(application, *pipeline, *runtime, scene, entity, []
                {
                    SceneMgr::Get().CloseTemporaryScene();
                    // Render() requires an active Scene; create the next CPU-only edit scene after closing the borrowed one.
                    SceneMgr::Get().OpenTemporaryScene(MakeRef<Scene>("RetirementReplacement", false));
                }, "temporary", iteration, report);
            }
            GraphicsContext::Get().WaitForGpu();
            if (debug_capture)
            {
                debug_capture->Poll();
            }
            Require(d3d_errors.load() == 0u, "D3D12 ERROR/CORRUPTION observed during retirement");
            summary << "runtime_retirements=" << iterations << "\ntemporary_retirements=" << iterations
                    << "\nremaining_active_worlds=" << runtime->GetWorldCount() << "\nD3D12_ERROR_CORRUPTION=" << d3d_errors.load()
                    << "\nJolt_sdk_errors=" << Physics3DRuntime::GetSdkErrorCount()
                    << "\ndebug_transport=" << (debug_capture ? debug_capture->Transport() : "info_queue_callback_observer_with_native_validation")
                    << "\nproduction_render_wait_release=1\nimage_validation=not_performed\n";
        }
        GraphicsContext::Get().WaitForGpu();
        if (debug_capture)
        {
            debug_capture->Finish();
        }
        Require(d3d_errors.load() == 0u, "D3D12 ERROR/CORRUPTION observed at capture finish");
        if (debug_callback_registered)
        {
            Require(SUCCEEDED(debug_observer->UnregisterMessageCallback(debug_callback_cookie)), "Unregister retirement observer before Application shutdown");
            debug_callback_registered = false;
        }
        debug_observer.Reset();
        debug_capture.reset();
        debug_queue.Reset();
        application.Finalize();
        initialized = false;
        Require(Physics3DRuntime::GetLiveSdkAllocationCount() == 0u && Physics3DRuntime::GetSdkErrorCount() == 0u,
                "SDK allocations/errors remain after complete Application shutdown");
        summary << "post_shutdown_sdk_allocations=0\nresult=PASS\n" << std::flush;
        LogMgr::Shutdown();
        log_initialized = false;
        std::cout << "PASS runtime_retirements=" << iterations << " temporary_retirements=" << iterations
                  << " D3D12_ERROR_CORRUPTION=" << d3d_errors.load() << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        if (debug_callback_registered)
        {
            debug_observer->UnregisterMessageCallback(debug_callback_cookie);
            debug_callback_registered = false;
        }
        debug_observer.Reset();
        debug_capture.reset();
        debug_queue.Reset();
        std::cerr << "FAIL: " << error.what() << '\n';
        if (summary) summary << "result=FAIL\nreason=" << error.what() << "\nD3D12_ERROR_CORRUPTION=" << d3d_errors.load() << '\n' << std::flush;
        if (initialized) application.Finalize();
        if (log_initialized) LogMgr::Shutdown();
        return 1;
    }
}
