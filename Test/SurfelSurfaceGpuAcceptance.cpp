#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Animation/SkinningSystem.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "RHI/DX12/D3DContext.h"
#include "Scene/Scene.h"
#include <d3d12sdklayers.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <windows.h>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;

class SurfaceAcceptanceApp final : public Application
{
public:
    std::function<void()> _step;
    std::function<void()> _skin;
    void Stop() { _state = EApplicationState::EApplicationState_Exit; }
    void Run()
    {
        while (State() != EApplicationState::EApplicationState_Exit)
        {
            _dispatcher.PumpTasks();
            GetWindow().OnUpdate();
            _state = EApplicationState::EApplicationState_Running;
            BeginFrame();
            UpdateResources(1.0f / 60.0f);
            _step();
            if (State() == EApplicationState::EApplicationState_Exit) break;
            UpdateScenes(1.0f / 60.0f);
            _skin();
            RenderFrame();
            PresentFrame();
            EndFrame();
        }
    }
};

struct SurfaceCaptureState
{
    WString _output;
    String _phase;
    ECS::SkinningSystem *_skinning = nullptr;
    bool _capture = false;
    ImageCaptureSessionId _session = 0u;
};

class SurfaceAcceptancePass final : public RenderPass
{
public:
    SurfaceAcceptancePass(SurfaceCaptureState &state, bool skin) : RenderPass(skin ? "SurfaceTestSkin" : "SurfaceTestCapture"), _state(state), _skin(skin)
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
        if (!_state._capture) return;
        const auto color = data._rg_handles._color_target;
        graph.AddPass(_name, {}, [color](RDG::RenderGraphBuilder &builder) { builder.Read(color); },
            [this, color](RDG::RenderGraph &graph, CommandBuffer *cmd, const RenderingData &)
            {
                ImageCaptureSequenceDesc sequence;
                sequence._output_directory = _state._output + L"/" + std::filesystem::path(_state._phase).wstring();
                sequence._file_prefix = _state._phase;
                ImageCaptureTextureDesc source;
                source._debug_name = _state._phase;
                _state._session = ImageCaptureService::CaptureOnce(*cmd, graph.Resolve<Texture>(color), source, sequence);
                _state._capture = false;
            });
    }
private:
    SurfaceCaptureState &_state;
    bool _skin;
};

class SurfaceAcceptanceFeature final : public RenderFeature
{
public:
    explicit SurfaceAcceptanceFeature(SurfaceCaptureState &state) : RenderFeature("SurfaceAcceptance"), _skin(state, true), _capture(state, false) {}
    void AddRenderPasses(Renderer &renderer, const RenderingData &) override
    {
        renderer.EnqueuePass(&_skin);
        renderer.EnqueuePass(&_capture);
    }
private:
    SurfaceAcceptancePass _skin;
    SurfaceAcceptancePass _capture;
};

static Ref<Mesh> MakeQuad(bool skinned, bool split = false)
{
    Ref<Mesh> mesh = skinned ? MakeRef<SkeletonMesh>("SurfaceSkin") : MakeRef<Mesh>("SurfaceRigid");
    mesh->SetVertices(Vector<Vector3f>{{-.7f, -.8f, 0}, {-.7f, .8f, 0}, {.7f, .8f, 0}, {.7f, -.8f, 0}});
    mesh->SetNormals(Vector<Vector3f>(4, Vector3f(0, 0, -1)));
    mesh->SetTangents(Vector<Vector4f>(4, Vector4f(1, 0, 0, 1)));
    mesh->SetUVs(Vector<Vector2f>{{0, 1}, {0, 0}, {1, 0}, {1, 1}});
    mesh->SetVerticesCount(4);
    if (split) { mesh->AddSubmesh(Vector<u32>{0, 1, 2}); mesh->AddSubmesh(Vector<u32>{0, 2, 3}); }
    else mesh->AddSubmesh(Vector<u32>{0, 1, 2, 0, 2, 3});
    mesh->SetBounds(Vector<AABB>(split ? 3u : 2u, AABB(Vector3f(-.7f, -.8f, -.01f), Vector3f(.7f, .8f, .6f))));
    if (skinned)
    {
        auto *skin = static_cast<SkeletonMesh *>(mesh.get());
        skin->SetBoneWeights(Vector<Vector4f>(4, Vector4f(1, 0, 0, 0)));
        skin->SetBoneIndices(Vector<Vector4D<u32>>(4, Vector4D<u32>(0, 0, 0, 0)));
    }
    mesh->Apply();
    return mesh;
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 5) { std::cerr << "Usage: project output config engine-resource-root (staged pool-capture shader)\n"; return 2; }
    pow2::Assert::SetLoggingHandler();
    LogMgr::Init();
    Application::SetEngineConfigPath(argv[3]);
    Microsoft::WRL::ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
    SurfaceAcceptanceApp app;
    ApplicationInitContext init;
    init._project_file_path = argv[1]; init._runtime_engine_root = argv[4]; init._enable_audio = false; init._batch = true;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 768u; desc._window_height = desc._gameview_height = 384u;
    if (app.Initialize(desc, init) != 0) return 3;
    // Publish startup resources before switching workers: stopping the async worker can drain its queued uploads.
    GpuResourceRegistry::Get().Sync(g_pGfxContext->GetFenceValueGPU());
    app.SetMultiThreadRendering(false);
    auto *noise = ResourceMgr::Get().Get<Texture2D>("Textures/blue_noise.alasset");
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
    static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice()->QueryInterface(IID_PPV_ARGS(&queue));
    static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->DebugMessagePreservation()->store(true);
    if (queue) { queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false); queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false); }
    Camera camera(2.0f, .1f, 100.0f);
    camera.SetLens(60.0f, 2.0f, .1f, 100.0f); camera.Position({0, 0, -5}); camera.MarkDirty(); camera.RecalculateMatrix(); camera.OutputSize(768, 384);
    Camera::sScene = Camera::sMain = Camera::sCurrent = &camera;
    auto pipeline = MakeScope<RenderPipeline>(); RenderPipeline::Register(pipeline.get());
    auto material = Material::CreateStandard("SurfaceMaterial");
    auto second_material = Material::CreateStandard("SurfaceSecondMaterial");
    material->SetCullMode(ECullMode::kNone); second_material->SetCullMode(ECullMode::kNone);
    material->SetFloat("_AlphaCulloff", .5f); material->SetInt("_SamplerMask", 0);
    material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 1));
    second_material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 1));
    auto rigid = MakeQuad(false, true), replacement = MakeQuad(false), deform = MakeQuad(true);
    Ref<Scene> scene;
    ECS::Entity rigid_entity{}, skin_entity{};
    auto create_scene = [&](bool with_skin, float z)
    {
        auto next = MakeRef<Scene>(with_skin ? "SurfaceSceneA" : "SurfaceSceneB");
        const auto gi_entity = next->AddObject("GI");
        auto &gi = next->GetRegister().AddComponent<ECS::SurfelGIComponent>(gi_entity);
        gi._debug_draw_surfels = false; gi._spawn_spacing_scale = 3.0f; gi._max_surfel_count = 50000u; gi._max_lighting_updates_per_frame = 4096u;
        rigid_entity = next->AddObject(rigid, Vector<Ref<Material>>{material, second_material});
        next->GetRegister().GetComponent<ECS::TransformComponent>(rigid_entity)->SetLocalPosition({with_skin ? -.9f : 0.0f, 0, z});
        if (with_skin)
        {
            skin_entity = next->AddObject(deform, material);
            next->GetRegister().RemoveComponent<ECS::StaticMeshComponent>(skin_entity);
            auto &component = next->GetRegister().AddComponent<ECS::CSkeletonMesh>(skin_entity);
            component._p_mesh = std::static_pointer_cast<SkeletonMesh>(deform); component._p_mats = {material}; component._transformed_aabbs.resize(2u);
            next->GetRegister().GetComponent<ECS::TransformComponent>(skin_entity)->SetLocalPosition({.9f, 0, z});
        }
        SceneMgr::Get().OpenTemporaryScene(next); scene = std::move(next); Camera::sCurrent = &camera;
    };
    create_scene(true, 0.0f);
    auto *renderer = pipeline->GetRenderer();
    for (auto *feature : renderer->GetFeatures())
    {
        feature->SetActive(feature->Name() == "SurfelGI");
        std::cout << "Feature " << feature->Name() << " active=" << feature->IsActive() << '\n';
    }
    auto skinning = MakeScope<ECS::SkinningSystem>(); auto pose = skinning->CreatePoseHandle();
    SurfaceCaptureState state; state._output = argv[2]; state._skinning = skinning.get();
    auto feature = MakeScope<SurfaceAcceptanceFeature>(state); renderer->AddFeature(feature.get());
    const Vector<String> phases{"cpu_before", "cpu_changed", "cpu_hold", "gpu_before", "gpu_changed", "gpu_hold",
                                "disabled", "reenabled", "mesh_replaced", "scene_b", "scene_a2", "cutout", "cutout_recovered"};
    u32 phase = 0u, phase_frame = 0u, frames = 0u; bool failed = false;
    const bool original_compute = g_engine_config._enable_compute_skinning;
    std::filesystem::create_directories(argv[2]);
    std::ofstream timeline(std::filesystem::path(argv[2]) / "timeline.csv");
    timeline << "phase,frame,entity,skin_version\n";
    app._step = [&]()
    {
        if (++frames > 4000u) { failed = true; app.Stop(); return; }
        if (frames == 100u) renderer->SetShadingMode(EShadingMode::kWireframe);
        if (frames == 103u) renderer->SetShadingMode(EShadingMode::kLit);
        if (state._session != 0u)
        {
            const auto status = ImageCaptureService::GetStatus(state._session);
            if (status._state == EImageCaptureState::kFailed) { std::cerr << status._error << '\n'; failed = true; app.Stop(); return; }
            if (status._state != EImageCaptureState::kCompleted) return;
            std::cout << state._phase << " captured\n" << std::flush;
            state._session = 0u; ++phase; phase_frame = 0u;
            if (phase == phases.size()) { app.Stop(); return; }
        }
        state._phase = phases[phase];
        if (phase_frame == 0u)
        {
            if (phase == 3u)
            {
                skinning = MakeScope<ECS::SkinningSystem>(); pose = skinning->CreatePoseHandle(); state._skinning = skinning.get();
            }
            if (phase == 6u) scene->SetEntityEnabled(rigid_entity, false);
            if (phase == 7u) scene->SetEntityEnabled(rigid_entity, true);
            if (phase == 8u) scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(rigid_entity)->_p_mesh = replacement;
            if (phase == 9u) { create_scene(false, 1.0f); state._skinning = nullptr; }
            if (phase == 10u) { create_scene(true, 0.0f); state._skinning = skinning.get(); }
            if (phase == 11u) { material->EnableKeyword("ALPHA_TEST"); material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 0)); }
            if (phase == 12u) { material->DisableKeyword("ALPHA_TEST"); material->SetVector("_AlbedoValue", Vector4f(1, 1, 1, 1)); }
        }
        ++phase_frame;
        const u32 warmup = phase == 0u ? 300u : (phase == 1u || phase == 4u || phase == 6u ? 2u : 120u);
        state._capture = phase_frame == warmup;
        if (state._capture) std::cout << "Capture readiness noise=" << (noise != nullptr && noise->IsReady())
                                     << " gi_components=" << scene->GetRegister().View<ECS::SurfelGIComponent>().size() << '\n' << std::flush;
        if (state._capture && phase == 0u) renderer->GetRenderGraph()._is_debug = true;
    };
    app._skin = [&]()
    {
        if (state._skinning == nullptr) return;
        g_engine_config._enable_compute_skinning = phase >= 3u && phase <= 8u;
        skinning->BeginFrame();
        Vector<Matrix4x4f> palette(1u, Matrix4x4f::Identity());
        palette[0][3][2] = phase == 0u || phase >= 10u ? 0.0f : (phase < 4u ? .2f : .4f);
        if (phase == 3u) palette[0][3][2] = .2f + .001f * static_cast<f32>(phase_frame);
        if (g_engine_config._enable_compute_skinning)
        {
            skinning->UploadPose(pose, std::span<const Matrix4x4f>(palette.data(), palette.size()));
            skinning->SetEntityPose(static_cast<u32>(skin_entity), pose);
            skinning->Acquire(static_cast<SkeletonMesh *>(deform.get()), pose, static_cast<u32>(skin_entity));
        }
        else { skinning->Submit(static_cast<SkeletonMesh *>(deform.get()), palette, 4u, static_cast<u32>(skin_entity)); skinning->WaitFor(); }
        if (state._capture) timeline << state._phase << ',' << frames << ',' << skin_entity << ','
                                    << ECS::SkinningSystem::ResolveSkinVersion(deform.get(), static_cast<u32>(skin_entity)) << '\n';
    };
    app.Run();
    u64 errors = 0u;
    if (queue) for (u64 index = 0u; index < queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
    {
        SIZE_T size = 0u; queue->GetMessage(index, nullptr, &size); Vector<u8> bytes(size);
        auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
        if (SUCCEEDED(queue->GetMessage(index, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
        { ++errors; std::cerr << message->ID << ": " << message->pDescription << '\n'; }
    }
    std::cout << "InfoQueue errors=" << errors << " frames=" << frames << '\n'; failed |= errors != 0u;
    feature->SetActive(false); feature.reset(); app._step = {}; app._skin = {};
    SceneMgr::Get().CloseTemporaryScene(); scene.reset(); skinning.reset();
    rigid.reset(); replacement.reset(); deform.reset(); material.reset(); second_material.reset();
    g_engine_config._enable_compute_skinning = original_compute;
    pipeline.reset(); RenderPipeline::Register(nullptr); Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    app.Finalize();
    return failed ? 1 : 0;
}
