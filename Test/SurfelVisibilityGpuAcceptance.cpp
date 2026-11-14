#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/Profiler.h"
#include "Animation/SkinningSystem.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/Features/SurfelGI.h"
#include "RHI/DX12/D3DContext.h"
#include "Scene/Scene.h"
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <windows.h>
#include <mmsystem.h>
#include <chrono>
#include <thread>
#include <sstream>
#include <array>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;

class VisibilityAcceptanceApp final : public Application
{
public:
    u32 _target_hz = 0u;
    bool _drain_before_step = false;
    double _cpu_frame_ms = 0.0;
    double _resource_ms = 0.0;
    double _scene_ms = 0.0;
    double _render_ms = 0.0;
    double _present_ms = 0.0;
    std::function<void()> _step;
    std::function<void()> _skin;
    void Stop() { _state = EApplicationState::EApplicationState_Exit; }
    void SetBatchMode(bool enabled) { _is_batch_mode = enabled; }
    void Run()
    {
        const bool timer_period = _target_hz > 0u && timeBeginPeriod(1u) == TIMERR_NOERROR;
        const HANDLE frame_timer = _target_hz > 0u
            ? CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS) : nullptr;
        auto deadline = std::chrono::steady_clock::now();
        while (State() != EApplicationState::EApplicationState_Exit)
        {
            if (_target_hz > 0u)
            {
                const auto period = std::chrono::nanoseconds(1000000000ull / _target_hz);
                deadline += period;
                const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - std::chrono::steady_clock::now()).count();
                if (remaining > 0 && frame_timer != nullptr)
                {
                    LARGE_INTEGER due;
                    due.QuadPart = -std::max<int64_t>(1, remaining / 100);
                    if (SetWaitableTimer(frame_timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(frame_timer, 2000u);
                }
                while (std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
                // Preserve the requested cadence across small wake-up jitter; never run a catch-up burst after a long stall.
                if (std::chrono::steady_clock::now() - deadline > period) deadline = std::chrono::steady_clock::now();
            }
            const auto cpu_begin = std::chrono::steady_clock::now();
            if (_drain_before_step && RenderPipeline::Get().NeedWaitForRenderThread() && GetFrameCount() > 0u)
            {
                WaitForRender();
                RenderPipeline::Get().SetRenderThreadFramePending(false);
            }
            _dispatcher.PumpTasks();
            if (!IsOffscreen()) GetWindow().OnUpdate();
            _state = EApplicationState::EApplicationState_Running;
            BeginFrame();
            auto stage_start = std::chrono::steady_clock::now();
            UpdateResources(1.0f / 60.0f);
            _resource_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stage_start).count();
            _step();
            if (State() == EApplicationState::EApplicationState_Exit) break;
            static u32 s_trace = 0u;
            if (s_trace < 5u) std::cout << "UpdateScenes begin " << s_trace << std::endl;
            stage_start = std::chrono::steady_clock::now();
            UpdateScenes(1.0f / 60.0f);
            _scene_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stage_start).count();
            if (s_trace < 5u) std::cout << "RenderFrame begin " << s_trace << std::endl;
            _skin();
            stage_start = std::chrono::steady_clock::now();
            RenderFrame();
            _render_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stage_start).count();
            if (s_trace < 5u) std::cout << "PresentFrame begin " << s_trace << std::endl;
            stage_start = std::chrono::steady_clock::now();
            PresentFrame();
            _present_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - stage_start).count();
            if (s_trace < 5u) std::cout << "EndFrame begin " << s_trace << std::endl;
            EndFrame(); ++s_trace;
            _cpu_frame_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cpu_begin).count();
        }
        if (frame_timer != nullptr) CloseHandle(frame_timer);
        if (timer_period) timeEndPeriod(1u);
    }
};

struct CoverageState
{
    std::filesystem::path _output;
    String _phase;
    u32 _frame = 0u;
    bool _capture = false;
};
class CoveragePass final : public RenderPass
{
public:
    CoveragePass(CoverageState &state) : RenderPass("CoverageReadback"), _state(state) { _event = static_cast<ERenderPassEvent>(999u); }
    void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &data) override
    {
        if (!_state._capture) return;
        const auto color = data._rg_handles._color_target;
        const String name = _state._phase + "_" + std::to_string(_state._frame) + "_" + std::to_string(data._camera->RuntimeId());
        const auto output = _state._output / name;
        graph.AddPass(_name, {}, [color](RDG::RenderGraphBuilder &builder) { builder.Read(color); },
            [color, output, name](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &)
            {
                ImageCaptureSequenceDesc sequence; sequence._output_directory = output.wstring(); sequence._file_prefix = name;
                sequence._frame_count = 1u;
                ImageCaptureTextureDesc source; source._debug_name = name;
                const auto session = ImageCaptureService::BeginSequence(sequence);
                ImageCaptureService::TryCapture(session, *cmd, graph.Resolve<Texture>(color), source);
            });
    }
private:
    CoverageState &_state;
};
class CoverageFeature final : public RenderFeature
{
public:
    CoverageFeature(CoverageState &state) : RenderFeature("CoverageAcceptance"), _pass(state) {}
    void AddRenderPasses(Renderer &renderer, const RenderingData &) override
    {
        renderer.EnqueuePass(&_pass);
        std::erase_if(renderer.GetRenderPasses(), [](const RenderPass *pass)
        {
            const auto &name = pass->GetName();
            return name != "DeferedGeometryPass" && name != "DeferredLightingPass" && name != "CopyDepthPass" &&
                   name != "Surfel Placement" && name != "Surfel Lighting" && name != "Surfel Debug" && name != "CoverageReadback";
        });
    }
private:
    CoveragePass _pass;
};
static Ref<Mesh> MakeQuad()
{
    auto mesh = MakeRef<Mesh>("LightingQuad");
    mesh->SetVertices(Vector<Vector3f>{{-.5f, -.5f, 0}, {-.5f, .5f, 0}, {.5f, .5f, 0}, {.5f, -.5f, 0}});
    mesh->SetNormals(Vector<Vector3f>(4, Vector3f(0, 0, -1)));
    mesh->SetTangents(Vector<Vector4f>(4, Vector4f(0, 0, 0, 0)));
    mesh->SetUVs(Vector<Vector2f>{{0, 1}, {0, 0}, {1, 0}, {1, 1}});
    mesh->SetVerticesCount(4); mesh->AddSubmesh(Vector<u32>{0, 1, 2, 0, 2, 3});
    mesh->SetBounds(Vector<AABB>(2u, AABB(Vector3f(-.5f, -.5f, -.001f), Vector3f(.5f, .5f, .001f))));
    mesh->Apply(); return mesh;
}


static Ref<Mesh> MakeSplitQuad()
{
    auto mesh = MakeRef<Mesh>("VisibilitySplitQuad");
    mesh->SetVertices(Vector<Vector3f>{{-.5f, -.5f, 0}, {-.5f, .5f, 0}, {0, -.5f, 0}, {0, .5f, 0}, {.5f, -.5f, 0}, {.5f, .5f, 0}});
    mesh->SetNormals(Vector<Vector3f>(6, Vector3f(0, 0, -1)));
    mesh->SetTangents(Vector<Vector4f>(6, Vector4f(0, 0, 0, 0)));
    mesh->SetUVs(Vector<Vector2f>{{0, 1}, {0, 0}, {.5f, 1}, {.5f, 0}, {1, 1}, {1, 0}}); mesh->SetVerticesCount(6);
    mesh->AddSubmesh(Vector<u32>{0, 1, 3, 0, 3, 2}); mesh->AddSubmesh(Vector<u32>{2, 3, 5, 2, 5, 4});
    mesh->SetBounds(Vector<AABB>(3u, AABB(Vector3f(-.5f, -.5f, -.001f), Vector3f(.5f, .5f, .001f))));
    mesh->Apply(); return mesh;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 5) return 2;
    pow2::Assert::SetLoggingHandler(); LogMgr::Init(); Application::SetEngineConfigPath(argv[3]);
    Microsoft::WRL::ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    const std::wstring mode = argc > 5 ? argv[5] : L"parallel";
    const bool parallel = mode.rfind(L"parallel", 0u) == 0u;
    const bool seam = mode == L"seam" || mode == L"continuous" || mode == L"submesh" || mode == L"negative";
    VisibilityAcceptanceApp app; app._target_hz = 60u;
    ApplicationInitContext init; init._project_file_path = argv[1]; init._runtime_engine_root = argv[4]; init._enable_audio = false; init._batch = true;
    ApplicationDesc desc; desc._window_width = desc._gameview_width = 512u; desc._window_height = desc._gameview_height = 256u;
    if (app.Initialize(desc, init) != 0) return 3;
    GpuResourceRegistry::Get().Sync(g_pGfxContext->GetFenceValueGPU()); app.SetMultiThreadRendering(false);
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
    auto *context = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext);
    context->GetDevice()->QueryInterface(IID_PPV_ARGS(&queue)); context->DebugMessagePreservation()->store(true);
    if (queue) { queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false); queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false); }
    auto camera = MakeScope<Camera>(2.0f, .001f, 30.0f);
    const auto pose = [&](Vector3f position)
    {
        if (mode == L"grazing") position = {.75f, .3f, -2};
        camera->SetLens(60, 2, .001f, 30); camera->Position(position);
        camera->Rotation(parallel ? Quaternion(0, 0, 0, 1) : Quaternion(.70710678f, 0, 0, .70710678f));
        if (mode == L"grazing") camera->Rotation(Quaternion(.0498137f, 0, 0, .9987585f));
        if (mode == L"parallel_backface" && position.z > 3.0f) camera->Rotation(Quaternion(0, 1, 0, 0));
        camera->MarkDirty(); camera->RecalculateMatrix(); camera->OutputSize(512, 256);
        camera->_postprocess_enabled = false; camera->_is_render_sky_box = false;
    };
    pose(parallel ? Vector3f(0, 0, .5f) : Vector3f(seam ? 0.0f : -.75f, 1.5f, 0)); Camera::sScene = Camera::sMain = Camera::sCurrent = camera.get();
    auto pipeline = MakeScope<RenderPipeline>(); RenderPipeline::Register(pipeline.get());
    auto scene = MakeRef<Scene>("VisibilityParallelPlanes"); auto mesh = MakeQuad(); auto split_mesh = MakeSplitQuad();
    auto white = Material::CreateStandard("VisibilityWhite"), bright = Material::CreateStandard("VisibilityEmitter");
    for (auto material : {white, bright})
    {
        material->SetCullMode(ECullMode::kNone); material->SetInt("_SamplerMask", 0);
        material->SetVector("_AlbedoValue", Vector4f(.8f, .8f, .8f, 1));
    }
    bright->SetVector("_EmissionValue", Vector4f(1, 1, 1, 1));
    auto red = Material::CreateStandard("VisibilityRedEmitter"); red->SetCullMode(ECullMode::kNone); red->SetInt("_SamplerMask", 0);
    red->SetVector("_EmissionValue", Vector4f(1, 0, 0, 1));
    const auto entity = scene->AddObject("GI"); auto &gi = scene->GetRegister().AddComponent<ECS::SurfelGIComponent>(entity);
    gi._enabled = !(argc > 6 && std::wstring(argv[6]) == L"off");
    gi._debug_draw_surfels = false; gi._max_surfel_count = 4096u; gi._rays_per_surfel = 8u;
    gi._max_lighting_updates_per_frame = 1024u; gi._max_spawn_per_frame = 64u; gi._lighting_max_ray_distance = 15.0f;
    gi._base_cell_size = .5f; gi._grid_resolution = 16u; gi._target_pixel_radius = 6.0f;
    const auto env_entity = scene->AddObject("Environment");
    auto &env = scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(env_entity); env._intensity = 0.0f; env._render_sky = false;
    const auto add = [&](Vector3f position, Vector3f scale, Quaternion rotation, Ref<Material> material)
    {
        const auto object = scene->AddObject(mesh, material); auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(object);
        transform->SetLocalPosition(position); transform->SetLocalScale(scale); transform->SetLocalRotation(rotation); return object;
    };
    auto black = Material::CreateStandard("VisibilityBlack"); black->SetCullMode(ECullMode::kNone); black->SetInt("_SamplerMask", 0);
    black->SetVector("_AlbedoValue", Vector4f(0, 0, 0, 1));
    if (parallel)
    {
        add({0, 0, 0}, {4, 4, 1}, {0, 1, 0, 0}, bright);
        add({0, 0, 2.95f}, {4, 4, 1}, {0, 0, 0, 1}, white);
        add({0, 0, 3}, {4, 4, 1}, {0, 0, 0, 1}, white);
        if (mode == L"parallel_color") add({0, 0, 2.96f}, {4, 4, 1}, {0, 1, 0, 0}, red);
    }
    else
    {
        const Quaternion floor_rotation(.70710678f, 0, 0, .70710678f);
        if (mode == L"seam")
        {
            add({-2, 0, 0}, {4, 8, 1}, floor_rotation, white);
            add({2, 0, 0}, {4, 8, 1}, floor_rotation, white);
        }
        else if (mode == L"submesh")
        {
            const auto object = scene->AddObject(split_mesh, Vector<Ref<Material>>{white, white});
            auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(object);
            transform->SetLocalScale({8, 8, 1}); transform->SetLocalRotation(floor_rotation);
        }
        else add({0, 0, 0}, {mode == L"negative" ? -8.0f : 8.0f, 8, 1}, floor_rotation, white);
        add(seam ? Vector3f(0, 2, 0) : mode == L"groove" ? Vector3f(-1.5f, 2, 0) : Vector3f(-1, 2, 0),
            seam ? Vector3f(4, 4, 1) : mode == L"groove" ? Vector3f(1, 4, 1) : Vector3f(2, 4, 1),
            {-.70710678f, 0, 0, .70710678f}, bright);
        const Quaternion wall_rotation(0, .70710678f, 0, .70710678f);
        if (mode == L"partition") add({0, 2, 0}, {8, 4, 1}, wall_rotation, black);
        if (mode == L"corner") add({0, 2, -2}, {4, 4, 1}, wall_rotation, black);
        if (mode == L"board") add({0, .6f, 0}, {1, 1.2f, 1}, wall_rotation, black);
        if (mode == L"groove")
        {
            add({-.3f, .9f, 0}, {8, 1.8f, 1}, wall_rotation, black);
            add({.3f, .9f, 0}, {8, 1.8f, 1}, wall_rotation, black);
        }
    }
    SceneMgr::Get().OpenTemporaryScene(scene);
    auto *renderer = pipeline->GetRenderer(); SurfelGIFeature *gi_feature = nullptr;
    for (auto *feature : renderer->GetFeatures())
    {
        feature->SetActive(feature->Name() == "SurfelGI");
        if (feature->Name() == "SurfelGI") gi_feature = static_cast<SurfelGIFeature *>(feature);
    }
    renderer->_is_hiz_active = false;
    CoverageState state; state._output = argv[2]; std::filesystem::create_directories(state._output);
    auto feature = MakeScope<CoverageFeature>(state); renderer->AddFeature(feature.get());
    std::ofstream timeline(state._output / "timeline.csv");
    timeline << "local_frame,engine_frame,phase,stats_frame,sequence,eligible,updated,rays,max_age,cpu_ms,render_ms,"
                "visibility_frame,visibility_checks,visibility_dropped,visibility_blocked,"
                "gpu_gather_filtered_ms,gpu_claim_filtered_ms,gpu_lighting_filtered_ms\n";
    u32 frames = 0u; app._skin = []() {};
    app._step = [&]()
    {
        ++frames; state._frame = frames;
        if (frames > 1230u) { app.Stop(); return; }
        // Keep the fixed final capture window; allow its asynchronous manifest encoding to finish before shutdown.
        if (frames > 1200u) { state._capture = false; return; }
        if (frames == 601u) pose(parallel ? Vector3f(0, 0, mode == L"parallel_backface" ? 3.03f : 2.97f) :
            mode == L"groove" ? Vector3f(0, .6f, 0) : Vector3f(seam ? 0.0f : .75f, 1.5f, 0));
        state._phase = frames <= 600u ? "control" : "blocked";
        state._capture = (frames >= 569u && frames <= 600u) || (frames >= 601u && frames <= 720u) || frames >= 1169u;
        gi_feature->RequestLightingStats(); const auto snapshot = gi_feature->LightingStats();
        const auto gpu_times = Profiler::Get().GetPassGPUTime();
        const auto gpu_ms = [&](const String &name) { const auto it = gpu_times.find(name); return it == gpu_times.end() ? -1.0f : it->second; };
        timeline << frames << ',' << g_pGfxContext->GetFrameCount() << ',' << state._phase << ',' << snapshot._budget_frame << ','
                 << snapshot._update_sequence << ',' << snapshot._eligible << ',' << snapshot._updated << ',' << snapshot._actual_rays << ','
                 << snapshot._max_update_age << ',' << app._cpu_frame_ms << ',' << app._render_ms << ',' << snapshot._visibility_frame << ','
                 << snapshot._visibility_checks << ',' << snapshot._visibility_dropped << ',' << snapshot._visibility_blocked << ','
                 << gpu_ms("Surfel Visibility Gather") << ',' << gpu_ms("Surfel Candidate Claim") << ',' << gpu_ms("Surfel Lighting Update") << '\n';
        if (frames % 300u == 0u) std::cout << "progress " << frames << std::endl;
    };
    app.Run(); app.SetBatchMode(true); app.SetMultiThreadRendering(false);
    u64 errors = 0u;
    if (queue) for (u64 index = 0u; index < queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
    {
        SIZE_T size = 0u; queue->GetMessage(index, nullptr, &size); Vector<u8> bytes(size);
        auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
        if (SUCCEEDED(queue->GetMessage(index, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        { ++errors; std::cerr << message->ID << ": " << message->pDescription << '\n'; }
    }
    std::cout << "InfoQueue available=" << (queue != nullptr) << " errors=" << errors << " frames=" << frames << std::endl;
    feature->SetActive(false); feature.reset(); app._step = {}; app._skin = {};
    Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    SceneMgr::Get().CloseTemporaryScene(); scene.reset(); mesh.reset(); split_mesh.reset(); white.reset(); bright.reset(); black.reset(); red.reset();
    pipeline.reset(); RenderPipeline::Register(nullptr); camera.reset(); app.Finalize(); return errors > 0u ? 1 : 0;
}
