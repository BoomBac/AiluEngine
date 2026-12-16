#include "Render/Shader.h"
#include "Render/RenderingData.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Geometry.h"
#include "Render/Texture.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/EngineConfig.h"
#include "Animation/SkinningSystem.h"
#include "AnimationSkinningReadinessFixture.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/LightComponents.h"
#include "RHI/DX12/D3DContext.h"
#include <d3d12sdklayers.h>
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <windows.h>
#include "SceneDrawSubmissionValidation.h"

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;

static ID3D12InfoQueue *s_debug_queue = nullptr;

static LONG WINAPI RecordValidationFailure(EXCEPTION_POINTERS *exception)
{
    const auto code = exception->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != 0x87a)
        return EXCEPTION_CONTINUE_SEARCH;
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(exception->ExceptionRecord->ExceptionAddress), &module))
    {
        wchar_t module_path[MAX_PATH]{};
        GetModuleFileNameW(module, module_path, MAX_PATH);
        std::wcerr << L"Exception module: " << module_path << L'\n' << std::flush;
    }
    if (s_debug_queue != nullptr)
    {
        const auto count = s_debug_queue->GetNumStoredMessagesAllowedByRetrievalFilter();
        for (u64 index = count > 20 ? count - 20 : 0; index < count; ++index)
        {
            SIZE_T size = 0;
            s_debug_queue->GetMessage(index, nullptr, &size);
            Vector<u8> bytes(size);
            auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
            if (SUCCEEDED(s_debug_queue->GetMessage(index, message, &size)))
                std::cerr << "D3D12 " << message->ID << ": " << message->pDescription << '\n' << std::flush;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static u64 s_gpu_error_count = 0u;

static void CheckValidationMessages()
{
    if (s_debug_queue != nullptr)
    {
        for (u64 index = 0u; index < s_debug_queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
        {
            SIZE_T size = 0u;
            s_debug_queue->GetMessage(index, nullptr, &size);
            Vector<u8> bytes(size);
            auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
            if (SUCCEEDED(s_debug_queue->GetMessage(index, message, &size)) &&
                (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR || message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION))
            {
                ++s_gpu_error_count;
                std::cerr << "D3D12 " << message->ID << ": " << message->pDescription << '\n';
            }
        }
    }
}

// This executable changes only runtime objects. Its config and captures belong to the supplied output directory.
class AcceptanceApplication final : public Application
{
public:
    std::function<void()> _prepare_render;
    void Stop() { _state = EApplicationState::EApplicationState_Exit; }
    void Run()
    {
        bool first = true;
        while (State() != EApplicationState::EApplicationState_Exit)
        {
            GetWindow().OnUpdate();
            if (State() == EApplicationState::EApplicationState_Exit)
                break;
            _state = EApplicationState::EApplicationState_Running;
            BeginFrame();
            if (State() == EApplicationState::EApplicationState_Exit)
                break;
            if (first)
                std::cerr << "Updating resources\n" << std::flush;
            UpdateResources(1.f / 60.f);
            if (first)
                std::cerr << "Updating scene\n" << std::flush;
            UpdateScenes(1.f / 60.f);
            if (first)
                std::cerr << "Rendering frame\n" << std::flush;
            if (_prepare_render)
                _prepare_render();
            RenderFrame();
            RenderEditor();
            if (first)
                std::cerr << "Presenting frame\n" << std::flush;
            CheckValidationMessages();
            PresentFrame();
            EndFrame();
            first = false;
        }
    }
};

struct AcceptanceState
{
    WString _output;
    String _phase;
    ECS::SkinningSystem *_skinning = nullptr;
    bool _capture = false;
    Vector<ImageCaptureSessionId> _sessions;
    bool _layer_test = false;
    bool _layer_test_failed = false;
    u32 _layer_test_index = 0u;
    Camera *_layer_test_camera = nullptr;
    Scene *_layer_test_scene = nullptr;
    ECS::Entity _layer_test_entity = ECS::kInvalidEntity;
    AcceptanceApplication *_app = nullptr;
    bool _resolution_test = false;
    bool _resolution_test_failed = false;
    u32 _resolution_test_index = 0u;
    Camera *_resolution_camera_a = nullptr;
    Camera *_resolution_camera_b = nullptr;
    bool _submission_test = false;
    bool _submission_test_done = false;
    bool _submission_test_passed = false;
    u32 _submission_test_frames = 0u;

    void Capture(CommandBuffer &cmd, Texture *texture, const String &suffix)
    {
        ImageCaptureSequenceDesc sequence;
        sequence._output_directory = _output;
        sequence._file_prefix = _phase + "_" + suffix;
        ImageCaptureTextureDesc source;
        source._debug_name = sequence._file_prefix;
        _sessions.push_back(ImageCaptureService::CaptureOnce(cmd, texture, source, sequence));
    }
};

struct LayerMaskCase
{
    u32 _primitive_mask;
    u32 _camera_mask;
    bool _custom_vp;
    bool _expected_visible;
    bool _expected_shadow_visible;
    const char *_name;
};

static constexpr std::array<LayerMaskCase, 10> kLayerMaskCases{{
    {1u, 0u, false, false, false, "camera mask zero"},
    {1u, 1u, false, true, false, "layer one visible to camera one"},
    {1u, 2u, false, false, false, "layer one hidden from camera two"},
    {2u, 1u, false, false, false, "layer two hidden from camera one"},
    {2u, 2u, false, true, false, "layer two visible to camera two"},
    {3u, 2u, false, true, false, "combined layer mask"},
    {1u, 2u, true, false, false, "custom VP keeps layer rejection"},
    {1u, 1u, true, true, false, "custom VP keeps layer visibility"},
    {1u, ~0u, false, true, false, "default layer does not match shadow caster"},
    {65536u, ~0u, false, true, true, "shadow caster layer is culled into shadow view"}
}};

struct ResolutionCase
{
    u32 _camera_index;
    u32 _width;
    u32 _height;
    bool _expected_changed;
};

static constexpr std::array<ResolutionCase, 6> kResolutionCases{{
    {0u, 320u, 180u, true},
    {1u, 640u, 360u, true},
    {0u, 320u, 180u, false},
    {1u, 640u, 360u, false},
    {0u, 1280u, 720u, true},
    {1u, 640u, 360u, false}
}};

static void SetLayerMaskCase(AcceptanceState &state)
{
    if (state._layer_test_index >= kLayerMaskCases.size())
        return;
    const auto &test_case = kLayerMaskCases[state._layer_test_index];
    auto *tag = state._layer_test_scene->GetRegister().GetComponent<ECS::TagComponent>(state._layer_test_entity);
    AL_ASSERT(tag != nullptr);
    tag->_layer_mask = test_case._primitive_mask;
    state._layer_test_camera->_layer_mask = test_case._camera_mask;
    if (test_case._custom_vp)
        state._layer_test_camera->SetViewAndProj(state._layer_test_camera->GetView(), state._layer_test_camera->GetProj());
    else if (state._layer_test_camera->IsCustomVP())
        state._layer_test_camera->LookTo(state._layer_test_camera->Forward(), state._layer_test_camera->Up());
}

class AcceptanceSkinningPass final : public RenderPass
{
public:
    explicit AcceptanceSkinningPass(AcceptanceState &state) : RenderPass("M2Skinning"), _state(state)
    {
        _event = static_cast<ERenderPassEvent>(1);
    }
    void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
    {
        if (_state._skinning != nullptr)
            _state._skinning->RecordRenderGraph(graph, data);
    }
private:
    AcceptanceState &_state;
};

class AcceptanceCapturePass final : public RenderPass
{
public:
    AcceptanceCapturePass(AcceptanceState &state, bool before)
        : RenderPass(before ? "M2DepthBefore" : "M2CaptureAfter"), _state(state), _before(before)
    {
        _event = static_cast<ERenderPassEvent>(before ? 449 : 451);
        _depth = RenderTexture::Create(320, 180, _name, ERenderTargetFormat::kRFloat);
    }

    void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
    {
        if (!_before && _state._skinning != nullptr)
            graph.AddVertexBufferReads(_state._skinning->GetRenderGraphOutputHandles());
        if (!_state._capture)
            return;
        const auto depth = data._rg_handles._depth_target;
        const auto motion = data._rg_handles._motion_vector_tex;
        const auto copy = graph.Import(_depth.get());
        graph.AddPass(_name, {}, [=](RDG::RenderGraphBuilder &builder)
        {
            builder.Read(depth);
            (void)builder.Write(copy);
            if (!_before)
                builder.Read(motion);
        }, [=](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderPassContext &)
        {
            cmd->Blit(depth, copy);
            _state.Capture(*cmd, graph.Resolve<Texture>(copy), _before ? "depth_before" : "depth_after");
            if (!_before)
                _state.Capture(*cmd, graph.Resolve<Texture>(motion), "motion");
        });
    }

private:
    AcceptanceState &_state;
    bool _before;
    Ref<RenderTexture> _depth;
};

class AcceptanceFeature final : public RenderFeature
{
public:
    explicit AcceptanceFeature(AcceptanceState &state)
        : RenderFeature("M2Acceptance"), _state(state), _skinning(state), _before(state, true), _after(state, false) {}
    bool SupportsView(const ResolvedRenderViewConfig &) const override { return true; }
    void AddRenderPasses(Renderer &renderer, const RenderPassContext &rendering_data,
                         const ResolvedRenderViewConfig &view_config) override
    {
        if (_state._submission_test && ++_state._submission_test_frames == 90u)
        {
            _state._submission_test_passed = false;
            for (const auto &[queue, objects] : *rendering_data._view._cull_results)
            {
                if (!objects.empty())
                {
                    _state._submission_test_passed = Tests::ValidateSceneDrawBatches(objects.front());
                    break;
                }
            }
            _state._submission_test_done = true;
            _state._app->Stop();
        }
        if (_state._layer_test && _state._layer_test_index < kLayerMaskCases.size() &&
            rendering_data._view._camera != nullptr && _state._layer_test_camera != nullptr &&
            rendering_data._view._camera->RuntimeId() == _state._layer_test_camera->RuntimeId())
        {
            const auto &test_case = kLayerMaskCases[_state._layer_test_index];
            bool is_visible = false;
            bool is_shadow_visible = false;
            for (const auto &view : renderer.FrameViews())
            {
                if (view._camera_runtime_id != _state._layer_test_camera->RuntimeId())
                    continue;
                for (const auto &[queue, objects] : view._cull_result)
                    is_visible |= std::any_of(objects.begin(), objects.end(), [this](const auto &object)
                    {
                        return object._entity == static_cast<u32>(_state._layer_test_entity);
                    });
            }
            const auto *shadow_set = rendering_data._view._shadow_set;
            u32 shadow_view_count = 0u;
            if (shadow_set != nullptr)
            {
                shadow_view_count = static_cast<u32>(shadow_set->_views.size());
                if (test_case._expected_shadow_visible && rendering_data._scene_data._scene_primitives != nullptr &&
                    !rendering_data._scene_data._scene_primitives->empty())
                    std::cout << "ShadowMask primitive=" << rendering_data._scene_data._scene_primitives->front()._layer_mask
                              << " view=" << shadow_set->_views.front()._camera._layer_mask << '\n' << std::flush;
                for (const auto &shadow_view : shadow_set->_views)
                    for (const auto &[queue, objects] : shadow_view._cull_result)
                        is_shadow_visible |= std::any_of(objects.begin(), objects.end(), [this](const auto &object)
                        {
                            return object._entity == static_cast<u32>(_state._layer_test_entity);
                        });
            }
            const bool passed = is_visible == test_case._expected_visible &&
                is_shadow_visible == test_case._expected_shadow_visible;
            std::cout << "LayerMask " << test_case._name << " visible=" << is_visible << " expected="
                      << test_case._expected_visible << " shadow_visible=" << is_shadow_visible << " shadow_expected="
                      << test_case._expected_shadow_visible << " shadow_views=" << shadow_view_count << '\n' << std::flush;
            _state._layer_test_failed |= !passed;
            ++_state._layer_test_index;
            if (_state._layer_test_index == kLayerMaskCases.size())
                _state._app->Stop();
        }
        if (_state._resolution_test && _state._resolution_test_index < kResolutionCases.size())
        {
            const auto &test_case = kResolutionCases[_state._resolution_test_index];
            Camera *expected_camera = test_case._camera_index == 0u
                ? _state._resolution_camera_a : _state._resolution_camera_b;
            const bool passed = rendering_data._view._camera != nullptr && expected_camera != nullptr &&
                rendering_data._view._camera->RuntimeId() == expected_camera->RuntimeId() &&
                rendering_data._view._is_res_changed == test_case._expected_changed;
            std::cout << "ResolutionState camera=" << test_case._camera_index << " size=" << test_case._width << 'x'
                      << test_case._height << " changed=" << rendering_data._view._is_res_changed << " expected="
                      << test_case._expected_changed << '\n' << std::flush;
            _state._resolution_test_failed |= !passed;
            ++_state._resolution_test_index;
            if (_state._resolution_test_index == kResolutionCases.size())
                _state._app->Stop();
        }
        renderer.EnqueuePass(&_skinning);
        renderer.EnqueuePass(&_before);
        renderer.EnqueuePass(&_after);
    }
private:
    AcceptanceState &_state;
    AcceptanceSkinningPass _skinning;
    AcceptanceCapturePass _before;
    AcceptanceCapturePass _after;
};

static Ref<Mesh> CreateQuad(bool deform = false)
{
    Ref<Mesh> mesh = deform ? MakeRef<SkeletonMesh>("M2DeformQuad") : MakeRef<Mesh>("M2AcceptanceQuad");
    mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>{{-1, -1, 0}, {-1, 1, 0}, {1, 1, 0}, {1, -1, 0}});
    mesh->SetNormals(HeapVector<Vector3f, EMemoryTag::kResource>(4, Vector3f(0, 0, -1)));
    mesh->SetTangents(HeapVector<Vector4f, EMemoryTag::kResource>(4, Vector4f(1, 0, 0, 1)));
    mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0, 1}, {0, 0}, {1, 0}, {1, 1}});
    mesh->SetVerticesCount(4);
    mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0, 1, 2, 0, 2, 3});
    const Vector<AABB> bounds(2, AABB(Vector3f(-1, -1, -.01f), Vector3f(1.2f, 1, .01f)));
    mesh->SetBounds(bounds);
    if (deform)
    {
        auto *skeleton_mesh = static_cast<SkeletonMesh *>(mesh.get());
        skeleton_mesh->SetBoneWeights(HeapVector<Vector4f, EMemoryTag::kResource>(4, Vector4f(1, 0, 0, 0)));
        skeleton_mesh->SetBoneIndices(HeapVector<Vector4D<u32>, EMemoryTag::kResource>(4, Vector4D<u32>(0, 0, 0, 0)));
    }
    mesh->Apply();
    return mesh;
}

int wmain(int argc, wchar_t **argv)
{
    std::cerr << "Acceptance entry\n" << std::flush;
    pow2::Assert::SetLoggingHandler();
    InstallCrashHandler();
    AddVectoredExceptionHandler(1, RecordValidationFailure);
    _set_invalid_parameter_handler([](const wchar_t *, const wchar_t *, const wchar_t *, unsigned int, uintptr_t)
    {
        RaiseException(EXCEPTION_BREAKPOINT, 0, 0, nullptr);
    });
    LogMgr::Init();
    if (argc != 4 && argc != 5)
    {
        std::cerr << "Usage: MotionVectorGpuAcceptance project.ailuproject output_directory engine_config.json [phase]\n";
        return 2;
    }
    std::filesystem::create_directories(argv[2]);
    Application::SetEngineConfigPath(argv[3]);
    std::cerr << "Config set\n" << std::flush;
    Microsoft::WRL::ComPtr<ID3D12Debug> debug_controller;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug_controller))))
    {
        std::cerr << "D3D12 debug layer unavailable\n";
        return 3;
    }
    debug_controller->EnableDebugLayer();
    AcceptanceApplication app;
    ApplicationInitContext init;
    init._project_file_path = argv[1];
    init._enable_audio = false;
    init._batch = true;
    if (argc == 5 && std::filesystem::path(argv[4]).string() == "skinning_readiness")
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320;
    desc._window_height = desc._gameview_height = 180;
    std::cerr << "Initializing application\n" << std::flush;
    if (app.Initialize(desc, init) != 0)
        return 3;
    std::cerr << "Application initialized\n" << std::flush;
    // Keep validation enabled, but allow unsupported input streams to reach capture instead of breaking the process.
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> debug_queue;
    auto *device = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice();
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&debug_queue))))
    {
        debug_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false);
        debug_queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false);
        s_debug_queue = debug_queue.Get();
        std::cerr << "D3D12 validation enabled\n";
    }
    else
    {
        std::cerr << "D3D12 InfoQueue unavailable\n";
        return 3;
    }
    app.SetMultiThreadRendering(false);
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);

    Camera camera(16.f / 9.f, .1f, 100.f);
    camera.SetLens(60.f, 16.f / 9.f, .1f, 100.f);
    camera.Position({0, 0, -5});
    camera.MarkDirty();
    camera.RecalculateMatrix();
    camera.OutputSize(320, 180);
    Camera::sScene = Camera::sMain = Camera::sCurrent = &camera;
    auto pipeline = MakeScope<RenderPipeline>();
    RenderPipeline::Register(pipeline.get());
    std::cerr << "Pipeline initialized\n" << std::flush;
    auto scene = MakeRef<Scene>("M2AcceptanceTemporary");
    auto material = Material::CreateStandard("M2AcceptanceMaterial");
    material->SetCullMode(ECullMode::kNone);
    material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 1));
    material->SetFloat("_AlphaCulloff", .5f);
    auto texture = Texture2D::Create(16, 16, ETextureFormat::kRGBA32);
    Vector<u8> alpha_pixels(16u * 16u * 4u, 255u);
    for (u16 y = 0; y < 16; ++y)
        for (u16 x = 0; x < 16; ++x)
            alpha_pixels[(y * 16u + x) * 4u + 3u] = x < 8 ? 255u : 0u;
    texture->SetPixelData(alpha_pixels.data(), 0u, 0u);
    texture->Apply();
    auto rigid_mesh = CreateQuad();
    std::cerr << "Rigid mesh initialized\n" << std::flush;
    auto deform_mesh = CreateQuad(true);
    auto alpha_mesh = CreateQuad();
    std::cerr << "Deform mesh initialized\n" << std::flush;
    const auto entity = scene->AddObject(rigid_mesh, material);
    auto *layer_tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
    if (layer_tag == nullptr)
        layer_tag = &scene->GetRegister().AddComponent<ECS::TagComponent>(entity);
    std::cerr << "Entity created\n" << std::flush;
    SceneMgr::Get().OpenTemporaryScene(scene);
    std::cerr << "Temporary scene opened\n" << std::flush;
    Camera::sCurrent = &camera;
    auto renderer = RenderPipeline::Get().GetRenderer();
    for (auto feature : renderer->GetFeatures())
        feature->SetActive(false);
    AcceptanceState state;
    state._output = argv[2];
    auto feature = MakeScope<AcceptanceFeature>(state);
    renderer->AddFeature(feature.get());
    std::cerr << "Capture feature registered\n" << std::flush;

    if (argc == 5 && (std::filesystem::path(argv[4]).string() == "skinning_readiness" ||
                     std::filesystem::path(argv[4]).string() == "submission_batch"))
    {
        bool passed = false;
        if (std::filesystem::path(argv[4]).string() == "submission_batch")
        {
            passed = Tests::ValidateMotionDrawCaches(argv[2], *material, *rigid_mesh->GetVertexBuffer(), *deform_mesh->GetVertexBuffer());
            state._submission_test = true;
            state._app = &app;
            if (passed)
                app.Run();
            passed &= state._submission_test_done && state._submission_test_passed;
        }
        else
        {
            passed = Tests::RunAnimationSkinningReadiness(app, *static_cast<SkeletonMesh *>(deform_mesh.get()), camera, argv[2]);
        }
        CheckValidationMessages();
        passed &= s_gpu_error_count == 0u;
        std::cout << "D3D12 errors=" << s_gpu_error_count << '\n' << std::flush;
        feature->SetActive(false);
        feature.reset();
        scene.reset();
        material.reset();
        texture.reset();
        rigid_mesh.reset();
        deform_mesh.reset();
        alpha_mesh.reset();
        pipeline.reset();
        RenderPipeline::Register(nullptr);
        s_debug_queue = nullptr;
        Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
        app.Finalize();
        return passed ? 0 : 1;
    }

    const Vector<String> phases{"rg_first", "rg_static", "rg_teleport_control", "rg_reset", "rg_rigid",
        "rg_alpha_value", "rg_alpha_texture", "rg_alpha_tinted", "rg_cpu_deform", "rg_static_repeat", "rg_rigid_repeat",
        "rg_alpha_texture_repeat", "rg_cpu_skinning_move", "rg_cpu_skinning_hold", "rg_gpu_skinning_move", "rg_gpu_skinning_hold",
        "layer_mask", "resolution_state"};
    u32 frame = 0, phase_index = 0, phase_frame = 0;
    const String selected_phase = argc == 5 ? std::filesystem::path(argv[4]).string() : "";
    if (!selected_phase.empty())
    {
        const auto found = std::find(phases.begin(), phases.end(), selected_phase);
        if (found == phases.end())
            return 2;
        phase_index = static_cast<u32>(std::distance(phases.begin(), found));
    }
    state._layer_test = selected_phase == "layer_mask";
    state._layer_test_camera = &camera;
    state._layer_test_scene = scene.get();
    state._layer_test_entity = entity;
    state._app = &app;
    if (state._layer_test)
    {
        SetLayerMaskCase(state);
        const auto light_entity = scene->AddObject("LayerMaskShadowLight");
        auto &light = scene->GetRegister().AddComponent<ECS::LightComponent>(light_entity);
        light._type = ECS::ELightType::kDirectional;
        light._light._light_dir = Vector4f(0.f, -1.f, 0.f, 0.f);
        light._shadow._is_cast_shadow = true;
    }
    Camera alternate_camera(16.f / 9.f, .1f, 100.f);
    alternate_camera.SetLens(60.f, 16.f / 9.f, .1f, 100.f);
    alternate_camera.Position({0, 0, -5});
    alternate_camera.MarkDirty();
    alternate_camera.RecalculateMatrix();
    alternate_camera.OutputSize(640u, 360u);
    state._resolution_test = selected_phase == "resolution_state";
    state._resolution_camera_a = &camera;
    state._resolution_camera_b = &alternate_camera;
    bool failed = false;
    // Resource warm-up uses a separate camera, so rg_first is the first submission of the test camera.
    Camera warmup = camera;
    Camera::sCurrent = &warmup;
    auto skinning = MakeScope<ECS::SkinningSystem>();
    const auto pose = skinning->CreatePoseHandle();
    const bool compute_skinning = g_engine_config._enable_compute_skinning;
    g_engine_config._enable_compute_skinning = false;
    app._prepare_render = [&]()
    {
        if (state._layer_test || state._resolution_test)
        {
            state._skinning = nullptr;
            return;
        }
        state._skinning = phase_index >= 12 ? skinning.get() : nullptr;
        if (phase_index < 12)
            return;
        g_engine_config._enable_compute_skinning = phase_index >= 14;
        skinning->BeginFrame();
        Vector<Matrix4x4f> palette(1, Matrix4x4f::Identity());
        palette[0][3][0] = .005f * float(phase_index == 12 || phase_index == 14 ? phase_frame : 90u);
        if (phase_index >= 14)
        {
            skinning->UploadPose(pose, std::span<const Matrix4x4f>(palette.data(), palette.size()));
            skinning->SetEntityPose(entity, pose);
            skinning->Acquire(static_cast<SkeletonMesh *>(deform_mesh.get()), pose, entity);
        }
        else
        {
            skinning->Submit(static_cast<SkeletonMesh *>(deform_mesh.get()), palette, 4u, entity);
            skinning->WaitFor();
        }
    };
    app._before_update += [&]()
    {
        ++frame;
        if (frame == 1 || frame % 90 == 0)
            std::cerr << "Frame " << frame << '\n' << std::flush;
        state._capture = false;
        if (state._layer_test)
        {
            if (state._layer_test_index >= kLayerMaskCases.size())
            {
                app.Stop();
                return;
            }
            state._phase = "layer_mask";
            Camera::sCurrent = &camera;
            SetLayerMaskCase(state);
            return;
        }
        if (state._resolution_test)
        {
            if (state._resolution_test_index >= kResolutionCases.size())
            {
                app.Stop();
                return;
            }
            const auto &test_case = kResolutionCases[state._resolution_test_index];
            Camera *selected_camera = test_case._camera_index == 0u ? &camera : &alternate_camera;
            selected_camera->OutputSize(test_case._width, test_case._height);
            Camera::sCurrent = selected_camera;
            return;
        }
        if (frame > 1800)
        {
            std::cerr << "Acceptance timeout\n";
            failed = true;
            app.Stop();
            return;
        }
        if (frame < 90)
            return;
        if (!state._sessions.empty())
        {
            bool complete = true;
            for (auto session : state._sessions)
            {
                const auto status = ImageCaptureService::GetStatus(session);
                if (status._state == EImageCaptureState::kFailed)
                {
                    std::cerr << state._phase << ": " << status._error << '\n';
                    failed = true;
                    app.Stop();
                    return;
                }
                complete &= status._state == EImageCaptureState::kCompleted;
            }
            if (!complete)
                return;
            std::cout << state._phase << " captured\n" << std::flush;
            state._sessions.clear();
            ++phase_index;
            phase_frame = 0;
            if (phase_index == phases.size() || !selected_phase.empty())
            {
                app.Stop();
                return;
            }
        }
        state._phase = phases[phase_index];
        Camera::sCurrent = &camera;
        if (phase_frame++ == 0)
        {
            material->DisableKeyword("ALPHA_TEST");
            material->DisableKeyword("CPU_DEFORM");
            if (auto *component = scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity))
                component->_p_mesh = rigid_mesh;
            material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 1));
            material->SetInt("_SamplerMask", 0);
            if (phase_index == 2 || phase_index == 3)
            {
                camera.Position({phase_index == 2 ? 3.f : -3.f, 0, -5});
                camera.MarkDirty();
                camera.RecalculateMatrix();
                if (phase_index == 3)
                    camera.MarkTemporalHistoryReset();
            }
            if (phase_index >= 4)
            {
                camera.Position({0, 0, -5});
                camera.MarkDirty();
                camera.RecalculateMatrix();
                camera.MarkTemporalHistoryReset();
            }
            if ((phase_index >= 5 && phase_index <= 7) || phase_index == 11)
            {
                // Exercise the ordinary production mesh with UV0 at TEXCOORD0.
                scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity)->_p_mesh = alpha_mesh;
                material->EnableKeyword("ALPHA_TEST");
                if (phase_index != 5)
                {
                    material->SetTexture("_AlbedoTex", texture.get());
                    material->SetInt("_SamplerMask", 1);
                }
                if (phase_index == 7)
                    material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, .25f));
            }
            if (phase_index >= 12)
            {
                if (scene->GetRegister().GetComponent<ECS::CSkeletonMesh>(entity) == nullptr)
                {
                    scene->GetRegister().RemoveComponent<ECS::StaticMeshComponent>(entity);
                    auto &component = scene->GetRegister().AddComponent<ECS::CSkeletonMesh>(entity);
                    component._p_mesh = std::static_pointer_cast<SkeletonMesh>(deform_mesh);
                    component._p_mats = {material};
                    component._transformed_aabbs.resize(deform_mesh->SubmeshCount() + 1u);
                }
                scene->GetRegister().GetComponent<ECS::TransformComponent>(entity)->SetLocalPosition({0, 0, 0});
            }
            if (phase_index == 8)
            {
                // Use the production SkeletonMesh layout: UV at TEXCOORD0, previous positions at TEXCOORD1.
                // The pass selects CPU_DEFORM from the vertex layout, without changing shared material keywords.
                scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity)->_p_mesh = deform_mesh;
                const Vector<Vector3f> deformed{{-.8f, -1, 0}, {-.8f, 1, 0}, {1.2f, 1, 0}, {1.2f, -1, 0}};
                deform_mesh->GetVertexBuffer()->SetData(reinterpret_cast<const u8 *>(deformed.data()),
                    static_cast<u32>(deformed.size() * sizeof(Vector3f)), 0u, 0u);
                scene->GetRegister().GetComponent<ECS::TransformComponent>(entity)->SetLocalPosition({0, 0, 0});
            }
        }
        if ((phase_index >= 4 && phase_index <= 7) || (phase_index >= 10 && phase_index <= 11))
        {
            auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(entity);
            transform->SetLocalPosition({.005f * float(phase_frame), 0, 0});
        }
        if (phase_frame == 89)
        {
            const auto pass = material->GetActiveShader()->FindPass("MotionVector");
            Mesh *mesh = phase_index >= 12 ? deform_mesh.get()
                : scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(entity)->_p_mesh.get();
            auto *vertex_buffer = ECS::SkinningSystem::ResolveVertexBuffer(mesh, entity);
            if (vertex_buffer == nullptr)
                vertex_buffer = mesh->GetVertexBuffer().get();
            const auto variant = material->GetMotionVectorVariantHash(pass, vertex_buffer);
            std::cerr << state._phase << " variant=" << variant << " cutoff=" << material->GetFloat("_AlphaCulloff")
                << " mask=" << material->GetUint("_SamplerMask") << " alpha=" << material->GetVector("_AlbedoValue").w << '\n';
            for (const auto &element : material->GetActiveShader()->PipelineInputLayout(pass, variant).GetBufferDesc())
                std::cerr << "Input semantic=" << unsigned(element._semantic) << " stream=" << unsigned(element.Stream)
                    << " type=" << unsigned(element.Type) << '\n';
        }
        // First/reset/cut captures are immediate. Other phases allow asynchronous shader variants to become ready.
        state._capture = phase_index == 0 || phase_index == 2 || phase_index == 3 || phase_frame >= 90;
    };
    app.Run();
    CheckValidationMessages();
    std::cout << "D3D12 errors=" << s_gpu_error_count << '\n' << std::flush;
    failed |= s_gpu_error_count != 0u;
    failed |= state._layer_test &&
        (state._layer_test_failed || state._layer_test_index != kLayerMaskCases.size());
    failed |= state._resolution_test &&
        (state._resolution_test_failed || state._resolution_test_index != kResolutionCases.size());
    feature->SetActive(false);
    feature.reset();
    scene.reset();
    material.reset();
    texture.reset();
    rigid_mesh.reset();
    deform_mesh.reset();
    app._prepare_render = {};
    skinning.reset();
    g_engine_config._enable_compute_skinning = compute_skinning;
    alpha_mesh.reset();
    pipeline.reset();
    RenderPipeline::Register(nullptr);
    s_debug_queue = nullptr;
    Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    app.Finalize();
    return failed ? 1 : 0;
}
