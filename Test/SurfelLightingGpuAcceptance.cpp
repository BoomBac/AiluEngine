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
        const HANDLE frame_timer = _target_hz > 0u ? CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS) : nullptr;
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

struct LightingCaptureState
{
    WString _output;
    String _phase;
    ECS::SkinningSystem *_skinning = nullptr;
    bool _capture = false;
    bool _isolate = false;
    u32 _count = 1u;
    u32 _interval = 1u;
    ImageCaptureSessionId _session = 0u;
};

class LightingAcceptancePass final : public RenderPass
{
public:
    LightingAcceptancePass(LightingCaptureState &state, bool skin) : RenderPass(skin ? "SurfaceTestSkin" : "SurfaceTestCapture"), _state(state), _skin(skin)
    {
        _event = skin ? static_cast<ERenderPassEvent>(1u) : static_cast<ERenderPassEvent>(301u);
    }
    void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &data) override
    {
        if (_skin)
        {
            if (_state._skinning != nullptr)
            {
                _state._skinning->RecordRenderGraph(graph, data);
                graph.AddVertexBufferReads(_state._skinning->GetRenderGraphOutputHandles());
            }
            return;
        }
        if (!_state._capture && _state._session == 0u) return;
        const auto color = data._rg_handles._color_target;
        graph.AddPass(_name, {}, [color](RDG::RenderGraphBuilder &builder) { builder.Read(color); },
            [this, color](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &)
            {
                ImageCaptureSequenceDesc sequence;
                sequence._output_directory = _state._output + L"/" + std::filesystem::path(_state._phase).wstring();
                sequence._file_prefix = _state._phase;
                ImageCaptureTextureDesc source;
                source._debug_name = _state._phase;
                sequence._frame_count = _state._count;
                sequence._frame_interval = _state._interval;
                if (_state._capture)
                {
                    _state._session = ImageCaptureService::BeginSequence(sequence);
                    _state._capture = false;
                }
                ImageCaptureService::TryCapture(_state._session, *cmd, graph.Resolve<Texture>(color), source);
            });
    }
private:
    LightingCaptureState &_state;
    bool _skin;
};

class LightingAcceptanceFeature final : public RenderFeature
{
public:
    explicit LightingAcceptanceFeature(LightingCaptureState &state)
        : RenderFeature("LightingAcceptance"), _state(state), _skin(state, true), _capture(state, false) {}
    void AddRenderPasses(Renderer &renderer, const RenderingData &) override
    {
        renderer.EnqueuePass(&_skin);
        renderer.EnqueuePass(&_capture);
        if (_state._isolate)
        {
            // This test feature runs last, after Renderer has applied its built-in feature policy.
            std::erase_if(renderer.GetRenderPasses(), [](const RenderPass *pass)
            {
                const auto &name = pass->GetName();
                return name != "DeferedGeometryPass" && name != "DeferredLightingPass" && name != "CopyDepthPass" &&
                       name != "Surfel Placement" && name != "Surfel Lighting" && name != "Surfel Debug" &&
                       name != "SurfaceTestSkin" && name != "SurfaceTestCapture";
            });
        }
    }
private:
    LightingCaptureState &_state;
    LightingAcceptancePass _skin;
    LightingAcceptancePass _capture;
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
    if (argc != 5 && argc != 6) return 2;
    pow2::Assert::SetLoggingHandler(); LogMgr::Init(); Application::SetEngineConfigPath(argv[3]);
    const bool geometry_offscreen = argc == 6 && std::wstring(argv[5]).starts_with(L"geometry-offscreen:");
    const bool geometry_async = geometry_offscreen || (argc == 6 && std::wstring(argv[5]).starts_with(L"geometry-mt:"));
    const bool geometry = geometry_async || (argc == 6 && std::wstring(argv[5]).starts_with(L"geometry:"));
    const bool paired = argc == 6 && std::wstring(argv[5]) == L"paired";
    const bool timing_small = geometry || paired || (argc == 6 && std::wstring(argv[5]).starts_with(L"timing-small:"));
    const bool timing_without_debug_layer = timing_small || (argc == 6 && std::wstring(argv[5]).starts_with(L"timing-fast:"));
    Microsoft::WRL::ComPtr<ID3D12Debug> debug;
    if (!timing_without_debug_layer && SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    LightingAcceptanceApp app;
    // M2's 60-tick response regression must observe real 60 Hz after M3 adopts elapsed-time history.
    if (argc == 6 && std::wstring(argv[5]) == L"full-60hz") app._target_hz = 60u;
    u32 timing_hz = 0u, timing_rays = 4u, timing_capacity = 2048u, timing_budget = 4096u;
    if (!paired && !geometry && argc == 6 && (std::wstring(argv[5]).starts_with(L"timing:") || timing_without_debug_layer))
    {
        std::wstring mode = argv[5]; std::replace(mode.begin(), mode.end(), L':', L' ');
        std::wistringstream arguments(mode); std::wstring prefix;
        arguments >> prefix >> timing_hz >> timing_rays >> timing_capacity >> timing_budget;
        if (!arguments || timing_hz == 0u || timing_hz > 120u || timing_rays < 1u || timing_rays > 8u || timing_budget == 0u) return 2;
        app._target_hz = timing_hz;
    }
    if (geometry)
    {
        const u32 prefix_length = geometry_offscreen ? 19u : (geometry_async ? 12u : 9u);
        timing_hz = static_cast<u32>(std::stoul(std::wstring(argv[5]).substr(prefix_length)));
        if (timing_hz != 30u && timing_hz != 60u && timing_hz != 120u) return 2;
        timing_capacity = 512u; app._target_hz = timing_hz;
    }
    ApplicationInitContext init;
    init._project_file_path = argv[1]; init._runtime_engine_root = argv[4]; init._enable_audio = false; init._batch = true;
    if (geometry_offscreen)
    {
        init._graphics_mode = EApplicationGraphicsMode::kOffscreen;
        init._render_width = 384u; init._render_height = 192u;
    }
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 768u; desc._window_height = desc._gameview_height = 384u;
    if (timing_small) { desc._window_width = desc._gameview_width = 384u; desc._window_height = desc._gameview_height = 192u; }
    if (app.Initialize(desc, init) != 0) return 3;
    GpuResourceRegistry::Get().Sync(g_pGfxContext->GetFenceValueGPU()); app.SetMultiThreadRendering(false);
    if (!app.IsOffscreen()) ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
    auto *context = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext);
    context->GetDevice()->QueryInterface(IID_PPV_ARGS(&queue)); context->DebugMessagePreservation()->store(true);
    if (queue) { queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false); queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false); }
    Camera camera(2.0f, .1f, 100.0f);
    camera.SetLens(60, 2, .1f, 100); camera.Position({0, 0, -18}); camera.MarkDirty(); camera.RecalculateMatrix(); camera.OutputSize(768, 384);
    if (timing_small) camera.OutputSize(384, 192);
    Camera::sScene = Camera::sMain = Camera::sCurrent = &camera;
    auto pipeline = MakeScope<RenderPipeline>(); RenderPipeline::Register(pipeline.get());
    auto scene = MakeRef<Scene>("LightingTwoRooms"); auto mesh = MakeQuad();
    auto white = Material::CreateStandard("White"), emitter = Material::CreateStandard("EmitterA"), emitter_b = Material::CreateStandard("EmitterB");
    for (auto mat : {white, emitter, emitter_b})
    {
        mat->SetCullMode(ECullMode::kNone); mat->SetInt("_SamplerMask", 0);
        mat->SetVector("_AlbedoValue", Vector4f(.8f, .8f, .8f, 1));
    }
    emitter->SetVector("_EmissionValue", Vector4f(0, 0, 0, 0)); emitter_b->SetVector("_EmissionValue", Vector4f(0, 0, 0, 0));
    const auto gi_entity = scene->AddObject("GI");
    auto &initial_gi = scene->GetRegister().AddComponent<ECS::SurfelGIComponent>(gi_entity);
    initial_gi._debug_draw_surfels = false; initial_gi._max_surfel_count = 2048u; initial_gi._rays_per_surfel = 4u;
    initial_gi._max_lighting_updates_per_frame = 4096u; initial_gi._lighting_max_ray_distance = 6.0f;
    initial_gi._base_cell_size = .5f; initial_gi._grid_resolution = 64u; initial_gi._target_pixel_radius = 6.0f;
    if (timing_hz > 0u || paired)
    {
        initial_gi._rays_per_surfel = timing_rays;
        initial_gi._max_surfel_count = timing_capacity;
        initial_gi._max_lighting_updates_per_frame = timing_budget;
        initial_gi._target_pixel_radius = timing_capacity <= 512u ? 10.0f : 4.0f;
    }
    if (geometry)
    {
        initial_gi._grid_resolution = 16u; initial_gi._target_pixel_radius = 32.0f;
        initial_gi._rays_per_surfel = 240u / timing_hz;
        initial_gi._manual_spawn = true;
    }
    const f32 initial_coverage_threshold = initial_gi._spawn_coverage_threshold;
    const auto env_entity = scene->AddObject("Environment");
    auto &env = scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(env_entity); env._intensity = 0.0f; env._render_sky = false;
    const auto point = scene->AddObject("Point");
    auto &point_light = scene->GetRegister().AddComponent<ECS::LightComponent>(point);
    point_light._type = ECS::ELightType::kPoint; point_light._light._range = 4.0f; point_light._light._intensity = 10.0f;
    point_light._shadow._is_cast_shadow = true;
    scene->GetRegister().GetComponent<ECS::TransformComponent>(point)->SetLocalPosition({-8, 1, -1});
    const auto point_b = scene->AddObject("PointB");
    auto &point_light_b = scene->GetRegister().AddComponent<ECS::LightComponent>(point_b);
    point_light_b._type = ECS::ELightType::kPoint; point_light_b._light._range = 4.0f; point_light_b._light._intensity = 10.0f;
    point_light_b._shadow._is_cast_shadow = true;
    scene->GetRegister().GetComponent<ECS::TransformComponent>(point_b)->SetLocalPosition({8, 1, -1});
    const auto sun = scene->AddObject("Sun");
    auto &sun_light = scene->GetRegister().AddComponent<ECS::LightComponent>(sun);
    sun_light._type = ECS::ELightType::kDirectional; sun_light._light._intensity = 0.0f; sun_light._shadow._is_cast_shadow = true;
    scene->GetRegister().GetComponent<ECS::TransformComponent>(sun)->SetLocalRotation(Quaternion(-.38268343f, 0, 0, .92387953f));
    const auto add = [&](Vector3f position, Vector3f scale, Quaternion rotation, Ref<Material> mat)
    {
        const auto entity = scene->AddObject(mesh, mat);
        auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(entity);
        transform->SetLocalPosition(position); transform->SetLocalScale(scale); transform->SetLocalRotation(rotation);
        return entity;
    };
    const Quaternion identity(0, 0, 0, 1), up(.70710678f, 0, 0, .70710678f), down(-.70710678f, 0, 0, .70710678f);
    const Quaternion left(0, .70710678f, 0, .70710678f), right(0, -.70710678f, 0, .70710678f);
    for (float x : {-8.0f, 8.0f})
    {
        if (timing_small && x > 0.0f) continue;
        add({x, 0, 2}, {6, 6, 1}, identity, white);
        if (geometry) continue; // Radius/fade fixture: one stationary plane plus the blocker below.
        add({x, -3, -1}, {6, 6, 1}, up, white);
        if (!timing_small) add({x, 3, -1}, {6, 6, 1}, down, white);
        add({x - 3, 0, -1}, {6, 6, 1}, right, x < 0 ? emitter : emitter_b);
        if (!timing_small) add({x + 3, 0, -1}, {6, 6, 1}, left, white);
    }
    const auto blocker = add({-8, 0, 0}, {1.2f, 1.2f, 1}, identity, white);
    SceneMgr::Get().OpenTemporaryScene(scene); Camera::sCurrent = &camera;
    auto *renderer = pipeline->GetRenderer(); SurfelGIFeature *gi_feature = nullptr;
    for (auto *feature : renderer->GetFeatures())
    {
        feature->SetActive(feature->Name() == "SurfelGI");
        if (feature->Name() == "SurfelGI") gi_feature = static_cast<SurfelGIFeature *>(feature);
    }
    const auto shader_path = std::filesystem::path(argv[4]) / L"Shaders/hlsl/ray_trace/surfel_lighting.hlsl";
    std::ifstream shader_input(shader_path, std::ios::binary);
    const String original_shader((std::istreambuf_iterator<char>(shader_input)), std::istreambuf_iterator<char>());
    shader_input.close();
    LightingCaptureState state; state._output = argv[2]; state._isolate = paired || geometry;
    if (paired || geometry) { camera._postprocess_enabled = false; camera._is_render_sky_box = false; renderer->_is_hiz_active = false; }
    auto feature = MakeScope<LightingAcceptanceFeature>(state); renderer->AddFeature(feature.get());
    struct Phase { String _name; u32 _warm; u32 _count; u32 _interval; };
    Vector<Phase> phases{{"warm", 500, 8, 1}, {"material", 1, 120, 1}, {"local_light", 1, 120, 1},
        {"light_motion", 1, 61, 10}, {"object_motion", 1, 61, 10}, {"object_end", 120, 32, 1}, {"object_reference", 3000, 64, 1},
        {"sun_low", 300, 32, 1}, {"sun_step", 1, 60, 1}, {"sun_steady", 600, 64, 1}, {"sun_reference", 3000, 64, 1},
        {"sky_low", 1000, 32, 1}, {"sky_step", 1, 60, 1}, {"sky_steady", 600, 64, 1}, {"sky_reference", 3000, 64, 1},
        {"disabled", 10, 0, 1}, {"reenabled", 30, 8, 1}, {"shader_failed_recompile", 10, 8, 1}, {"shader_revision", 30, 8, 1}, {"shader_restored", 30, 8, 1}};
    if (argc == 6 && std::wstring(argv[5]) == L"history")
        std::erase_if(phases, [](const Phase &value)
        { return value._name.starts_with("sun_") || value._name.starts_with("sky_") ||
                 value._name == "object_reference" || value._name == "shader_failed_recompile"; });
    if (argc == 6 && std::wstring(argv[5]) == L"lifecycle")
        std::erase_if(phases, [](const Phase &value)
        { return value._name != "warm" && value._name != "disabled" && value._name != "reenabled" && !value._name.starts_with("shader_"); });
    if (timing_hz > 0u)
        phases = {{"warm", timing_hz * 6u, 1u, 1u}, {"timing_low", timing_hz * 3u, 1u, 1u},
                  {"timing_step", 1u, timing_hz * 3u, 1u}, {"timing_reference", 600u, 8u, 1u},
                  {"timing_pause", 10u, 1u, 1u}, {"timing_resume", timing_hz, 8u, 1u}};
    const auto start_time = std::chrono::steady_clock::now();
    u32 phase = 0u, phase_frame = 0u, frames = 0u; bool failed = false;
    std::filesystem::create_directories(argv[2]);
    std::ofstream timeline(std::filesystem::path(argv[2]) / "timeline.csv");
    timeline << "phase,local_frame,engine_frame,reset_count,reasons,affected,unaffected,retained,oldest,reset_reasons,history_retention,"
                "wall_seconds,stats_frame,eligible,updated,backlog,max_age,p95_age_upper,actual_rays,update_sequence,max_update_seconds,"
                "rays_per_second,cpu_frame_ms,gpu_update_ms,gpu_schedule_ms,stats_budget_frame,resource_ms,scene_ms,render_ms,present_ms\n";
    app._skin = []() {};
    app._step = [&]()
    {
        if (frames % 100u == 0u) std::cout << "progress " << frames << " phase=" << phase << std::endl;
        if (++frames > 20000u) { failed = true; app.Stop(); return; }
        if (state._session != 0u)
        {
            const auto status = ImageCaptureService::GetStatus(state._session);
            if (status._state == EImageCaptureState::kFailed) { std::cerr << status._error; failed = true; app.Stop(); return; }
            if (status._state == EImageCaptureState::kCompleted)
            {
                std::cout << state._phase << " complete frame=" << frames << '\n' << std::flush;
                state._session = 0u; ++phase; phase_frame = 0u;
                if (phase == phases.size()) { app.Stop(); return; }
            }
        }
        auto &gi = *scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(gi_entity);
        auto &environment = *scene->GetRegister().GetComponent<ECS::EnvironmentComponent>(env_entity);
        auto &local_light = *scene->GetRegister().GetComponent<ECS::LightComponent>(point);
        auto &directional = *scene->GetRegister().GetComponent<ECS::LightComponent>(sun);
        const auto &entry = phases[phase]; state._phase = entry._name;
        if (phase_frame == 0u)
        {
            if (entry._name == "timing_low") gi._manual_spawn = true;
            if (entry._name == "timing_step") local_light._light._intensity = 20.0f;
            if (entry._name == "timing_reference") { gi._rays_per_surfel = 8u; gi._max_lighting_updates_per_frame = 4096u; }
            if (entry._name == "timing_pause") { gi._lighting_enabled = false; std::this_thread::sleep_for(std::chrono::milliseconds(1200)); }
            if (entry._name == "timing_resume") { gi._lighting_enabled = true; gi._rays_per_surfel = timing_rays; gi._max_lighting_updates_per_frame = timing_budget; }
            if (entry._name == "material") emitter->SetVector("_AlbedoValue", Vector4f(.1f, .1f, .1f, 1));
            if (entry._name == "local_light") local_light._light._intensity = 20.0f;
            if (entry._name == "object_end") scene->GetRegister().GetComponent<ECS::TransformComponent>(blocker)->SetLocalPosition({-6.5f, 0, 0});
            if (entry._name == "sun_low")
            {
                directional._light._intensity = .25f; local_light._light._intensity = 0;
                scene->GetRegister().GetComponent<ECS::LightComponent>(point_b)->_light._intensity = 0;
            }
            if (entry._name == "sun_step") directional._light._intensity = 5.0f;
            if (entry._name == "sun_reference" || entry._name == "sky_reference" || entry._name == "object_reference") ++gi._max_surfel_count;
            if (entry._name == "sky_low") { directional._light._intensity = 0; environment._intensity = .1f; }
            if (entry._name == "sky_step") environment._intensity = 3.0f;
            if (entry._name == "disabled") gi._lighting_enabled = false;
            if (entry._name == "reenabled") gi._lighting_enabled = true;
            if (entry._name == "shader_failed_recompile" || entry._name == "shader_revision" || entry._name == "shader_restored")
            {
                String source = original_shader;
                if (entry._name == "shader_failed_recompile") source += "\n#error M2_EXPECTED_COMPILE_FAILURE\n";
                if (entry._name == "shader_revision")
                {
                    const String needle = "pow(0.75f, 60.0f * elapsed)";
                    const auto offset = source.find(needle);
                    if (offset == String::npos) { failed = true; app.Stop(); return; }
                    source.replace(offset, needle.size(), "pow(0.7499f, 60.0f * elapsed)");
                }
                { std::ofstream shader_file(shader_path, std::ios::binary); shader_file << source; }
                auto *shader = ResourceMgr::Get().Get<ComputeShader>("Shaders/hlsl/ray_trace/surfel_lighting.alasset");
                const auto kernel = shader != nullptr ? shader->FindKernel("SurfelLightingUpdateCS") : kInvalidComputeShaderKernelId;
                if (shader == nullptr) { failed = true; app.Stop(); return; }
                PsoKey before{}, after{};
                const auto variant = shader->ActiveVariant(kernel);
                const bool before_ready = shader->GetKernelVariantArtifactFingerprint(kernel, variant, before);
                const bool compiled = entry._name == "shader_failed_recompile"
                    ? shader->CompileKernelVariant(kernel, shader->ActiveVariant(kernel), EShaderCompilePolicy::kForceCompile)
                    : shader->Compile(EShaderCompilePolicy::kForceCompile);
                if (compiled == (entry._name == "shader_failed_recompile")) { failed = true; app.Stop(); return; }
                const bool after_ready = shader->GetKernelVariantArtifactFingerprint(kernel, variant, after);
                if (entry._name == "shader_failed_recompile")
                {
                    const bool retained = before_ready && after_ready && before == after &&
                        shader->GetKernelVariantCompilationState(kernel, variant) == EShaderVariantState::kReady;
                    std::cout << "EXPECTED_FAIL compatible_shader_retained=" << retained << " fingerprint=" << after._low << ':' << after._high << std::endl;
                    if (!retained) { failed = true; app.Stop(); return; }
                }
                else
                {
                    const bool changed = before_ready && after_ready && before != after;
                    std::cout << entry._name << " fingerprint_changed=" << changed << " fingerprint=" << after._low << ':' << after._high << std::endl;
                    if (!changed) { failed = true; app.Stop(); return; }
                }
            }
            gi_feature->RequestLightingStats();
        }
        ++phase_frame;
        if (entry._name == "light_motion")
            scene->GetRegister().GetComponent<ECS::TransformComponent>(point)->SetLocalPosition({-8 + .8f * std::sin(phase_frame / 60.0f), 1, -1});
        if (entry._name == "object_motion")
            scene->GetRegister().GetComponent<ECS::TransformComponent>(blocker)->SetLocalPosition({-8 + 1.5f * std::sin(phase_frame / 60.0f), 0, 0});
        if (timing_hz > 0u || phase_frame % 30u == 0u) gi_feature->RequestLightingStats();
        if (phase_frame == entry._warm && entry._count != 0u)
        {
            state._count = entry._count; state._interval = entry._interval; state._capture = true;
        }
        const auto stats = gi_feature->LightingStats();
        const auto gpu_times = Profiler::Get().GetPassGPUTime();
        const auto gpu_time = [&](const String &name) { const auto it = gpu_times.find(name); return it != gpu_times.end() ? it->second : -1.0f; };
        timeline << entry._name << ',' << phase_frame << ',' << g_pGfxContext->GetFrameCount() << ',' << stats._reset_count << ','
                 << stats._reasons << ',' << stats._affected << ',' << stats._unaffected << ',' << stats._retained_history << ','
                 << stats._oldest_age << ',' << stats._reset_reasons << ',' << stats._history_retention << ','
                 << std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count() << ',' << stats._frame << ','
                 << stats._eligible << ',' << stats._updated << ',' << stats._backlog << ',' << stats._max_update_age << ','
                 << stats._p95_update_age_upper << ',' << stats._actual_rays << ',' << stats._update_sequence << ','
                 << stats._max_update_seconds << ',' << stats._rays_per_second << ',' << app._cpu_frame_ms << ','
                 << gpu_time("Surfel Lighting Update") << ',' << gpu_time("Surfel Lighting Schedule") << ',' << stats._budget_frame << ',' << app._resource_ms << ',' << app._scene_ms << ',' << app._render_ms << ',' << app._present_ms << '\n';
        if (entry._count == 0u && phase_frame >= entry._warm) { ++phase; phase_frame = 0u; }
    };
    enum class TimingStage { kWarm, kOff, kBaseline, kStep, kReferenceOff, kReference, kReferenceCapture, kWait };
    const std::array<std::pair<u32, u32>, 6> timing_cases{{{30u, 8u}, {60u, 4u}, {120u, 2u}, {30u, 4u}, {60u, 4u}, {120u, 4u}}};
    TimingStage timing_stage = TimingStage::kWarm;
    u32 timing_case = 0u, timing_frame = 0u;
    std::ofstream paired_timeline;
    if (paired)
    {
        paired_timeline.open(std::filesystem::path(argv[2]) / "paired-timeline.csv");
        paired_timeline << "case,stage,engine_frame,wall_seconds,target_hz,rays,stage_frame,cpu_ms,render_ms,present_ms\n";
        app._target_hz = 60u;
        app._step = [&]()
        {
            if (++frames > 40000u) { failed = true; app.Stop(); return; }
            if (state._session != 0u)
            {
                const auto status = ImageCaptureService::GetStatus(state._session);
                if (status._state == EImageCaptureState::kFailed) { failed = true; app.Stop(); return; }
                if (status._state == EImageCaptureState::kCompleted) state._session = 0u;
            }
            auto &gi = *scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(gi_entity);
            auto &light = *scene->GetRegister().GetComponent<ECS::LightComponent>(point);
            const auto [hz, rays] = timing_cases[timing_case];
            const String tag = "case" + std::to_string(timing_case) + "_" + std::to_string(hz) + "hz_" + std::to_string(rays) + "r";
            const auto capture = [&](const String &name, u32 count)
            {
                if (state._session != 0u || state._capture) { failed = true; app.Stop(); return; }
                state._phase = name; state._count = count; state._interval = 1u; state._capture = true;
            };
            const auto next = [&](TimingStage stage) { timing_stage = stage; timing_frame = 0u; };
            // Phases advance from issued render ticks, never from asynchronous capture-completion latency.
            if (timing_stage == TimingStage::kWarm && timing_frame == 360u) next(TimingStage::kOff);
            if (timing_stage == TimingStage::kBaseline && timing_frame == 2048u / rays) next(TimingStage::kStep);
            if (timing_stage == TimingStage::kStep && timing_frame == hz * 3u) next(TimingStage::kReferenceOff);
            if (timing_stage == TimingStage::kReference && timing_frame == 2048u) next(TimingStage::kReferenceCapture);
            if (timing_stage == TimingStage::kReferenceCapture && timing_frame == 32u) next(TimingStage::kWait);
            if (timing_stage == TimingStage::kWait && state._session == 0u)
            {
                std::cout << tag << " completed frame=" << frames << std::endl;
                if (++timing_case == timing_cases.size()) { app.Stop(); return; }
                next(TimingStage::kOff);
                return;
            }
            if (timing_frame == 0u)
            {
                if (timing_stage == TimingStage::kOff)
                {
                    gi._manual_spawn = true; gi._lighting_enabled = false; gi._rays_per_surfel = rays;
                    gi._max_lighting_updates_per_frame = 4096u; light._light._intensity = 10.0f; app._target_hz = hz;
                }
                if (timing_stage == TimingStage::kBaseline)
                {
                    gi._lighting_enabled = true;
                }
                if (timing_stage == TimingStage::kStep) light._light._intensity = 20.0f;
                if (timing_stage == TimingStage::kReferenceOff)
                {
                    gi._lighting_enabled = false; app._target_hz = 0u; gi._rays_per_surfel = 8u;
                }
                if (timing_stage == TimingStage::kReference) gi._lighting_enabled = true;
                if (timing_stage == TimingStage::kReferenceCapture) capture(tag + "_reference", 32u);
            }
            if (timing_stage == TimingStage::kBaseline && timing_frame == 2048u / rays - 32u)
                capture(tag + "_curve", 32u + hz * 3u);
            paired_timeline << timing_case << ',' << static_cast<u32>(timing_stage) << ',' << g_pGfxContext->GetFrameCount() << ','
                            << std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count() << ','
                            << app._target_hz << ',' << gi._rays_per_surfel << ',' << timing_frame << ',' << app._cpu_frame_ms << ','
                            << app._render_ms << ',' << app._present_ms << '\n';
            ++timing_frame;
            if (timing_stage == TimingStage::kOff) next(TimingStage::kBaseline);
            else if (timing_stage == TimingStage::kReferenceOff) next(TimingStage::kReference);
        };
    }
    std::ofstream geometry_timeline;
    u32 geometry_phase = 0u;
    if (geometry)
    {
        app._drain_before_step = geometry_async;
        if (geometry_async) app.SetMultiThreadRendering(true);
        geometry_timeline.open(std::filesystem::path(argv[2]) / "geometry-timeline.csv");
        geometry_timeline << "phase,engine_frame,wall_seconds,phase_frame,cpu_ms,render_ms,present_ms\n";
        phases = {{"geometry_birth", 360u, timing_hz * 2u, 1u}, {"geometry_shrink", 8u, timing_hz * 3u, 1u},
                  {"geometry_pause", 8u, timing_hz, 1u}, {"geometry_cut", 8u, timing_hz, 1u},
                  {"geometry_return", 8u, timing_hz * 2u, 1u}};
        geometry_phase = 0u; phase_frame = 0u;
        app._step = [&]()
        {
            if (++frames > 10000u) { failed = true; app.Stop(); return; }
            if (state._session != 0u)
            {
                const auto status = ImageCaptureService::GetStatus(state._session);
                if (status._state == EImageCaptureState::kFailed) { failed = true; app.Stop(); return; }
                if (status._state == EImageCaptureState::kCompleted)
                {
                    state._session = 0u;
                    if (++geometry_phase == phases.size()) { app.Stop(); return; }
                    phase_frame = 0u;
                }
            }
            const auto &phase = phases[geometry_phase];
            auto &gi = *scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(gi_entity);
            if (phase_frame == phase._warm)
            {
                if (phase._name == "geometry_birth") gi._manual_spawn = false;
                if (phase._name == "geometry_shrink")
                {
                    gi._manual_spawn = false; gi._target_pixel_radius = 1.0f; gi._spawn_coverage_threshold = 0.0f;
                }
                if (phase._name == "geometry_pause") std::this_thread::sleep_for(std::chrono::milliseconds(500));
                if (phase._name == "geometry_cut") { camera.Position({0, 0, -200}); camera.MarkDirty(); camera.RecalculateMatrix(); }
                if (phase._name == "geometry_return")
                {
                    gi._spawn_coverage_threshold = initial_coverage_threshold;
                    camera.Position({0, 0, -18}); camera.MarkDirty(); camera.RecalculateMatrix();
                }
                state._phase = phase._name; state._count = phase._count; state._interval = 1u; state._capture = true;
            }
            if (phase._name == "geometry_birth" && phase_frame == phase._warm + 6u)
            {
                gi._manual_spawn = true;
            }
            geometry_timeline << phase._name << ',' << g_pGfxContext->GetFrameCount() << ','
                              << std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count() << ','
                              << phase_frame << ',' << app._cpu_frame_ms << ',' << app._render_ms << ',' << app._present_ms << '\n';
            ++phase_frame;
        };
    }
    // Offscreen cadence observes normal frame work, without the batch-only per-frame PSO report.
    // Restore batch mode before cleanup so the isolated fixture never saves assets or configuration.
    if (geometry_offscreen) app.SetBatchMode(false);
    app.Run();
    app.SetMultiThreadRendering(false);
    app.SetBatchMode(true);
    { std::ofstream shader_file(shader_path, std::ios::binary); shader_file << original_shader; }
    u64 errors = 0u;
    if (queue) for (u64 index = 0u; index < queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
    {
        SIZE_T size = 0u; queue->GetMessage(index, nullptr, &size); Vector<u8> bytes(size);
        auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
        if (SUCCEEDED(queue->GetMessage(index, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        { ++errors; std::cerr << message->ID << ": " << message->pDescription << '\n'; }
    }
    std::cout << "InfoQueue available=" << (queue != nullptr) << " errors=" << errors << " frames=" << frames << '\n'; failed |= errors != 0u;
    feature->SetActive(false); feature.reset(); app._step = {}; app._skin = {};
    SceneMgr::Get().CloseTemporaryScene(); scene.reset(); mesh.reset(); white.reset(); emitter.reset(); emitter_b.reset();
    pipeline.reset(); RenderPipeline::Register(nullptr); Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    app.Finalize(); return failed ? 1 : 0;
}
