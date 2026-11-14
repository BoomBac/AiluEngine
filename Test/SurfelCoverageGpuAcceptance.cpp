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

class LightingAcceptanceApp final : public Application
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


int wmain(int argc, wchar_t **argv)
{
    if (argc < 5) return 2;
    pow2::Assert::SetLoggingHandler(); LogMgr::Init(); Application::SetEngineConfigPath(argv[3]);
    Microsoft::WRL::ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    const bool blocker_mode = argc > 5 && std::wstring(argv[5]) == L"blocker";
    LightingAcceptanceApp app; app._target_hz = 60u;
    ApplicationInitContext init; init._project_file_path = argv[1]; init._runtime_engine_root = argv[4]; init._enable_audio = false; init._batch = true;
    ApplicationDesc desc; desc._window_width = desc._gameview_width = 768u; desc._window_height = desc._gameview_height = 384u;
    if (app.Initialize(desc, init) != 0) return 3;
    GpuResourceRegistry::Get().Sync(g_pGfxContext->GetFenceValueGPU()); app.SetMultiThreadRendering(false);
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
    auto *context = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext);
    context->GetDevice()->QueryInterface(IID_PPV_ARGS(&queue)); context->DebugMessagePreservation()->store(true);
    if (queue) { queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false); queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false); }
    auto camera_a = MakeScope<Camera>(2.0f, .1f, 300.0f), camera_b = MakeScope<Camera>(2.0f, .1f, 300.0f);
    const auto pose = [](Camera &camera, Vector3f position, bool back)
    {
        camera.SetLens(60, 2, .1f, 300); camera.Position(position); camera.Rotation(back ? Quaternion(0, 1, 0, 0) : Quaternion(0, 0, 0, 1));
        camera.MarkDirty(); camera.RecalculateMatrix(); camera.OutputSize(768, 384); camera._postprocess_enabled = false; camera._is_render_sky_box = false;
    };
    pose(*camera_a, {0, 0, 0}, false); pose(*camera_b, {1, 0, 0}, true);
    Camera::sScene = Camera::sMain = Camera::sCurrent = camera_a.get();
    auto pipeline = MakeScope<RenderPipeline>(); RenderPipeline::Register(pipeline.get());
    auto target_a = RenderTexture::Create(768u, 384u, "CoverageA", ERenderTargetFormat::kDefaultHDR);
    auto target_b = RenderTexture::Create(768u, 384u, "CoverageB", ERenderTargetFormat::kDefaultHDR);
    auto probe_target = RenderTexture::Create(64u, "CoverageProbe", ERenderTargetFormat::kDefaultHDR, false, false, false);
    auto scene = MakeRef<Scene>("CoverageRoom"), scene_b = MakeRef<Scene>("OtherScene"); auto mesh = MakeQuad();
    auto white = Material::CreateStandard("CoverageWhite"), bright = Material::CreateStandard("CoverageBright");
    for (auto material : {white, bright})
    {
        material->SetCullMode(ECullMode::kNone); material->SetInt("_SamplerMask", 0);
        material->SetVector("_AlbedoValue", Vector4f(.8f, .8f, .8f, 1));
    }
    bright->SetVector("_EmissionValue", Vector4f(1, 1, 1, 1));
    ECS::Entity gi_entity{};
    for (auto current : {scene, scene_b})
    {
        const auto entity = current->AddObject("GI"); if (current == scene) gi_entity = entity;
        auto &gi = current->GetRegister().AddComponent<ECS::SurfelGIComponent>(entity);
        gi._debug_draw_surfels = false; gi._max_surfel_count = 2048u; gi._rays_per_surfel = 4u;
        gi._max_lighting_updates_per_frame = 256u; gi._max_spawn_per_frame = 64u; gi._lighting_max_ray_distance = 15.0f;
        gi._base_cell_size = .5f; gi._grid_resolution = 16u; gi._target_pixel_radius = 6.0f;
        const auto env_entity = current->AddObject("Environment");
        auto &env = current->GetRegister().AddComponent<ECS::EnvironmentComponent>(env_entity); env._intensity = 0.0f; env._render_sky = false;
        const auto add = [&](Vector3f position, Vector3f scale, Quaternion rotation, Ref<Material> mat)
        {
            const auto object = current->AddObject(mesh, mat); auto *transform = current->GetRegister().GetComponent<ECS::TransformComponent>(object);
            transform->SetLocalPosition(position + (current == scene_b ? Vector3f(0, 10, 0) : Vector3f::kZero));
            transform->SetLocalScale(scale); transform->SetLocalRotation(rotation);
        };
        add({0, 0, 3}, {6, 6, 1}, {0, 0, 0, 1}, white);
        add({0, 0, -3}, {6, 6, 1}, {0, 1, 0, 0}, bright);
        add({0, -3, 0}, {6, 6, 1}, {.70710678f, 0, 0, .70710678f}, white);
        add({0, 3, 0}, {6, 6, 1}, {-.70710678f, 0, 0, .70710678f}, white);
        add({-3, 0, 0}, {6, 6, 1}, {0, -.70710678f, 0, .70710678f}, white);
        add({3, 0, 0}, {6, 6, 1}, {0, .70710678f, 0, .70710678f}, white);
    }
    ECS::Entity blocker_entity = ECS::kInvalidEntity;
    if (blocker_mode)
    {
        blocker_entity = scene->AddObject(mesh, white);
        auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(blocker_entity);
        transform->SetLocalPosition({0, 0, 1.5f}); transform->SetLocalScale({1.2f, 1.2f, 1.0f});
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
    timeline << "local_frame,engine_frame,wall_seconds,phase,stats_frame,sequence,eligible,updated,rays,max_age\n";
    u32 frames = 0u; const bool short_run = argc > 5 && std::wstring(argv[5]) == L"short";
    const bool image_order_run = argc > 5 && std::wstring(argv[5]) == L"order-images";
    const bool order_run = image_order_run || (argc > 5 && std::wstring(argv[5]) == L"order");
    const bool stats = argc > 5 && (std::wstring(argv[5]) == L"stats" || (order_run && !image_order_run) || blocker_mode);
    const auto start = std::chrono::steady_clock::now();
    app._skin = []() {};
    app._step = [&]()
    {
        ++frames; state._frame = frames;
        const u32 last_capture_frame = short_run ? 480u : order_run ? 840u : blocker_mode ? 1320u : 4200u;
        if (frames > last_capture_frame + 30u) { app.Stop(); return; }
        // Drain readback/encoding after the fixed final capture; do not change its camera, ROI or sampling window.
        if (frames > last_capture_frame) { state._capture = false; return; }
        if (frames == 181u) pose(*camera_a, {0, 0, 0}, true);
        if (frames == 361u || frames == 421u || frames == 541u) pose(*camera_a, {0, 0, 0}, false);
        if (frames == 391u) pose(*camera_a, {0, 0, 0}, true);
        if (frames == 481u) pose(*camera_a, {100, 0, 0}, false);
        if (frames == 841u)
        {
            pipeline->SetPreviewCamera(nullptr, nullptr); camera_b.reset();
            camera_b = MakeScope<Camera>(2.0f, .1f, 300.0f); pose(*camera_b, {1, 0, 0}, true);
        }
        if (frames == 901u) { SceneMgr::Get().CloseTemporaryScene(); SceneMgr::Get().OpenTemporaryScene(scene_b); pose(*camera_a, {0, 10, 0}, false); }
        if (frames == 961u) { SceneMgr::Get().CloseTemporaryScene(); SceneMgr::Get().OpenTemporaryScene(scene); pose(*camera_a, {0, 0, 0}, false); }
        if (blocker_mode && frames == 1081u) scene->SetEntityEnabled(blocker_entity, false);
        if (frames > 1200u && !blocker_mode)
        {
            const f32 x = 30.0f * std::sin(static_cast<f32>(frames - 1200u) * .01f);
            pose(*camera_a, {x, 0, 0}, (frames / 60u) % 2u != 0u);
        }
        const bool dual = frames >= 601u && frames <= 840u;
        const bool reverse = frames >= 721u;
        pipeline->SetPreviewCamera(nullptr, nullptr);
        Camera::sCurrent = Camera::sMain = Camera::sScene = dual && reverse ? camera_b.get() : camera_a.get();
        if (dual) pipeline->SetPreviewCamera(reverse ? camera_a.get() : camera_b.get(), reverse ? target_a.get() : target_b.get());
        if (frames >= 1021u && frames <= 1080u) pipeline->SetPreviewCamera(camera_b.get(), probe_target.get());
        state._phase = frames <= 180u ? "cold" : frames <= 360u ? "turn" : frames <= 480u ? "return" : frames <= 540u ? "teleport" :
                        frames <= 600u ? "recover" : frames <= 720u ? "dual_ab" : frames <= 840u ? "dual_ba" : frames <= 900u ? "recreate" :
                        frames <= 960u ? "scene_b" : frames <= 1200u ? "scene_a2" : "explore";
        state._capture = frames <= 600u || frames % 60u == 0u;
        if (blocker_mode) { if (frames >= 1081u) state._phase = "reveal"; state._capture = frames >= 1080u; }
        if (order_run) state._capture = dual && ((frames >= 657u && frames <= 720u) || frames >= 777u) && frames % 2u == 0u;
        if (stats) gi_feature->RequestLightingStats();
        const auto snapshot = stats ? gi_feature->LightingStats() : SurfelLightingStats{};
        timeline << frames << ',' << g_pGfxContext->GetFrameCount() << ',' << std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
                 << ',' << state._phase << ',' << snapshot._budget_frame << ',' << snapshot._update_sequence << ',' << snapshot._eligible << ','
                 << snapshot._updated << ',' << snapshot._actual_rays << ',' << snapshot._max_update_age << '\n';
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
    pipeline->SetPreviewCamera(nullptr, nullptr); Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    SceneMgr::Get().CloseTemporaryScene(); scene.reset(); scene_b.reset(); mesh.reset(); white.reset(); bright.reset();
    target_a.reset(); target_b.reset(); probe_target.reset(); pipeline.reset(); RenderPipeline::Register(nullptr);
    camera_a.reset(); camera_b.reset(); app.Finalize(); return errors > 0u ? 1 : 0;
}
