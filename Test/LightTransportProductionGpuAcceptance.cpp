#include "Render/RenderingData.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Camera.h"
#include "Render/Features/RayTraceGI.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/ImageCapture/ImageCaptureTypes.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Render/RenderPipeline.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"

#include <Windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;

namespace
{
    class AcceptanceApplication;

    struct AcceptanceState
    {
        class AcceptanceApplication *_app = nullptr;
        RayTraceGI *_ray_trace = nullptr;
        u64 _view_id = 0u;
        u64 _dispatch_base = 0u;
        u64 _previous_capture_frame = 0u;
        u32 _sample_count = 0u;
        u32 _captured_samples = 0u;
        u32 _variant = 0u;
        bool _capture_guides = false;
        bool _hardware_ray_tracing = false;
        bool _armed = false;
        bool _capture_failed = false;
        String _error;
        ImageCaptureSessionId _raw_session = 0u;
        ImageCaptureSessionId _guide_albedo_session = 0u;
        ImageCaptureSessionId _guide_normal_session = 0u;
        std::filesystem::path _output_directory;
        std::ofstream _samples_report;
    };

    class AcceptanceApplication final : public Application
    {
    public:
        std::function<void()> _before_update;
        std::function<void()> _prepare_render;
        std::function<void()> _after_render;

        void Stop() { _state = EApplicationState::EApplicationState_Exit; }

        void Run()
        {
            while (State() != EApplicationState::EApplicationState_Exit)
            {
                GetWindow().OnUpdate();
                if (State() == EApplicationState::EApplicationState_Exit)
                    break;
                _state = EApplicationState::EApplicationState_Running;
                BeginFrame();
                if (State() == EApplicationState::EApplicationState_Exit)
                    break;
                if (_before_update) _before_update();
                if (State() == EApplicationState::EApplicationState_Exit)
                    break;
                UpdateResources(1.0f / 60.0f);
                UpdateScenes(1.0f / 60.0f);
                if (_prepare_render) _prepare_render();
                RenderFrame();
                if (_after_render) _after_render();
                RenderEditor();
                PresentFrame();
                EndFrame();
            }
        }
    };

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    String JsonEscape(const String &value)
    {
        String result;
        result.reserve(value.size() + 8u);
        for (const char character : value)
        {
            if (character == '\\' || character == '"') result.push_back('\\');
            if (character == '\n') result += "\\n";
            else if (character == '\r') result += "\\r";
            else result.push_back(character);
        }
        return result;
    }

    Ref<Mesh> MakeQuad(const String &name, const std::array<Vector3f, 4u> &positions, Vector3f normal,
                       std::span<const Vector3f> vertex_normals = {})
    {
        auto mesh = MakeRef<Mesh>(name);
        mesh->SetVertices(HeapVector<Vector3f, EMemoryTag::kResource>(positions.begin(), positions.end()));
        mesh->SetNormals(vertex_normals.empty() ? HeapVector<Vector3f, EMemoryTag::kResource>(4u, normal) :
                                                HeapVector<Vector3f, EMemoryTag::kResource>(vertex_normals.begin(), vertex_normals.end()));
        mesh->SetTangents(HeapVector<Vector4f, EMemoryTag::kResource>(4u, Vector4f(1.0f, 0.0f, 0.0f, 1.0f)));
        mesh->SetUVs(HeapVector<Vector2f, EMemoryTag::kResource>{{0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}});
        mesh->SetVerticesCount(4u);
        mesh->AddSubmesh(HeapVector<u32, EMemoryTag::kResource>{0u, 1u, 2u, 0u, 2u, 3u});
        Vector3f minimum = positions[0];
        Vector3f maximum = positions[0];
        for (const auto &position : positions)
        {
            minimum.x = std::min(minimum.x, position.x);
            minimum.y = std::min(minimum.y, position.y);
            minimum.z = std::min(minimum.z, position.z);
            maximum.x = std::max(maximum.x, position.x);
            maximum.y = std::max(maximum.y, position.y);
            maximum.z = std::max(maximum.z, position.z);
        }
        const Vector3f epsilon(0.01f, 0.01f, 0.01f);
        Vector<AABB> bounds(2u, AABB(minimum - epsilon, maximum + epsilon));
        mesh->SetBounds(std::move(bounds));
        mesh->Apply();
        return mesh;
    }

    Ref<Material> MakeMaterial(const String &name, Vector4f albedo, Vector4f emission)
    {
        auto material = Material::CreateStandard(name);
        material->SetVector("_AlbedoValue", albedo);
        material->SetVector("_EmissionValue", emission);
        material->SetFloat("_RoughnessValue", 0.82f);
        material->SetFloat("_MetallicValue", 0.0f);
        material->SetCullMode(ECullMode::kNone);
        return material;
    }

    Ref<Mesh> MakeBoxFace(const String &name, Vector3f p0, Vector3f p1, Vector3f p2, Vector3f p3,
                          Vector3f normal)
    {
        return MakeQuad(name, {p0, p1, p2, p3}, normal);
    }

    void AddFixedScene(Scene &scene, bool include_glass, bool include_shading_normal)
    {
        auto *renderer = RenderPipeline::Instance()->GetRenderer();
        Require(renderer != nullptr, "production render pipeline is unavailable");
        renderer->_is_use_raytracing = true;
        for (auto *feature : renderer->GetFeatures())
        {
            if (feature == nullptr) continue;
            if (feature->Name() == "RayTraceGI") feature->SetActive(true);
            else if (feature->Name() == "SSAO" || feature->Name() == "TemporalAA" ||
                     feature->Name() == "VolumetricFog" || feature->Name() == "DDGI" ||
                     feature->Name() == "SurfelGI" || feature->Name() == "SpriteRenderFeature" ||
                     feature->Name() == "SuperResolutionFeature") feature->SetActive(false);
        }
        auto *ray_trace = dynamic_cast<RayTraceGI *>(renderer->FindFeature("RayTraceGI"));
        Require(ray_trace != nullptr, "RayTraceGI feature is unavailable");
        ray_trace->_use_hardware_ray_tracing = false;
        ray_trace->_accumulation_mode = EPathTracerAccumulationMode::kDisabled;
        ray_trace->_enable_mnee = false;
        ray_trace->_use_power_weighted_light_sampling = false;
        ray_trace->_enable_ris = false;
        ray_trace->_enable_resampling = false;
        ray_trace->_enable_environment_nee = true;

        const auto environment = scene.AddObject("M5 production path environment");
        scene.GetRegister().AddComponent<ECS::EnvironmentComponent>(environment);

        const auto red = MakeMaterial("M5 red diffuse", Vector4f(0.72f, 0.045f, 0.025f, 1.0f), Vector4f(0.0f));
        const auto white = MakeMaterial("M5 white diffuse", Vector4f(0.76f, 0.78f, 0.82f, 1.0f), Vector4f(0.0f));
        const auto emitter = MakeMaterial("M5 emissive area panel", Vector4f(0.1f, 0.1f, 0.1f, 1.0f),
                                          Vector4f(3.5f, 2.4f, 1.2f, 1.0f));

        scene.AddObject(MakeBoxFace("M5 back wall", {-2.0f, -1.5f, 2.2f}, {-2.0f, 1.5f, 2.2f},
                                    {2.0f, 1.5f, 2.2f}, {2.0f, -1.5f, 2.2f}, {0.0f, 0.0f, -1.0f}), white);
        scene.AddObject(MakeBoxFace("M5 red left wall", {-2.0f, -1.5f, -0.6f}, {-2.0f, 1.5f, -0.6f},
                                    {-2.0f, 1.5f, 2.2f}, {-2.0f, -1.5f, 2.2f}, {1.0f, 0.0f, 0.0f}), red);
        scene.AddObject(MakeBoxFace("M5 white floor", {-2.0f, -1.5f, -0.6f}, {-2.0f, -1.5f, 2.2f},
                                    {2.0f, -1.5f, 2.2f}, {2.0f, -1.5f, -0.6f}, {0.0f, 1.0f, 0.0f}), white);
        scene.AddObject(MakeBoxFace("M5 emissive finite panel", {-0.55f, 1.25f, 0.2f}, {0.55f, 1.25f, 0.2f},
                                    {0.55f, 1.25f, 0.9f}, {-0.55f, 1.25f, 0.9f}, {0.0f, -1.0f, 0.0f}), emitter);

        const auto light_entity = scene.AddObject("M5 production point light");
        auto &point = scene.GetRegister().AddComponent<ECS::LightComponent>(light_entity);
        point._type = ECS::ELightType::kPoint;
        point._light = {};
        point._light._light_color = Color(1.0f, 0.9f, 0.8f, 1.0f);
        point._light._intensity = 26.0f;
        point._light._intensity_unit = ECS::ELightIntensityUnit::kCandela;
        point._light._range = 8.0f;
        point._light._source_radius = 0.0f;
        point._shadow = {};
        scene.GetRegister().GetComponent<ECS::TransformComponent>(light_entity)->SetLocalPosition({0.0f, 0.75f, 0.6f});
        if (include_glass)
        {
            const auto glass = MakeMaterial("M5 smooth glass slab", Vector4f(1.0f), Vector4f(0.0f));
            glass->SetFloat("_RoughnessValue", 0.0f);
            glass->SetFloat("_Transmission", 1.0f);
            glass->SetFloat("_IOR", 1.5f);
            scene.AddObject(MakeBoxFace("M5 glass entry", {-0.55f, -0.9f, 0.05f}, {-0.55f, 0.35f, 0.05f},
                                       {0.55f, 0.35f, 0.05f}, {0.55f, -0.9f, 0.05f}, {0.0f, 0.0f, -1.0f}), glass);
            scene.AddObject(MakeBoxFace("M5 glass exit", {-0.55f, -0.9f, 0.2f}, {0.55f, -0.9f, 0.2f},
                                       {0.55f, 0.35f, 0.2f}, {-0.55f, 0.35f, 0.2f}, {0.0f, 0.0f, 1.0f}), glass);
            const auto area_entity = scene.AddObject("M5 analytic rectangle behind glass");
            auto &area = scene.GetRegister().AddComponent<ECS::LightComponent>(area_entity);
            area._type = ECS::ELightType::kArea;
            area._light._light_color = Color(1.0f, 0.85f, 0.65f, 1.0f);
            area._light._intensity = 8.0f;
            area._light._intensity_unit = ECS::ELightIntensityUnit::kWattPerSquareMeter;
            area._light._area_width = 0.8f;
            area._light._area_height = 0.6f;
            area._light._is_two_side = true;
            area._light._range = 8.0f;
            scene.GetRegister().GetComponent<ECS::TransformComponent>(area_entity)->SetLocalPosition({0.0f, 0.2f, 1.2f});
            const std::array<Vector3f, 4u> corner_normals = {
                Vector3f(0.0f, 0.0f, -1.0f), Math::Normalize(Vector3f(0.98f, 0.0f, -0.2f)),
                Math::Normalize(Vector3f(0.98f, 0.0f, -0.2f)), Vector3f(0.0f, 0.0f, -1.0f)};
            const auto normal_material = MakeMaterial("M5 shading-normal material", Vector4f(0.7f, 0.75f, 0.8f, 1.0f), Vector4f(0.0f));
            normal_material->SetFloat("_RoughnessValue", 0.28f);
            scene.AddObject(MakeQuad("M5 grazing shading-normal card",
                {{{0.9f, -0.7f, 0.7f}, {0.9f, 0.3f, 0.7f}, {1.6f, 0.3f, 0.7f}, {1.6f, -0.7f, 0.7f}}},
                {0.0f, 0.0f, -1.0f}, corner_normals), normal_material);
        }
        if (include_shading_normal)
        {
            const std::array<Vector3f, 4u> corner_normals = {
                Vector3f(0.0f, 0.0f, -1.0f), Math::Normalize(Vector3f(0.98f, 0.0f, -0.2f)),
                Math::Normalize(Vector3f(0.98f, 0.0f, 0.2f)), Math::Normalize(Vector3f(0.3f, 0.0f, -0.9539392f))};
            const auto normal_material = MakeMaterial("M6C authored shading-normal material",
                                                       Vector4f(0.7f, 0.75f, 0.8f, 1.0f), Vector4f(0.0f));
            normal_material->SetFloat("_RoughnessValue", 0.28f);
            scene.AddObject(MakeQuad("M6C tilted and back-facing shading-normal card",
                {{{0.9f, -0.7f, 0.7f}, {0.9f, 0.3f, 0.7f}, {1.6f, 0.3f, 0.7f}, {1.6f, -0.7f, 0.7f}}},
                {0.0f, 0.0f, -1.0f}, corner_normals), normal_material);
        }
    }

    class ProductionCapturePass final : public RenderPass
    {
    public:
        explicit ProductionCapturePass(AcceptanceState &state) : RenderPass("LightTransportProductionCapture"), _state(state)
        {
            _event = ERenderPassEvent::kAfterRender;
        }

        void OnRecordRenderGraph(RDG::RenderGraph &graph, RenderPassContext &data) override
        {
            if (data._view._view_id != _state._view_id || !_state._armed || _state._capture_failed ||
                _state._captured_samples >= _state._sample_count)
                return;
            RDG::RGHandle raw_handle{};
            if (!graph.GetUniqueTextureHandle("RayTraceGI_PathTraceRaw", raw_handle))
            {
                _state._capture_failed = true;
                _state._error = "RayTraceGI_PathTraceRaw was not present in the production graph";
                return;
            }
            RDG::RGHandle albedo_handle{};
            RDG::RGHandle normal_handle{};
            if (_state._capture_guides &&
                (!graph.GetUniqueTextureHandle("PathTrace FirstHit Albedo", albedo_handle) ||
                 !graph.GetUniqueTextureHandle("PathTrace FirstHit Normal", normal_handle)))
            {
                _state._capture_failed = true;
                _state._error = "production first-hit guide textures were not present in the graph";
                return;
            }
            const bool wants_guide_capture = _state._capture_guides &&
                                             _state._captured_samples + 1u == _state._sample_count;
            const ImageCaptureSessionId raw_session = _state._raw_session;
            graph.AddPass("M5 production image capture", RDG::PassDesc(RDG::EPassType::kCopy),
                [raw_handle, albedo_handle, normal_handle, wants_guide_capture](RDG::RenderGraphBuilder &builder)
                {
                    builder.Read(raw_handle, EResourceUsage::kCopySrc);
                    if (wants_guide_capture)
                    {
                        builder.Read(albedo_handle, EResourceUsage::kCopySrc);
                        builder.Read(normal_handle, EResourceUsage::kCopySrc);
                    }
                },
                [this, raw_handle, albedo_handle, normal_handle, wants_guide_capture, raw_session](
                    RDG::RenderGraph &render_graph, CommandBuffer *command, const RenderPassContext &)
                {
                    const u64 dispatch_count = _state._ray_trace->GetViewDispatchCount(_state._view_id);
                    if (dispatch_count <= _state._dispatch_base)
                        return;
                    const u64 dispatch_delta = dispatch_count - _state._dispatch_base;
                    if (dispatch_delta != _state._captured_samples + 1u)
                    {
                        _state._capture_failed = true;
                        _state._error = "production RayTraceGI dispatch sequence has a gap";
                        return;
                    }
                    const u32 sample_index = _state._captured_samples;
                    const u32 sample_seed = _state._ray_trace->GetViewSampleIndex(_state._view_id);
                    if (sample_seed != sample_index)
                    {
                        _state._capture_failed = true;
                        _state._error = "production RayTraceGI sample seed does not match the fixed sample range";
                        return;
                    }
                    const bool capture_guides = wants_guide_capture && dispatch_delta == _state._sample_count;
                    const u64 engine_frame = GraphicsContext::Get().GetFrameCount();
                    bool expected_backend_seen = false;
                    for (const auto &snapshot : render_graph.GetDebugSnapshots())
                    {
                        if (snapshot._view_id != _state._view_id || snapshot._frame_index + 1u < engine_frame ||
                            snapshot._execution_status != "Executed") continue;
                        for (const auto &pass : snapshot._passes)
                            expected_backend_seen |= pass._name == (_state._hardware_ray_tracing ? "RayTrace GI DXR" : "RayTrace GI");
                    }
                    if (!expected_backend_seen)
                    {
                        _state._capture_failed = true;
                        _state._error = "production graph did not execute the requested ray-tracing backend";
                        return;
                    }
                    if (sample_index > 0u && engine_frame != _state._previous_capture_frame + 1u)
                    {
                        _state._capture_failed = true;
                        _state._error = "captured production path frames are not contiguous";
                        return;
                    }
                    Texture *raw_texture = render_graph.Resolve<Texture>(raw_handle);
                    if (raw_texture == nullptr || !raw_texture->IsReady())
                    {
                        _state._capture_failed = true;
                        _state._error = "raw production path texture is unavailable";
                        return;
                    }
                    ImageCaptureTextureDesc source;
                    source._debug_name = "RayTraceGI_PathTraceRaw";
                    if (!ImageCaptureService::TryCapture(raw_session, *command, raw_texture, source))
                    {
                        _state._capture_failed = true;
                        _state._error = "could not capture raw production path output";
                        return;
                    }
                    Texture *albedo_texture = nullptr;
                    Texture *normal_texture = nullptr;
                    if (capture_guides)
                    {
                        const ImageCaptureSessionId albedo_session = _state._guide_albedo_session;
                        const ImageCaptureSessionId normal_session = _state._guide_normal_session;
                        albedo_texture = render_graph.Resolve<Texture>(albedo_handle);
                        normal_texture = render_graph.Resolve<Texture>(normal_handle);
                        source._debug_name = "PathTrace FirstHit Albedo";
                        if (albedo_texture == nullptr || !albedo_texture->IsReady() ||
                            !ImageCaptureService::TryCapture(albedo_session, *command, albedo_texture, source))
                        {
                            _state._capture_failed = true;
                            _state._error = "could not capture production albedo guide";
                            return;
                        }
                        source._debug_name = "PathTrace FirstHit Normal";
                        if (normal_texture == nullptr || !normal_texture->IsReady() ||
                            !ImageCaptureService::TryCapture(normal_session, *command, normal_texture, source))
                        {
                            _state._capture_failed = true;
                            _state._error = "could not capture production normal guide";
                            return;
                        }
                    }
                    _state._samples_report << "{\"sample_index\":" << sample_index
                        << ",\"sample_seed\":" << sample_seed
                        << ",\"engine_frame\":" << engine_frame
                        << ",\"view_dispatch_count\":" << _state._ray_trace->GetViewDispatchCount(_state._view_id)
                        << "}\n";
                    ++_state._captured_samples;
                    _state._previous_capture_frame = engine_frame;
                });
        }

    private:
        AcceptanceState &_state;
    };

    class ProductionCaptureFeature final : public RenderFeature
    {
    public:
        explicit ProductionCaptureFeature(AcceptanceState &state)
            : RenderFeature("LightTransportProductionCaptureFeature"), _pass(state) {}
        bool SupportsView(const ResolvedRenderViewConfig &) const override { return true; }
        void AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &) override
        {
            renderer.EnqueuePass(&_pass);
        }
    private:
        ProductionCapturePass _pass;
    };

    ImageCaptureSessionId BeginCapture(const std::filesystem::path &directory, const String &prefix, u32 count)
    {
        std::filesystem::create_directories(directory);
        ImageCaptureSequenceDesc sequence;
        sequence._frame_count = count;
        sequence._frame_interval = 1u;
        sequence._output_format = EImageCaptureOutputFormat::kDdsNative;
        sequence._output_directory = directory.wstring();
        sequence._file_prefix = prefix;
        sequence._tone_map_hdr = false;
        const auto session = ImageCaptureService::BeginSequence(sequence);
        Require(session != 0u, "could not create a native DDS capture session");
        return session;
    }

    EImageCaptureState WaitCapture(ImageCaptureSessionId session, const char *description)
    {
        for (u32 attempt = 0u; attempt < 300u; ++attempt)
        {
            ImageCaptureService::Tick();
            const auto status = ImageCaptureService::GetStatus(session);
            if (status._state == EImageCaptureState::kCompleted) return status._state;
            if (status._state == EImageCaptureState::kFailed || status._state == EImageCaptureState::kCancelled)
                throw std::runtime_error(std::string(description) + ": " + status._error);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        throw std::runtime_error(std::string(description) + " capture timed out");
    }

    u32 ParseU32(const wchar_t *value, const char *name)
    {
        wchar_t *end = nullptr;
        const unsigned long parsed = std::wcstoul(value, &end, 10);
        Require(end != value && *end == L'\0' && parsed <= UINT32_MAX, name);
        return static_cast<u32>(parsed);
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc < 6 || argc > 9)
    {
        std::wcerr << L"Usage: LightTransportProductionGpuAcceptance <project-file> <runtime-engine-res-root> "
                      L"<output-dir> <spp> <variant-0-to-7> [--glass] [--shading-normal] [--dxr]\n";
        return 2;
    }
    const std::filesystem::path project_path(argv[1]);
    const std::filesystem::path engine_res_root(argv[2]);
    const std::filesystem::path output_root(argv[3]);
    const u32 sample_count = ParseU32(argv[4], "SPP must be a uint32");
    const u32 variant = ParseU32(argv[5], "Variant must be a uint32");
    bool include_glass = false;
    bool include_shading_normal = false;
    bool use_dxr = false;
    for (int index = 6; index < argc; ++index)
    {
        const WString option(argv[index]);
        if (option == L"--glass") include_glass = true;
        else if (option == L"--shading-normal") include_shading_normal = true;
        else if (option == L"--dxr") use_dxr = true;
        else Require(false, "unknown optional argument");
    }
    Require(std::filesystem::is_regular_file(project_path), "project file does not exist");
    Require(std::filesystem::is_directory(engine_res_root), "runtime Engine/Res root does not exist");
    Require(sample_count > 0u && sample_count <= 128u, "SPP must be between 1 and 128");
    Require(variant <= 7u, "variant must be in [0,7]");
    Require(!std::filesystem::exists(output_root) || std::filesystem::is_empty(output_root),
            "output directory must be new or empty");
    std::filesystem::create_directories(output_root);
    std::filesystem::current_path(output_root);
    LogMgr::Init();
    InstallCrashHandler();
    const auto config_path = output_root / "EngineConfig.json";
    std::ofstream(config_path) << R"({"None":0,"Default":1,"ShadowCaster":2,"All":4294967295,
        "isMultiThreadRender":false,"enable_graphics_job":false,"_enable_vsync":false,
        "_enable_async_pso_compilation":false,"_enable_d3d12_debug_layer":false,
        "_enable_rdc":false,"_enable_pix":false})";
    Application::SetEngineConfigPath(config_path.wstring());
    AcceptanceApplication app;
    bool app_initialized = false;
    Scope<RenderPipeline> pipeline;
    Ref<Scene> scene;
    Scope<ProductionCaptureFeature> capture_feature;
    Scope<Camera> camera;
    AcceptanceState state;
    try
    {
        ApplicationInitContext init;
        init._project_file_path = project_path.wstring();
        init._runtime_project_root = project_path.parent_path().wstring();
        init._runtime_engine_root = engine_res_root.wstring();
        init._enable_audio = false;
        init._batch = true;
        init._graphics_mode = EApplicationGraphicsMode::kHiddenCompat;
        init._render_width = 128u;
        init._render_height = 72u;
        ApplicationDesc application_desc;
        application_desc._window_width = application_desc._gameview_width = 128u;
        application_desc._window_height = application_desc._gameview_height = 72u;
        Require(app.Initialize(application_desc, init) == 0, "hidden D3D12 compatibility application failed to initialize");
        app_initialized = true;
        app.SetMultiThreadRendering(false);
        ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);

        camera = MakeScope<Camera>(16.0f / 9.0f, 0.1f, 100.0f);
        camera->SetLens(54.0f, 16.0f / 9.0f, 0.1f, 100.0f);
        camera->Position({0.0f, 0.0f, -4.0f});
        camera->OutputSize(128u, 72u);
        camera->_anti_aliasing = EAntiAliasing::kNone;
        camera->_postprocess_enabled = false;
        camera->_is_scene_camera = false;
        camera->LookTo({0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f});
        camera->MarkDirty();
        camera->RecalculateMatrix();
        Camera::sScene = Camera::sMain = Camera::sCurrent = camera.get();
        pipeline = MakeScope<RenderPipeline>();
        RenderPipeline::Register(pipeline.get());
        scene = MakeRef<Scene>("LightTransportProductionGpuAcceptance");
        AddFixedScene(*scene, include_glass, include_shading_normal);
        SceneMgr::Get().OpenTemporaryScene(scene);
        Camera::sCurrent = camera.get();

        auto *renderer = pipeline->GetRenderer();
        auto *ray_trace = dynamic_cast<RayTraceGI *>(renderer->FindFeature("RayTraceGI"));
        Require(ray_trace != nullptr, "RayTraceGI is not registered in this pipeline");
        Require(!use_dxr || GraphicsContext::Get().IsHardwareRayTracingSupported(), "production DXR requires supported hardware");
        ray_trace->_use_hardware_ray_tracing = use_dxr;
        ray_trace->_enable_mnee = (variant & 1u) != 0u;
        ray_trace->_use_power_weighted_light_sampling = (variant & 2u) != 0u;
        ray_trace->_enable_ris = false;
        ray_trace->_enable_resampling = false;
        ray_trace->_enable_environment_nee = true;
        const bool capture_guides = (variant & 4u) != 0u;
        ray_trace->_accumulation_mode = capture_guides
            ? EPathTracerAccumulationMode::kReference : EPathTracerAccumulationMode::kDisabled;
        ray_trace->_denoiser = capture_guides ? EPathTracingDenoiser::kOidnGpu : EPathTracingDenoiser::kNone;
        ray_trace->_denoiser_use_guides = capture_guides;
        ray_trace->_denoiser_quality = EPathTracingDenoiserQuality::kBalanced;
        const u64 view_id = MakeRenderViewId(scene->ID(), camera->RuntimeId(), ERenderPurpose::kCamera);

        state._app = &app;
        state._ray_trace = ray_trace;
        state._view_id = view_id;
        state._sample_count = sample_count;
        state._variant = variant;
        state._capture_guides = capture_guides;
        state._hardware_ray_tracing = use_dxr;
        state._output_directory = output_root;
        state._samples_report.open(output_root / "sample-range.jsonl", std::ios::out | std::ios::trunc);
        Require(state._samples_report.good(), "sample index report could not be opened");
        state._raw_session = BeginCapture(output_root / "raw", "path_raw", sample_count);
        if (capture_guides)
        {
            state._guide_albedo_session = BeginCapture(output_root / "guides_albedo", "guide_albedo", 1u);
            state._guide_normal_session = BeginCapture(output_root / "guides_normal", "guide_normal", 1u);
        }
        capture_feature = MakeScope<ProductionCaptureFeature>(state);
        Require(renderer->AddFeature(capture_feature.get()), "could not attach production graph capture feature");

        u32 warmup_dispatches = 0u;
        app._before_update = [&]
        {
            if (state._capture_failed)
            {
                state._app->Stop();
                return;
            }
            if (!state._armed && ray_trace->GetViewDispatchCount(view_id) >= 3u)
            {
                state._dispatch_base = ray_trace->GetViewDispatchCount(view_id);
                camera->MarkTemporalHistoryReset();
                camera->MarkDirty();
                state._armed = true;
            }
            if (++warmup_dispatches > 240u && !state._armed)
            {
                state._capture_failed = true;
                state._error = "production path did not dispatch during warmup";
                state._app->Stop();
            }
        };
        app._prepare_render = []
        {
            TimeMgr::TickTimeSinceLoad = 0.0f;
            TimeMgr::s_delta_time = TimeMgr::s_smooth_delta_time = 1.0f / 60.0f;
        };
        app._after_render = [&]
        {
            if (state._captured_samples >= state._sample_count || state._capture_failed)
                app.Stop();
        };

        app.Run();
        g_pGfxContext->WaitForGpu();
        state._samples_report.close();
        Require(state._armed && !state._capture_failed && state._captured_samples == sample_count,
                state._error.empty() ? "production path sample capture count is incomplete" : state._error.c_str());
        WaitCapture(state._raw_session, "raw HDR");
        if (capture_guides)
        {
            WaitCapture(state._guide_albedo_session, "albedo guide");
            WaitCapture(state._guide_normal_session, "normal guide");
        }

        std::ofstream report(output_root / "production-run.json", std::ios::out | std::ios::trunc);
        Require(report.good(), "production run report could not be opened");
        report << "{\n  \"backend\": \"" << (use_dxr ? "production_dxr" : "production_compute")
               << "\",\n  \"hardware_ray_tracing\": " << (use_dxr ? "true" : "false") << ",\n"
               << "  \"variant\": " << variant << ",\n  \"mnee\": " << ((variant & 1u) ? "true" : "false")
               << ",\n  \"power_light_sampling\": " << ((variant & 2u) ? "true" : "false")
               << ",\n  \"guides\": " << (capture_guides ? "true" : "false")
               << ",\n  \"sample_count\": " << sample_count << ",\n  \"sample_seed_begin\": 0,\n"
               << "  \"sample_seed_end\": " << (sample_count - 1u)
               << ",\n  \"dispatch_count_delta\": " << state._captured_samples
               << ",\n  \"glass_slab_and_analytic_rectangle\": " << (include_glass ? "true" : "false")
               << ",\n  \"scene\": \"generated diffuse color-bleed room with finite emissive panel and point light"
               << (include_glass ? ", smooth glass slab, analytic rectangle and grazing shading-normal card" : "")
               << (include_shading_normal ? ", authored tilted/back-facing shading-normal card" : "")
               << "\",\n  \"shading_normal_fixture\": "
               << (include_shading_normal ? "true" : "false") << ",\n"
               << "  \"runtime_engine_root\": \"" << JsonEscape(engine_res_root.string()) << "\",\n"
               << "  \"raw_session_id\": " << state._raw_session
               << ",\n  \"guide_albedo_session_id\": " << state._guide_albedo_session
               << ",\n  \"guide_normal_session_id\": " << state._guide_normal_session << "\n}\n";
        report.close();
        app._before_update = {};
        app._prepare_render = {};
        app._after_render = {};
        if (auto *renderer = pipeline->GetRenderer(); renderer != nullptr && capture_feature != nullptr)
            renderer->RemoveFeature(capture_feature.get());
        capture_feature.reset();
        scene.reset();
        RenderPipeline::Register(nullptr);
        pipeline.reset();
        Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
        camera.reset();
        app.Finalize();
        LogMgr::Shutdown();
        std::cout << "LightTransportProductionGpuAcceptance PASS variant=" << variant
                  << " spp=" << sample_count << " guides=" << capture_guides << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportProductionGpuAcceptance FAIL: " << error.what() << '\n';
        std::ofstream(output_root / "error.txt") << error.what() << '\n';
        state._samples_report.close();
        app._before_update = {};
        app._prepare_render = {};
        app._after_render = {};
        if (g_pGfxContext != nullptr)
            g_pGfxContext->WaitForGpu();
        if (pipeline != nullptr)
            if (auto *renderer = pipeline->GetRenderer(); renderer != nullptr && capture_feature != nullptr)
                renderer->RemoveFeature(capture_feature.get());
        if (scene) scene.reset();
        if (RenderPipeline::Instance() != nullptr)
            RenderPipeline::Register(nullptr);
        pipeline.reset();
        capture_feature.reset();
        Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
        camera.reset();
        if (app_initialized)
            app.Finalize();
        LogMgr::Shutdown();
        return 1;
    }
}
