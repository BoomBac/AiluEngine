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
#include "Render/Shader.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Render/Features/SurfelGI.h"
#include "RHI/DX12/D3DContext.h"
#include "Scene/Scene.h"
#include "Scene/PrefabSystem.h"
#include "Assets/AssetDocument.h"
#include "Objects/JsonArchive.h"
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
    bool _compatibility = false;
    bool _capture_failed = false;
    // Borrowed persistent wrappers: the fixture keeps the feature alive and never recreates these pools during a paired window.
    // No RenderGraph handle survives a graph execution. Readback callbacks retain only their output path.
    Vector<std::pair<String, GPUBuffer *>> _compatibility_inputs;
};
class CoveragePass final : public RenderPass
{
public:
    CoveragePass(CoverageState &state) : RenderPass("CoverageReadback"), _state(state) { _event = static_cast<ERenderPassEvent>(999u); }
    void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderingData &data) override
    {
        const bool inspect_buffers = _state._compatibility || _state._frame % 300u == 0u || _state._frame == 475u || _state._frame == 1350u ||
                                     _state._frame == 1400u || _state._frame == 1450u;
        if (!_state._capture && !inspect_buffers) return;
        const bool capture = _state._capture;
        const auto color = data._rg_handles._color_target;
        const String name = _state._phase + "_" + std::to_string(_state._frame) + "_" + std::to_string(data._camera->RuntimeId());
        const auto output = _state._output / name;
        const bool compatibility = _state._compatibility;
        const auto inputs = _state._compatibility_inputs;
        const auto gather = compatibility && capture ? graph.GetTexture("SurfelGI_VisibleIrradiance") : RDG::RGHandle{};
        const auto bounds = compatibility && capture ? graph.GetBuffer("SurfelGI_VisibilityBounds") : RDG::RGHandle{};
        const auto normals = data._rg_handles._gbuffers[0];
        // The existing CopyDepth pass preserves depth in R32Float; native D32/S8 DDS capture is unsupported.
        const auto depth = data._rg_handles._depth_tex;
        graph.AddPass(_name, {}, [=](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(color);
                if (compatibility && capture)
                {
                    if (!gather.IsValid() || !bounds.IsValid() || inputs.size() != 5u)
                        throw std::runtime_error("Paired Surfel inputs are unavailable");
                    builder.Read(gather); builder.Read(normals); builder.Read(depth);
                    builder.Read(bounds, EResourceUsage::kCopySrc);
                    for (const auto &[resource, buffer] : inputs) builder.Read(builder.Import(buffer), EResourceUsage::kCopySrc);
                }
            },
            [this, color, output, name, inspect_buffers, capture, compatibility, inputs, gather, bounds, normals, depth]
            (RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &data)
            {
                if (inspect_buffers)
                {
                    // Execute publishes the current value snapshot before recording callbacks. Resolve only this graph's current frame.
                    HashMap<String, u64> sizes;
                    HashMap<String, GPUBuffer *> current_inputs;
                    for (const auto &snapshot : graph.GetDebugSnapshots())
                        if (snapshot._frame_index == g_pGfxContext->GetFrameCount() && snapshot._camera_runtime_id == data._camera->RuntimeId())
                            for (const auto &pass : snapshot._passes)
                                for (const auto &access : pass._accesses)
                                {
                                    if (compatibility && (access._resource_name == "SurfelGI_Pool" || access._resource_name == "SurfelGI_Lighting" ||
                                        access._resource_name == "SurfelGI_State" || access._resource_name == "SurfelGI_QueryGridCells" ||
                                        access._resource_name == "SurfelGI_QueryGridIndices"))
                                        if (auto *buffer = graph.Resolve<GPUBuffer>(access._handle); buffer != nullptr)
                                            current_inputs[access._resource_name] = buffer;
                                    if (access._resource_name == "SurfelGI_FirstLightingSnapshot" || access._resource_name == "SurfelGI_GeometrySnapshot" ||
                                        access._resource_name == "SurfelGI_SecondLighting" || access._resource_name == "SurfelGI_CombinedLighting")
                                        if (const auto *buffer = graph.Resolve<GPUBuffer>(access._handle); buffer != nullptr)
                                            sizes[access._resource_name] = buffer->GetRequestedSize();
                                }
                    std::ofstream memory(output.string() + "_buffers.csv"); memory << "resource,requested_bytes\n";
                    for (const auto &[resource, bytes] : sizes) memory << resource << ',' << bytes << '\n';
                    if (compatibility)
                    {
                        if (capture)
                            for (const auto &[resource, buffer] : inputs)
                                if (!current_inputs.contains(resource) || current_inputs.at(resource) != buffer)
                                    throw std::runtime_error("Paired Surfel pool generation changed");
                        _state._compatibility_inputs.clear();
                        for (const auto &[resource, buffer] : current_inputs) _state._compatibility_inputs.emplace_back(resource, buffer);
                    }
                }
                if (!capture) return;
                if (compatibility)
                {
                    std::filesystem::create_directories(output);
                    const auto write_buffer = [&](GPUBuffer *buffer, const String &resource)
                    {
                        const auto path = output / (resource + ".bin");
                        const auto size = static_cast<u32>(buffer->GetRequestedSize());
                        cmd->ReadbackBuffer(buffer, false, size, [path, size](const u8 *bytes, u32 received)
                        {
                            if (bytes == nullptr || received != size) return;
                            std::ofstream file(path, std::ios::binary); file.write(reinterpret_cast<const char *>(bytes), received);
                        });
                    };
                    for (const auto &[resource, buffer] : inputs) write_buffer(buffer, resource);
                    write_buffer(graph.Resolve<GPUBuffer>(bounds), "SurfelGI_VisibilityBounds");
                    const auto matrix = data._camera->GetViewProjJittered();
                    std::ofstream camera_file(output / "camera.bin", std::ios::binary);
                    camera_file.write(reinterpret_cast<const char *>(&matrix), sizeof(matrix));
                    for (const auto &[resource, handle] : Vector<std::pair<String, RDG::RGHandle>>{{"gather", gather}, {"normals", normals}, {"depth", depth}})
                    {
                        ImageCaptureSequenceDesc auxiliary; auxiliary._output_directory = (output / resource).wstring();
                        auxiliary._file_prefix = resource; auxiliary._frame_count = 1u;
                        ImageCaptureTextureDesc source; source._debug_name = resource;
                        const auto session = ImageCaptureService::BeginSequence(auxiliary);
                        if (!ImageCaptureService::TryCapture(session, *cmd, graph.Resolve<Texture>(handle), source))
                        {
                            _state._capture_failed = true;
                            std::cerr << "Compatibility capture rejected: " << resource << std::endl;
                        }
                    }
                }
                ImageCaptureSequenceDesc sequence; sequence._output_directory = output.wstring(); sequence._file_prefix = name;
                sequence._frame_count = 1u;
                ImageCaptureTextureDesc source; source._debug_name = name;
                const auto session = ImageCaptureService::BeginSequence(sequence);
                const bool captured = ImageCaptureService::TryCapture(session, *cmd, graph.Resolve<Texture>(color), source);
                if (compatibility && !captured) _state._capture_failed = true;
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
    const std::wstring bounce_mode = argc > 7 ? argv[7] : L"single";
    const bool two_bounce = bounce_mode.rfind(L"two", 0u) == 0u;
    const bool compatibility = bounce_mode.rfind(L"single-compatibility-", 0u) == 0u;
    const u32 run_frames = argc > 8 ? std::max(1200u, static_cast<u32>(std::stoul(argv[8]))) : 1200u;
    const bool parallel = mode.rfind(L"parallel", 0u) == 0u;
    const bool seam = mode == L"seam" || mode == L"continuous" || mode == L"submesh" || mode == L"negative";
    VisibilityAcceptanceApp app; app._target_hz = 60u;
    ApplicationInitContext init; init._project_file_path = argv[1]; init._runtime_engine_root = argv[4]; init._enable_audio = false; init._batch = true;
    ApplicationDesc desc; desc._window_width = desc._gameview_width = 512u; desc._window_height = desc._gameview_height = 256u;
    if (app.Initialize(desc, init) != 0) return 3;
    const auto validate_archives = [&]()
    {
        ECS::SurfelGIComponent authored;
        authored._two_bounce = true; authored._rays_per_surfel = 3u;
        JsonArchive writer; writer << authored;
        JsonArchive reader; ECS::SurfelGIComponent restored;
        const bool loaded = reader.LoadFromString(writer.SaveToString());
        if (loaded) reader >> restored;
        JsonArchive legacy_reader; ECS::SurfelGIComponent legacy;
        const bool legacy_loaded = legacy_reader.LoadFromString("{\"_lighting_enabled\":false,\"_rays_per_surfel\":3}");
        if (legacy_loaded) legacy_reader >> legacy;
        if (!loaded || !restored._two_bounce || restored._rays_per_surfel != 3u || !legacy_loaded ||
            legacy._two_bounce || legacy._lighting_enabled || legacy._rays_per_surfel != 3u)
        {
            std::cerr << "Surfel component compatibility/round-trip failed" << std::endl;
            return false;
        }
        std::cout << "Surfel component compatibility/round-trip passed" << std::endl;
        if (bounce_mode == L"two-life")
        {
            auto round_trip_scene = MakeRef<Scene>("M6SurfelRoundTrip");
            const auto round_trip_entity = round_trip_scene->AddObject("GI");
            auto &component = round_trip_scene->GetRegister().AddComponent<ECS::SurfelGIComponent>(round_trip_entity);
            component._two_bounce = true; component._rays_per_surfel = 3u;
            const String path = "project://Surfel/M6RoundTrip_" + std::filesystem::path(argv[2]).filename().string() + ".almap";
            auto *asset = ResourceMgr::Get().CreateAsset(path, round_trip_scene, true);
            if (asset == nullptr || !ResourceMgr::Get().SaveAsset(asset))
            { std::cerr << "Scene round-trip save failed" << std::endl; return false; }
            const auto prefab = PrefabSystem::CreatePrefabDocument(*round_trip_scene, round_trip_entity);
            component._two_bounce = false;
            if (!ResourceMgr::Get().ReloadAsset(asset))
            { std::cerr << "Scene round-trip reload failed" << std::endl; return false; }
            const auto loaded_scene = ResourceMgr::Get().Load<Scene>(path);
            u32 count = 0u;
            if (loaded_scene != nullptr)
                for (const auto &restored_component : loaded_scene->GetRegister().View<ECS::SurfelGIComponent>())
                    if (restored_component._two_bounce && restored_component._rays_per_surfel == 3u) ++count;
            if (count != 1u) { std::cerr << "Scene round-trip lost Surfel settings" << std::endl; return false; }
            std::cout << "Scene Surfel .almap save/reload round-trip passed" << std::endl;
            auto prefab_scene = MakeRef<Scene>("M6SurfelPrefabRoundTrip");
            if (prefab == nullptr) return false;
            const auto instantiated = PrefabSystem::Instantiate(*prefab_scene, *prefab);
            auto *prefab_component = prefab_scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(instantiated._root);
            if (prefab_component == nullptr || !prefab_component->_two_bounce) return false;
            prefab_component->_two_bounce = false;
            if (!PrefabSystem::RefreshProperties(*prefab_scene, instantiated._root, *prefab)) return false;
            prefab_component = prefab_scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(instantiated._root);
            if (prefab_component == nullptr || !prefab_component->_two_bounce) return false;
            std::cout << "Surfel Prefab instantiate/refresh passed" << std::endl;
        }
        return true;
    };
    if (!validate_archives()) { app.Finalize(); return 4; }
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
    gi._two_bounce = two_bounce;
    gi._debug_draw_surfels = false;
    gi._max_surfel_count = bounce_mode == L"two-large" || bounce_mode == L"single-large" ? 262144u : 4096u;
    gi._rays_per_surfel = 8u;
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
    ECS::Entity bounce_wall = ECS::kInvalidEntity;
    ECS::Entity moving_occluder = ECS::kInvalidEntity;
    if (mode == L"bounce" || mode == L"alcove" || mode == L"moving")
    {
        red->SetVector("_AlbedoValue", Vector4f(.8f, .1f, .1f, 1));
        red->SetVector("_EmissionValue", Vector4f(0, 0, 0, 1));
        bounce_wall = add({1.5f, 2, 0}, {8, 4, 1}, {0, .70710678f, 0, .70710678f}, red);
        if (bounce_mode == L"two-white")
            for (const auto &material : {white, bright, red}) material->SetVector("_AlbedoValue", Vector4f(.99f, .99f, .99f, 1));
        if (mode == L"alcove") add({.5f, .6f, 0}, {8, 1.2f, 1}, {0, .70710678f, 0, .70710678f}, black);
        if (mode == L"moving") moving_occluder = add({2.5f, .6f, 0}, {8, 1.2f, 1}, {0, .70710678f, 0, .70710678f}, black);
    }
    if (bounce_mode == L"two-black")
        for (const auto &material : {white, bright, red})
        {
            material->SetVector("_AlbedoValue", Vector4f(0, 0, 0, 1));
            material->SetVector("_EmissionValue", Vector4f(0, 0, 0, 1));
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
    state._compatibility = compatibility;
    const auto compatibility_gather = compatibility ? ResourceMgr::Get().Load<ComputeShader>("Shaders/hlsl/Compute/surfel_gather.alasset") : nullptr;
    if (compatibility && compatibility_gather == nullptr) return 4;
    std::ofstream variants;
    if (compatibility) { variants.open(state._output / "variants.csv"); variants << "frame,phase,variant,state\n"; }
    std::ofstream timeline(state._output / "timeline.csv");
    timeline << "local_frame,engine_frame,phase,stats_frame,sequence,eligible,updated,rays,max_age,cpu_ms,render_ms,"
                "visibility_frame,visibility_checks,visibility_dropped,visibility_blocked,"
                "gpu_gather_filtered_ms,gpu_claim_filtered_ms,gpu_lighting_filtered_ms,gpu_snapshot_filtered_ms,gpu_compose_filtered_ms,elapsed_seconds\n";
    auto empty_scene = MakeRef<Scene>("SurfelEmptyLifecycleControl");
    auto &empty_gi = empty_scene->GetRegister().AddComponent<ECS::SurfelGIComponent>(empty_scene->AddObject("GI"));
    empty_gi._two_bounce = true; empty_gi._max_surfel_count = 4096u; empty_gi._debug_draw_surfels = false;
    auto &empty_env = empty_scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(empty_scene->AddObject("Environment"));
    empty_env._intensity = 0.0f; empty_env._render_sky = false;
    std::ofstream events(state._output / "events.csv"); events << "frame,elapsed_seconds,event\n";
    std::ofstream resources(state._output / "resources.csv");
    resources << "frame,applied_adds,applied_retires,collected,pending_adds,pending_retires\n";
    const auto run_start = std::chrono::steady_clock::now();
    bool lifecycle_failed = false;
    const auto fail = [&](const char *message) { lifecycle_failed = true; std::cerr << message << std::endl; app.Stop(); };
    u32 frames = 0u; app._skin = []() {};
    app._step = [&]()
    {
        ++frames; state._frame = frames;
        if (frames > run_frames + 30u) { app.Stop(); return; }
        // Keep the fixed final capture window; allow its asynchronous manifest encoding to finish before shutdown.
        if (frames > run_frames) { state._capture = false; return; }
        bool reference = false;
        if (compatibility)
        {
            reference = (frames % 2u == 1u) == (bounce_mode == L"single-compatibility-ab");
            if (reference) compatibility_gather->EnableKeyword("M6_COMPAT_M5");
            else compatibility_gather->DisableKeyword("M6_COMPAT_M5");
            const auto kernel = compatibility_gather->FindKernel("SurfelGatherCS");
            const auto variant = compatibility_gather->ActiveVariant(kernel);
            variants << frames << ',' << (reference ? "m5" : "single") << ',' << variant << ','
                     << static_cast<u32>(compatibility_gather->GetKernelVariantCompilationState(kernel, variant)) << '\n';
        }
        const auto event = [&](const String &name)
        {
            events << frames << ',' << std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count() << ',' << name << '\n';
        };
        if (bounce_mode == L"two-life")
        {
            auto *component = scene->GetRegister().GetComponent<ECS::SurfelGIComponent>(entity);
            if (frames == 101u || frames == 201u) { component->_two_bounce = frames == 201u; event("mode"); }
            if (frames == 301u || frames == 351u) { component->_lighting_enabled = frames == 351u; event("lighting-enable"); }
            if (frames == 401u)
            {
                auto *asset = ResourceMgr::Get().GetAsset("Shaders/hlsl/ray_trace/surfel_lighting.alasset");
                if (asset == nullptr || !ResourceMgr::Get().ReloadAsset(asset)) { fail("Lighting reload failed"); return; }
                event("reload");
            }
            if (frames == 451u || frames == 481u) { component->_max_surfel_count = frames == 451u ? 8192u : 4096u; event("pool-recreate"); }
            if (frames == 501u || frames == 551u) { camera->OutputSize(frames == 501u ? 768u : 512u, frames == 501u ? 384u : 256u); event("resize"); }
            if (frames == 651u)
            {
                const auto legacy = SceneMgr::Get().OpenScene("project://Surfel/03_Shadow_Blocker.almap");
                if (legacy == nullptr) { fail("Legacy scene load failed"); return; }
                u32 count = 0u;
                for (const auto &component : legacy->GetRegister().View<ECS::SurfelGIComponent>())
                {
                    ++count;
                    if (component._two_bounce) { fail("Legacy scene enabled two-bounce by default"); return; }
                }
                if (count == 0u) { fail("Legacy scene contained no Surfel component"); return; }
                event("legacy-scene-default-single");
            }
            if (frames == 701u) { SceneMgr::Get().OpenTemporaryScene(empty_scene); event("empty-scene"); }
            if (frames == 751u) { SceneMgr::Get().OpenTemporaryScene(scene); event("restore-scene"); }
            if (frames == 801u || frames == 851u)
            {
                red->SetVector("_AlbedoValue", frames == 801u ? Vector4f(.1f, .8f, .1f, 1) : Vector4f(.8f, .1f, .1f, 1)); event("material");
            }
            if (frames == 901u || frames == 1001u)
            {
                bright->SetVector("_EmissionValue", frames == 901u ? Vector4f(0, 0, 0, 1) : Vector4f(1, 1, 1, 1)); event("emitter");
            }
            if (frames == 1301u || frames == 1351u || frames == 1401u || frames == 1451u)
            {
                component->_two_bounce = frames == 1351u || frames == 1451u; event("repeat-mode-cycle");
            }
            if (frames == 1051u || frames == 1101u)
            {
                scene->GetRegister().GetComponent<ECS::TransformComponent>(bounce_wall)->SetLocalPosition({frames == 1051u ? 2.0f : 1.5f, 2, 0});
                event("geometry");
            }
        }
        if (mode == L"moving" && frames == 901u)
        {
            scene->GetRegister().GetComponent<ECS::TransformComponent>(moving_occluder)->SetLocalPosition({.5f, .6f, 0});
            event("occluder-in");
        }
        if (bounce_mode == L"two-response" && frames == 901u) { bright->SetVector("_EmissionValue", Vector4f(0, 0, 0, 1)); event("emitter-off"); }
        if (frames == 601u && !compatibility) pose(parallel ? Vector3f(0, 0, mode == L"parallel_backface" ? 3.03f : 2.97f) :
            mode == L"groove" ? Vector3f(0, .6f, 0) : Vector3f(seam ? 0.0f : .75f, 1.5f, 0));
        state._phase = frames <= 600u ? "control" : "blocked";
        state._capture = (frames >= 569u && frames <= 600u) || (frames >= 601u && frames <= 720u) ||
                         frames > run_frames - (run_frames >= 3000u ? 3000u : 32u);
        if ((bounce_mode == L"two-response" || bounce_mode == L"two-life" || mode == L"moving") && frames >= 769u && frames <= 1168u) state._capture = true;
        if (bounce_mode == L"two-life" && (frames == 500u || frames == 525u || frames == 550u || frames == 551u)) state._capture = true;
        if (compatibility)
        {
            state._phase = reference ? "m5" : "single";
            state._capture = frames >= 569u && frames <= 632u;
        }
        const auto sync = GpuResourceRegistry::Get().GetSyncStats();
        const auto pending = GpuResourceRegistry::Get().GetPendingStats();
        resources << frames << ',' << sync._applied_add_count << ',' << sync._applied_retire_count << ',' << sync._collected_resource_count << ','
                  << pending._pending_add_count << ',' << pending._pending_retire_count << '\n';
        gi_feature->RequestLightingStats(); const auto snapshot = gi_feature->LightingStats();
        const auto gpu_times = Profiler::Get().GetPassGPUTime();
        const auto gpu_ms = [&](const String &name) { const auto it = gpu_times.find(name); return it == gpu_times.end() ? -1.0f : it->second; };
        timeline << frames << ',' << g_pGfxContext->GetFrameCount() << ',' << state._phase << ',' << snapshot._budget_frame << ','
                 << snapshot._update_sequence << ',' << snapshot._eligible << ',' << snapshot._updated << ',' << snapshot._actual_rays << ','
                 << snapshot._max_update_age << ',' << app._cpu_frame_ms << ',' << app._render_ms << ',' << snapshot._visibility_frame << ','
                 << snapshot._visibility_checks << ',' << snapshot._visibility_dropped << ',' << snapshot._visibility_blocked << ','
                 << gpu_ms("Surfel Visibility Gather") << ',' << gpu_ms("Surfel Candidate Claim") << ',' << gpu_ms("Surfel Lighting Update") << ','
                 << gpu_ms("Surfel Lighting Snapshot") << ',' << gpu_ms("Surfel Lighting Compose") << ','
                 << std::chrono::duration<double>(std::chrono::steady_clock::now() - run_start).count() << '\n';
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
    SceneMgr::Get().CloseTemporaryScene(); empty_scene.reset(); scene.reset();
    mesh.reset(); split_mesh.reset(); white.reset(); bright.reset(); black.reset(); red.reset();
    pipeline.reset(); RenderPipeline::Register(nullptr); camera.reset(); app.Finalize();
    return errors > 0u || lifecycle_failed || state._capture_failed ? 1 : 0;
}
