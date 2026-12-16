#include "Render/RenderingData.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Render/Texture.h"
#include "Render/RenderTexturePool.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/Window.h"
#include "Framework/Common/EngineConfig.h"
#include "Render/Features/TemporalAA.h"
#include <fstream>
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/Material.h"
#include "Render/RenderDefaults.h"
#include "Render/Mesh.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/Renderer.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/Components/GIComponents.h"
#include "Scene/Components/SpriteComponents.h"
#include "RHI/DX12/D3DContext.h"
#include <d3d12sdklayers.h>
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <windows.h>
#include "../Engine/Ext/renderdoc_app.h"

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::SceneManagement;

static ID3D12InfoQueue *s_debug_queue = nullptr;

static LONG WINAPI RecordValidationFailure(EXCEPTION_POINTERS *exception)
{
    const auto code = exception->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != 0x87a && code != 0x87d)
        return EXCEPTION_CONTINUE_SEARCH;
    static std::atomic<bool> s_reported{false};
    if (s_reported.exchange(true))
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
        std::cerr << "Validation exception=" << code << " queued_messages=" << count << '\n' << std::flush;
        if (g_pGfxContext != nullptr)
        {
            auto *device = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice();
            std::cerr << "Device removal reason=" << std::hex << static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice()->GetDeviceRemovedReason()
                      << std::dec << '\n' << std::flush;
            Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedData1> dred;
            if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dred))))
            {
                D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT1 breadcrumbs{};
                if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput1(&breadcrumbs)))
                    for (auto *node = breadcrumbs.pHeadAutoBreadcrumbNode; node != nullptr; node = node->pNext)
                        if (node->pLastBreadcrumbValue != nullptr && *node->pLastBreadcrumbValue < node->BreadcrumbCount)
                        {
                            std::cerr << "DRED unfinished list=" << (node->pCommandListDebugNameA != nullptr ? node->pCommandListDebugNameA : "unnamed")
                                      << " progress=" << *node->pLastBreadcrumbValue << '/' << node->BreadcrumbCount << '\n';
                            if (node->pCommandListDebugNameW != nullptr)
                                std::wcerr << L"DRED list name=" << node->pCommandListDebugNameW << L'\n';
                            for (u32 index = 0u; index < node->BreadcrumbContextsCount; ++index)
                                if (node->pBreadcrumbContexts[index].BreadcrumbIndex <= *node->pLastBreadcrumbValue + 1u)
                                    std::wcerr << L"DRED context=" << node->pBreadcrumbContexts[index].pContextString << L'\n';
                        }
            }
        }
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
                (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR ||
                 message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION))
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
    std::function<void()> _after_render;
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
            if (_after_render)
                _after_render();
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


class TaaAcceptancePass final : public RenderPass
{
public:
    TaaAcceptancePass(const WString &output, Camera &camera)
        : RenderPass("M3Isolated"), _camera(camera), _output(output)
    {
        _event = ERenderPassEvent::kBeforePostprocess;
        _observations.open(std::filesystem::path(output) / "observations.csv");
        _observations << "index,phase,engine_frame,width,height,jitter_x,jitter_y,output_id\n";
    }
    bool _done = false;
    bool _failed = false;
    void OnRecordRenderGraph(RDG::RenderGraph &, RenderPassContext &data) override
    {
        RecordIsolatedGraph(&GraphicsContext::Get(), data);
    }
    void RecordIsolatedGraph(GraphicsContext *context, RenderPassContext &data)
    {
        if (_done)
            return;
        if (_index >= 86u)
        {
            bool complete = true;
            for (auto session : _sessions)
            {
                const auto status = ImageCaptureService::GetStatus(session);
                if (status._state == EImageCaptureState::kFailed)
                {
                    std::cerr << status._error << '\n';
                    _failed = true;
                    _done = true;
                }
                complete &= status._state == EImageCaptureState::kCompleted;
            }
            _done |= complete;
            return;
        }
        // Exercise production history setup and RenderGraph scheduling against controlled GPU inputs.
        Camera &camera = _camera;
        String phase = _index == 0u ? "first" : _index < 65u ? "static" : "factor0";
        u16 width = 320u, height = 180u;
        f32 factor = _index == 65u ? 0.f : .95f;
        if (_index == 66u) { phase = "toggle"; _taa.InvalidateHistory(camera.RuntimeId()); }
        if (_index == 67u)
        {
            phase = "cut"; camera.Position({5, 0, -5}); camera.MarkDirty(); camera.RecalculateMatrix();
        }
        if (_index == 68u) { phase = "gap"; ++_index; return; }
        if (_index == 69u) phase = "gap_restart";
        if (_index == 70u || _index == 72u || _index == 74u)
        {
            phase = "resize"; width = 257u; height = 137u;
        }
        if (_index == 71u || _index == 73u || _index == 75u) phase = "resize_back";
        if (_index == 76u)
        {
            phase = "fov"; camera.SetLens(70.f, 16.f / 9.f, .1f, 100.f);
            camera.MarkDirty(); camera.RecalculateMatrix();
        }
        if (_index == 77u)
        {
            phase = "rotation"; camera.LookTo({1, 0, 0}, {0, 1, 0});
        }
        if (_index >= 78u) { phase = "factor0_series"; factor = 0.f; }
        const Vector4f jitter = camera.GetJitter();
        TextureDesc source_desc(width, height, ERenderTargetFormat::kDefaultHDR);
        auto source = Texture2D::Create(source_desc);
        Vector<u32> pixels(width * height);
        for (u32 y = 0; y < height; ++y)
            for (u32 x = 0; x < width; ++x)
            {
                // Analytic coverage of fixed diagonal geometry, displaced by actual Camera UV jitter.
                const f32 edge = (float(x) + .5f - jitter.z * width) -
                    .61f * (float(y) + .5f - jitter.w * height) - float(width) * .27f;
                f32 value = std::clamp(edge + .5f, 0.f, 1.f) * .7f + .1f;
                if (_index >= 65u) value = 1.f - value;
                const u8 channel = static_cast<u8>(value * 255.f);
                // The fixture is bounded to [0.1, 0.9]; encode its positive normal values directly in the production R11G11B10 format.
                const u32 bits = std::bit_cast<u32>(channel / 255.f);
                const u32 exponent = ((bits >> 23u) & 255u) - 112u;
                const auto pack = [bits, exponent](u32 mantissa_bits)
                {
                    const u32 rounded = (bits & 0x7fffffu) + (1u << (22u - mantissa_bits));
                    return (exponent << mantissa_bits) + (rounded >> (23u - mantissa_bits));
                };
                pixels[y * width + x] = pack(6u) | (pack(6u) << 11u) | (pack(5u) << 22u);
            }
        source->SetPixelData(reinterpret_cast<u8 *>(pixels.data()), 0u, 0u);
        source->ApplySync();
        // ApplySync submits the upload; this oracle consumes the new texture in the same frame, so wait for its ready fence.
        context->WaitForGpu();
        _sources.push_back(source);
        const auto color = RenderTexture::GetTempRT(width, height, "M3Color", ERenderTargetFormat::kDefaultHDR);
        const auto depth = RenderTexture::GetTempRT(width, height, "M3Depth", ERenderTargetFormat::kRFloat);
        const auto motion = RenderTexture::GetTempRT(width, height, "M3Motion", ERenderTargetFormat::kDefaultHDR);
        auto cmd = CommandBufferPool::Get("M3Inputs");
        cmd->SetRenderTarget(depth); cmd->ClearRenderTarget(Color(.5f, .5f, .5f, 1.f));
        cmd->SetRenderTarget(motion); cmd->ClearRenderTarget(Color(0.f, 0.f, 0.f, 0.f));
        context->ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
        if (_warmup++ < 8u)
        {
            RenderTexture::ReleaseTempRT(color);
            RenderTexture::ReleaseTempRT(depth);
            RenderTexture::ReleaseTempRT(motion);
            return;
        }
        RenderPassContext isolated = data;
        isolated._view._width = width; isolated._view._height = height;
        isolated._view._camera_opaque_tex_handle = color;
        isolated._view._camera_depth_tex_handle = depth;
        isolated._view._motion_vector_tex_handle = motion;
        isolated._view._postprocess_input = nullptr;
        _taa.Setup(camera, context->GetFrameCount(), width, height, {jitter.z, jitter.w},
                   {1.f, 1.f, factor, 0.f}, {2.f, 2.f, 0.f, 0.f});
        {
            RDG::RenderGraph graph;
            graph._is_debug = true;
            // Renderer normally allocates graph resources before TAA inputs; handle zero is reserved as invalid.
            graph.CreateResource(TextureDesc(1u, 1u, ERenderTargetFormat::kDefaultHDR), "M4ReservedHandle");
            isolated._view._camera = &camera;
            isolated._rg_handles._color_tex = graph.Import(source.get());
            isolated._rg_handles._depth_tex = graph.Import(g_pRenderTexturePool->Get(depth));
            isolated._rg_handles._motion_vector_tex = graph.Import(g_pRenderTexturePool->Get(motion));
            const auto current_color = isolated._rg_handles._color_tex;
            _taa.OnRecordRenderGraph(graph, isolated);
            // The core/history oracle compares jittered accumulation. Presentation has a separate Editor oracle.
            const auto output = isolated._rg_handles._taa_history_color;
            if (!output.IsValid() || isolated._rg_handles._color_tex != current_color)
            {
                std::cerr << "RG TAA registration/output failed: color=" << current_color._id
                          << " depth=" << isolated._rg_handles._depth_tex._id
                          << " motion=" << isolated._rg_handles._motion_vector_tex._id << " output=" << output._id
                          << " changed_color=" << (isolated._rg_handles._color_tex != current_color) << '\n';
                _failed = _done = true;
                return;
            }
            graph.AddPass("M4Capture", RDG::PassDesc(), [current_color, output](RDG::RenderGraphBuilder &builder)
            {
                builder.Read(current_color);
                builder.Read(output);
            }, [this, current_color, output, phase](RDG::RenderGraph &pass_graph, CommandBuffer *capture_cmd,
                                                   const RenderPassContext &)
            {
                Capture(*capture_cmd, pass_graph.Resolve<Texture>(current_color), phase + "_current");
                Capture(*capture_cmd, pass_graph.Resolve<Texture>(output), phase + "_resolved");
            });
            if (!graph.Compile())
            {
                std::cerr << "RG compile failed\n";
                _failed = _done = true;
                return;
            }
            graph.Execute(*context, isolated);
            isolated._view._postprocess_input = graph.Resolve<RenderTexture>(output);
            for (const auto &pass : graph._debug_passes)
            {
                if (pass._name != "TemporalAA")
                    continue;
                if (pass._input_access_records.size() != 5u || pass._output_access_records.size() != 2u ||
                    pass._input_access_records[0]._handle != current_color ||
                    pass._input_access_records[1]._handle != isolated._rg_handles._depth_tex ||
                    pass._input_access_records[2]._handle != isolated._rg_handles._motion_vector_tex ||
                    pass._output_access_records[0]._access._usage != EResourceUsage::kWriteUAV)
                    _failed = true;
                auto *previous = graph.Resolve<Texture>(pass._input_access_records[3]._handle);
                if (previous == isolated._view._postprocess_input || !previous)
                    _failed = true;
                std::cout << "M4_BINDINGS " << _index << " color=" << current_color._id << ':'
                          << current_color._version << " history=" << previous->ID() << " output="
                          << isolated._view._postprocess_input->ID() << '\n';
            }
            graph.EndFrame();
        }
        if (isolated._view._postprocess_input == nullptr)
        {
            std::cerr << "TAA did not execute\n";
            _failed = _done = true;
            return;
        }
        _observations << _index << ',' << phase << ',' << context->GetFrameCount() << ',' << width << ',' << height
            << ',' << jitter.z << ',' << jitter.w << ',' << isolated._view._postprocess_input->ID() << '\n';
        _observations.flush();
        std::cout << "M3 " << _index << ' ' << phase << '\n' << std::flush;
        RenderTexture::ReleaseTempRT(color); RenderTexture::ReleaseTempRT(depth); RenderTexture::ReleaseTempRT(motion);
        ++_index;
    }
private:
    void Capture(CommandBuffer &cmd, Texture *texture, const String &suffix)
    {
        ImageCaptureSequenceDesc sequence;
        sequence._output_directory = _output;
        sequence._file_prefix = std::to_string(_index) + "_" + suffix;
        ImageCaptureTextureDesc source;
        source._debug_name = sequence._file_prefix;
        _sessions.push_back(ImageCaptureService::CaptureOnce(cmd, texture, source, sequence));
    }
    Camera &_camera;
    WString _output;
    u32 _index = 0u;
    u32 _warmup = 0u;
    TAAExecutePass _taa;
    Vector<Ref<Texture2D>> _sources;
    Vector<ImageCaptureSessionId> _sessions;
    std::ofstream _observations;
};

class TaaAcceptanceFeature final : public RenderFeature
{
public:
    TaaAcceptanceFeature(const WString &output, Camera &camera)
        : RenderFeature("M3Acceptance"), _pass(output, camera) {}
    TaaAcceptancePass _pass;
    bool SupportsView(const ResolvedRenderViewConfig &) const override { return true; }
    void AddRenderPasses(Renderer &renderer, const RenderPassContext &, const ResolvedRenderViewConfig &) override { renderer.EnqueuePass(&_pass); }
};

#include "TaaSceneAcceptance.h"
#include "TaaTransparentAcceptance.h"
#include "TaaCloudAcceptance.h"
#include "TaaRtgiAcceptance.h"
#include "TaaM8Acceptance.h"
#include "PathLightLookupSmoke.h"
#include "RenderCaptureAcceptance.h"
#include "StaticProbeBakeAcceptance.h"

class FeaturePolicyExtension final : public RenderFeature
{
public:
    explicit FeaturePolicyExtension(const String &name) : RenderFeature(name) {}
    bool SupportsView(const ResolvedRenderViewConfig &) const override { return true; }
    void AddRenderPasses(Renderer &, const RenderPassContext &data, const ResolvedRenderViewConfig &) override
    {
        _scene_cbuf = data._view._p_per_scene_cbuf;
        _base_scene_cbuf = data._scene_data._base_scene_cbuf;
        _camera_cbuf = data._view._p_per_camera_cbuf;
        _scene = data._scene_data._scene;
        _primitive_buffer = data._scene_data._scene_primitive_buffer;
        _material_buffer = data._scene_data._material_buffer;
        _view_id = data._view._view_id;
        _size = {data._view._width, data._view._height};
        _resolution_changed = data._view._is_res_changed;
        _visible_count = 0u;
        if (data._view._cull_results != nullptr)
            for (const auto &[queue, objects] : *data._view._cull_results)
                _visible_count += static_cast<u32>(objects.size());
        if (data._view._is_cubemap)
        {
            _cubemap_view_ids.push_back(data._view._view_id);
            if (std::find(_cubemap_camera_cbufs.begin(), _cubemap_camera_cbufs.end(), _camera_cbuf) == _cubemap_camera_cbufs.end())
                _cubemap_camera_cbufs.push_back(_camera_cbuf);
            _cubemap_flags_match &= ConstantBuffer::As<CBufferPerCameraData>(_camera_cbuf)->_RenderFeatureFlags == data._view._request._feature_flags;
        }
    }
    ConstantBuffer *_scene_cbuf = nullptr;
    ConstantBuffer *_base_scene_cbuf = nullptr;
    ConstantBuffer *_camera_cbuf = nullptr;
    const Scene *_scene = nullptr;
    GPUBuffer *_primitive_buffer = nullptr;
    GPUBuffer *_material_buffer = nullptr;
    u64 _view_id = 0u;
    Vector2D<u32> _size{};
    u32 _visible_count = 0u;
    bool _resolution_changed = false;
    Vector<u64> _cubemap_view_ids;
    Vector<ConstantBuffer *> _cubemap_camera_cbufs;
    bool _cubemap_flags_match = true;
};

static bool VerifyRenderFeaturePolicy(AcceptanceApplication &app, Renderer &renderer, Scene &scene, Camera &camera)
{
    const bool skip_cloud_diagnostic = std::getenv("AILU_M3_SKIP_CLOUD_DISPATCH") != nullptr;
    const bool raster_only_diagnostic = std::getenv("AILU_M3_RASTER_ONLY") != nullptr;
    const bool skip_second_ray_diagnostic = std::getenv("AILU_M3_SKIP_SECOND_RAY_VIEW") != nullptr;
    const Vector<String> expected_ids = {"TemporalAA", "SSAO", "RayTraceGI", "RTXDI", "VolumetricFog", "DDGI",
                                         "SurfelGI", "SpriteRenderFeature", "SuperResolutionFeature"};
    const auto builtins = renderer.GetFeatures();
    const bool builtin_order = builtins.size() == expected_ids.size() &&
        std::equal(builtins.begin(), builtins.end(), expected_ids.begin(),
                   [&](const RenderFeature *feature, const String &id) { return renderer.FindFeature(id) == feature; });
    FeaturePolicyExtension extension("FeaturePolicyExtension");
    FeaturePolicyExtension duplicate(extension.Name());
    const bool first_attach = renderer.AddFeature(&extension);
    const bool duplicate_rejected = !renderer.AddFeature(&extension) && !renderer.AddFeature(&duplicate);
    const bool attached = renderer.FindFeature(extension.Name()) == &extension;
    const bool detached = renderer.RemoveFeature(&extension) && renderer.FindFeature(extension.Name()) == nullptr;
    const bool reattached = renderer.AddFeature(&extension) && renderer.RemoveFeature(&extension);
    const bool registry_valid = builtin_order && first_attach && duplicate_rejected && attached && detached && reattached &&
                                !renderer.RemoveFeature(renderer.FindFeature("RayTraceGI")) && renderer.GetFeatures() == builtins;
    std::cout << "feature registration pass=" << registry_valid << '\n';

    auto *ssao = renderer.FindFeature("SSAO");
    auto *fog = renderer.FindFeature("VolumetricFog");
    auto *raytrace = static_cast<RayTraceGI *>(renderer.FindFeature("RayTraceGI"));
    auto *ddgi = renderer.FindFeature("DDGI");
    if (!registry_valid || !ssao || !fog || !raytrace || !ddgi)
        return false;
    FeaturePolicyExtension observer("ViewContextObserver");
    if (!renderer.AddFeature(&observer))
        return false;
    Scope<VolumetricClouds> clouds;
    if (!skip_cloud_diagnostic)
    {
        clouds = MakeScope<VolumetricClouds>();
        clouds->SetActive(false);
        if (!renderer.AddFeature(clouds.get()))
            return false;
    }
    const auto environment_entity = scene.AddObject("M3 view environment");
    scene.GetRegister().AddComponent<ECS::EnvironmentComponent>(environment_entity);
    raytrace->_use_hardware_ray_tracing = false;
    raytrace->_accumulation_mode = EPathTracerAccumulationMode::kDisabled;
    camera._anti_aliasing = EAntiAliasing::kNone;
    camera._is_scene_camera = true;
    const auto grid_shader = AssetSystem::Get().LoadSnapshot<Shader>("Shaders/hlsl/plane_grid.alasset");
    if (!grid_shader)
        return false;
    const auto defaults = Application::Get().GetRenderDefaults();
    auto grid_material = defaults ? defaults->GridMaterial() : nullptr;
    if (grid_material == nullptr)
    {
        return false; // A normal initialized runtime owns this builtin; a fixture must not invent a persistent Asset for it.
    }

    const auto volume_entity = scene.AddObject("Feature policy DDGI volume");
    auto &volume = scene.GetRegister().AddComponent<ECS::DDGIVolumeComponent>(volume_entity);
    volume._probe_count = raster_only_diagnostic ? Vector3UInt(1u, 1u, 1u) : Vector3UInt(2u, 2u, 2u);
    volume._draw_probes = false;
    scene.AddObject(CreateTaaSceneMesh(true), Material::CreateStandard("Feature policy opaque"));
    auto transparent = MakeRef<Material>(AssetSystem::Get().GetHandle<Shader>("Shaders/hlsl/forwardlit.alasset").ResolveMutableSnapshot(),
                                         "Feature policy transparent");
    transparent->SetCullMode(ECullMode::kNone);
    scene.AddObject(CreateTaaSceneMesh(false), transparent);

    auto &assets = Ailu::AssetSystemTestAccess::Registry(AssetSystem::Get());
    auto texture = Texture2D::Create(8u, 8u, ETextureFormat::kRGBA32);
    Vector<u8> pixels(8u * 8u * 4u, 255u);
    texture->SetPixelData(pixels.data(), 0u, 0u);
    texture->ApplySync();
    const Guid texture_guid = Guid::Generate();
    if (!assets.Publish(assets.GetOrCreateHandle<Texture2D>(texture_guid), texture, {}))
        return false;
    auto sprite = MakeRef<Sprite>("Feature policy sprite");
    sprite->_texture.SetGuid(texture_guid);
    const Guid sprite_guid = Guid::Generate();
    const auto sprite_handle = assets.GetOrCreateHandle<Sprite>(sprite_guid);
    if (!assets.Publish(sprite_handle, sprite, {}))
        return false;
    const auto sprite_entity = scene.AddObject("Feature policy sprite");
    auto &sprite_component = scene.GetRegister().AddComponent<ECS::SpriteRendererComponent>(sprite_entity);
    sprite_component._sprite_guid = sprite_component._sprite_handle_guid = sprite_guid;
    sprite_component._sprite_handle = sprite_handle;

    Camera probe(1.f, .1f, 100.f);
    probe.OutputSize(64, 64);
    probe._postprocess_enabled = false;
    Camera after_probe(1.f, .1f, 100.f);
    after_probe.Position(camera.Position());
    after_probe.LookTo(camera.Forward(), camera.Up());
    after_probe.OutputSize(64, 64);
    after_probe._postprocess_enabled = false;
    Camera ortho(1.f, .1f, 100.f, ECameraType::kOrthographic);
    ortho.OutputSize(64, 64);
    ortho._postprocess_enabled = false;

    bool passed = true;
    const auto expect = [&](const Camera &view, const char *label, bool expect_ssao, bool expect_fog, bool expect_raytrace, bool expect_ddgi = true)
    {
        const auto snapshots = renderer.GetRenderGraphDebugSnapshots();
        const auto snapshot = std::find_if(snapshots.begin(), snapshots.end(), [&](const auto &entry)
        {
            return entry._camera_runtime_id == view.RuntimeId() && entry._frame_index == g_pGfxContext->GetFrameCount();
        });
        if (snapshot == snapshots.end() || snapshot->_execution_status != "Executed")
        {
            std::cerr << label << ": no executed RenderGraph snapshot\n";
            passed = false;
            return;
        }
        const auto find_pass = [&](const String &name) -> const RDG::RenderGraphPassSnapshot *
        {
            const auto pass = std::find_if(snapshot->_passes.begin(), snapshot->_passes.end(),
                [&](const auto &entry) { return entry._name == name; });
            return pass != snapshot->_passes.end() ? &*pass : nullptr;
        };
        const auto *integration = find_pass("VolumetricFog_LightIntegration");
        const auto *lighting = find_pass("DeferredLightingPass");
        const bool has_ssao = find_pass("SSAO Compute") != nullptr;
        const bool has_fog = integration != nullptr;
        const bool has_raytrace = find_pass("RayTrace GI") != nullptr;
        const bool has_lighting = lighting != nullptr;
        bool fog_version_matches = !expect_fog;
        if (expect_fog && integration != nullptr)
        {
            const auto output = std::find_if(integration->_accesses.begin(), integration->_accesses.end(), [](const auto &access)
            {
                return access._is_output && access._resource_name == "VolumetricFogAccumTexture";
            });
            if (output != integration->_accesses.end())
            {
                fog_version_matches = true;
                for (const char *consumer : {"VolumetricFog_Composite", "TransparentPass", "SpriteRenderPass", "GizmoPass"})
                {
                    const auto *pass = find_pass(consumer);
                    const bool reads_output = pass != nullptr && std::any_of(pass->_accesses.begin(), pass->_accesses.end(), [&](const auto &access)
                    {
                        return !access._is_output && access._has_producer && access._handle == output->_handle;
                    });
                    if (!reads_output)
                        std::cerr << label << ": missing current fog version in " << consumer << '\n';
                    fog_version_matches &= reads_output;
                }
            }
        }
        u32 ddgi_bindings = 0u;
        if (lighting != nullptr)
            for (const auto &access : lighting->_accesses)
                if (!access._is_output && access._resource_name.starts_with("DDGI_") &&
                    (access._resource_name.find("Atlas") != String::npos || access._resource_name.ends_with("_ProbeData")))
                    ++ddgi_bindings;
        const bool ddgi_update = find_pass("DDGI Probe Trace") != nullptr;
        const bool ddgi_matches = ddgi_bindings == (expect_ddgi && !expect_raytrace ? 3u : 0u) &&
                                  ddgi_update == (expect_ddgi && !expect_raytrace && &view == &camera);
        const bool has_fog_resource = std::any_of(snapshot->_textures.begin(), snapshot->_textures.end(),
            [](const auto &texture) { return texture._name == "VolumetricFogAccumTexture"; });
        const bool matches = has_ssao == expect_ssao && has_fog == expect_fog && has_raytrace == expect_raytrace &&
                             has_lighting != expect_raytrace && has_fog_resource == expect_fog && find_pass("RTXDIPass") == nullptr &&
                             fog_version_matches && ddgi_matches;
        std::cout << label << ": frame=" << g_pGfxContext->GetFrameCount() << " ssao=" << has_ssao << " fog=" << has_fog
                  << " fog_version=" << fog_version_matches << " raytrace=" << has_raytrace << " raster_lighting=" << has_lighting
                  << " ddgi_bindings=" << ddgi_bindings << " ddgi_update=" << ddgi_update << " pass=" << matches << std::endl;
        std::cout << "pass order " << label << '=';
        for (const auto &pass : snapshot->_passes)
            std::cout << '|' << pass._name;
        std::cout << std::endl;
        passed &= matches;
    };
    const auto render_view = [&](Camera &view, const RenderRequest &request)
    {
        view.PrepareRenderFrame(g_pGfxContext->GetFrameCount(), renderer.GetTextureMipBias());
        renderer.RenderView(MakeRenderViewRequest(scene, view, request), scene);
    };

    auto second_scene = MakeRef<Scene>("M3 isolated empty scene");
    auto reflection_cube = RenderTexture::Create(64u, "M3 reflection cube", ERenderTargetFormat::kDefaultHDR, false, false, false);
    auto static_cube = RenderTexture::Create(64u, "M3 static diffuse cube", ERenderTargetFormat::kDefaultHDR, false, false, false);
    u32 frame = 0;
    app._after_render = [&]()
    {
        ++frame;
        if (frame >= 21u)
        {
            const bool reverse_order = (frame & 1u) != 0u;
            const bool taa_views = frame >= 31u && frame <= 50u;
            camera._anti_aliasing = after_probe._anti_aliasing = taa_views ? EAntiAliasing::kTAA : EAntiAliasing::kNone;
            after_probe._postprocess_enabled = taa_views;
            camera._layer_mask = 1u;
            after_probe._layer_mask = 2u;
            const Vector2D<u32> size_a = reverse_order ? Vector2D<u32>{257u, 137u} : Vector2D<u32>{320u, 180u};
            const Vector2D<u32> size_b = reverse_order ? Vector2D<u32>{640u, 480u} : Vector2D<u32>{1280u, 720u};
            camera.OutputSize(size_a.x, size_a.y);
            after_probe.OutputSize(size_b.x, size_b.y);
            auto request_a = MakeCameraRenderRequest();
            auto request_b = request_a;
            request_b._enable_shadows = false;
            request_b._feature_flags &= ~kRenderFeatureEnvironmentIbl;
            u64 view_a = 0u, view_b = 0u;
            bool view_checks = true;
            const auto render_and_check = [&](Camera &view, const RenderRequest &request, Vector2D<u32> size, bool visible, u64 &view_id)
            {
                render_view(view, request);
                view_id = observer._view_id;
                const auto &camera_data = *ConstantBuffer::As<CBufferPerCameraData>(observer._camera_cbuf);
                view_checks &= observer._scene == &scene && observer._size == size && observer._resolution_changed &&
                    (observer._visible_count > 0u) == visible && camera_data._RenderFeatureFlags == request._feature_flags &&
                    camera_data._ScreenParams.z == static_cast<f32>(size.x) && camera_data._ScreenParams.w == static_cast<f32>(size.y);
            };
            if (reverse_order)
            {
                render_and_check(after_probe, request_b, size_b, false, view_b);
                render_and_check(camera, request_a, size_a, true, view_a);
            }
            else
            {
                render_and_check(camera, request_a, size_a, true, view_a);
                render_and_check(after_probe, request_b, size_b, false, view_b);
            }
            view_checks &= view_a != view_b;
            for (const auto &[view_id, size] : {std::pair{view_a, size_a}, std::pair{view_b, size_b}})
            {
                const auto snapshots = renderer.GetRenderGraphDebugSnapshots();
                const auto found = std::find_if(snapshots.begin(), snapshots.end(), [view_id](const auto &snapshot) { return snapshot._view_id == view_id; });
                if (found != snapshots.end())
                    view_checks &= std::any_of(found->_passes.begin(), found->_passes.end(), [](const auto &pass)
                                               { return pass._name == "TemporalAA"; }) == taa_views;
                view_checks &= found != snapshots.end() && std::any_of(found->_textures.begin(), found->_textures.end(), [size](const auto &texture)
                {
                    return texture._name == "_CameraColorAttachmentA" && texture._has_physical_desc &&
                        texture._physical_desc._extent._width == size.x && texture._physical_desc._extent._height == size.y;
                });
            }
            if (frame <= 30u)
            {
                auto *primary_primitives = observer._primitive_buffer;
                auto *primary_materials = observer._material_buffer;
                auto *primary_scene_cbuf = observer._base_scene_cbuf;
                const auto primary_scene = *ConstantBuffer::As<CBufferPerSceneData>(primary_scene_cbuf);
                renderer.RenderView(MakeRenderViewRequest(*second_scene, camera, request_b), *second_scene);
                view_checks &= observer._scene == second_scene.get() && observer._visible_count == 0u &&
                    observer._primitive_buffer != primary_primitives && observer._material_buffer != primary_materials;
                render_view(camera, request_a);
                view_checks &= observer._scene == &scene && observer._primitive_buffer == primary_primitives &&
                    observer._material_buffer == primary_materials && observer._base_scene_cbuf == primary_scene_cbuf &&
                    std::memcmp(&primary_scene, primary_scene_cbuf->GetData(), sizeof(primary_scene)) == 0;
            }
            std::cout << "M3 view/scene/resize frame=" << frame << " reverse=" << reverse_order << " pass=" << view_checks << std::endl;
            passed &= view_checks;
            if (frame == 30u)
            {
                Camera recreated(1.f, .1f, 100.f);
                recreated.OutputSize(64u, 64u);
                recreated._postprocess_enabled = false;
                render_view(recreated, request_b);
                passed &= observer._view_id != view_a && observer._view_id != view_b;
                second_scene.reset();
            }
            if (frame == 160u)
                app.Stop();
            return;
        }
        switch (frame)
        {
            case 12:
            {
                expect(camera, "raster defaults", true, true, false);
                DebugTexturePreviewSelection selected;
                for (const auto &snapshot : renderer.GetRenderGraphDebugSnapshots())
                {
                    if (snapshot._camera_runtime_id != camera.RuntimeId())
                        continue;
                    for (const auto &pass : snapshot._passes)
                    {
                        if (pass._name != "DeferedGeometryPass")
                            continue;
                        for (const auto &access : pass._accesses)
                            if (access._is_output && access._resource_name == "_GBuffer1")
                                selected = {access._resource_name, pass._record_index, pass._name, access._access_index, true};
                    }
                }
                passed &= !selected._resource_name.empty();
                renderer.SetDebugTexturePreviewRequest(MakeRenderViewId(scene.ID(), camera.RuntimeId(), ERenderPurpose::kCamera), selected._resource_name, selected._pass_record_index,
                                                       selected._pass_name, 0u, selected._access_index, true);
                renderer.SetDebugTextureThumbnailRequests(MakeRenderViewId(scene.ID(), camera.RuntimeId(), ERenderPurpose::kCamera), {selected}, true);
                ssao->SetActive(false);
                fog->SetActive(false);
                break;
            }
            case 13:
            {
                expect(camera, "raster overrides", false, false, false);
                const auto preview = renderer.GetDebugTexturePreview();
                const auto thumbnails = renderer.GetDebugTextureThumbnailResults();
                u32 boundary_previews = 0u;
                for (const auto &snapshot : renderer.GetRenderGraphDebugSnapshots())
                    if (snapshot._camera_runtime_id == camera.RuntimeId())
                        for (const auto &pass : snapshot._passes)
                            if (pass._name == "RenderGraphTextureBoundaryPreview")
                                boundary_previews += std::any_of(pass._accesses.begin(), pass._accesses.end(), [](const auto &access)
                                {
                                    return !access._is_output && access._resource_name == "_GBuffer1" && access._has_producer;
                                });
                const bool captured = boundary_previews == 2u && preview != nullptr && preview->Width() == camera.RenderSize().x &&
                    preview->Height() == camera.RenderSize().y &&
                    renderer.IsDebugTexturePreviewFrozen() && thumbnails.size() == 1u && thumbnails[0]._texture != nullptr &&
                    thumbnails[0]._resource_name == "_GBuffer1" && thumbnails[0]._source_frame == g_pGfxContext->GetFrameCount();
                std::cout << "texture debugger capture and freeze=" << captured << std::endl;
                passed &= captured;
                renderer.SetDebugTexturePreviewFrozen(false);
                render_view(probe, MakeReflectionProbeRenderRequest(10.f));
                expect(probe, "reflection probe", false, false, false);
                render_view(after_probe, MakeCameraRenderRequest());
                expect(after_probe, "raster overrides after probe", false, false, false);
                bool other_view_recorded_preview = false;
                for (const auto &snapshot : renderer.GetRenderGraphDebugSnapshots())
                    if (snapshot._camera_runtime_id != camera.RuntimeId())
                        other_view_recorded_preview |= std::any_of(snapshot._passes.begin(), snapshot._passes.end(), [](const auto &pass)
                        {
                            return pass._name == "RenderGraphTextureBoundaryPreview";
                        });
                renderer.SetDebugTexturePreviewRequest(0u, {});
                renderer.SetDebugTextureThumbnailRequests(0u, {});
                const bool isolated_and_cleared = !other_view_recorded_preview && !renderer.GetDebugTexturePreview() &&
                                                  renderer.GetDebugTextureThumbnailResults().empty();
                std::cout << "texture debugger view isolation and clear=" << isolated_and_cleared << std::endl;
                passed &= isolated_and_cleared;
                passed &= !renderer.IsFeatureScheduled(*ssao) && !renderer.IsFeatureScheduled(*fog);
                ssao->ClearActiveOverride();
                fog->ClearActiveOverride();
                break;
            }
            case 14:
            {
                expect(camera, "raster defaults restored", true, true, false);
                render_view(ortho, MakeCameraRenderRequest());
                expect(ortho, "orthographic", true, false, false);
                if (clouds != nullptr)
                    clouds->SetActive(true);
                render_view(after_probe, MakeCameraRenderRequest());
                render_view(camera, MakeCameraRenderRequest());
                const bool separate_cloud_views = skip_cloud_diagnostic || clouds->GetViewStateCount() == 2u;
                std::cout << "M3 independent cloud view histories=" << separate_cloud_views << " diagnostic_skip=" << skip_cloud_diagnostic << std::endl;
                passed &= separate_cloud_views;
                if (clouds != nullptr)
                    clouds->SetActive(false);
                if (raster_only_diagnostic)
                {
                    std::cout << "M3 diagnostic scope=raster-only frames=14" << std::endl;
                    app.Stop();
                }
                else
                    renderer._is_use_raytracing = true;
                break;
            }
            case 15:
            {
                expect(camera, "path tracing default", false, false, true);
                if (!skip_second_ray_diagnostic)
                {
                    render_view(after_probe, MakeCameraRenderRequest());
                    expect(after_probe, "second path tracing view", false, false, true);
                }
                const bool separate_raytrace_views = raytrace->GetViewStateCount() == (skip_second_ray_diagnostic ? 1u : 2u);
                std::cout << "M3 independent raytrace view histories=" << separate_raytrace_views << " diagnostic_skip=" << skip_second_ray_diagnostic << std::endl;
                passed &= separate_raytrace_views;
                passed &= renderer.IsFeatureRequested(*raytrace);
                passed &= renderer.IsFeatureScheduled(*raytrace);
                render_view(probe, MakeStaticDiffuseProbeRenderRequest(10.f));
                expect(probe, "static diffuse probe", false, false, false);
                break;
            }
            case 16:
            {
                expect(camera, "path tracing after probe", false, false, true);
                if (!skip_second_ray_diagnostic)
                {
                    render_view(after_probe, MakeCameraRenderRequest());
                    expect(after_probe, "second path tracing view ready", false, false, true);
                    const u64 first_dispatches = raytrace->GetViewDispatchCount(MakeRenderViewId(scene.ID(), camera.RuntimeId(), ERenderPurpose::kCamera));
                    const u64 second_dispatches = raytrace->GetViewDispatchCount(MakeRenderViewId(scene.ID(), after_probe.RuntimeId(), ERenderPurpose::kCamera));
                    std::cout << "M3 recorded primary dispatches first=" << first_dispatches << " second=" << second_dispatches << std::endl;
                    passed &= first_dispatches > 0u && second_dispatches > 0u;
                }
                raytrace->SetActive(false);
                break;
            }
            case 17:
                expect(camera, "path tracing disabled fallback", true, true, false);
                raytrace->ClearActiveOverride();
                break;
            case 18:
                expect(camera, "path tracing reenabled", false, false, true);
                renderer._is_use_raytracing = false;
                break;
            case 19:
                expect(camera, "raster restored after path tracing", true, true, false);
                ddgi->SetActive(false);
                break;
            case 20:
            {
                expect(camera, "ddgi disabled", true, true, false, false);
                auto *first_scene_cbuf = observer._scene_cbuf;
                const auto base_scene = *ConstantBuffer::As<CBufferPerSceneData>(first_scene_cbuf);
                auto *base_scene_cbuf = observer._base_scene_cbuf;
                const auto scene_snapshot = *ConstantBuffer::As<CBufferPerSceneData>(base_scene_cbuf);
                auto disabled_request = MakeCameraRenderRequest();
                disabled_request._feature_flags &= ~kRenderFeatureEnvironmentIbl;
                disabled_request._enable_shadows = false;
                render_view(after_probe, disabled_request);
                auto *disabled_scene_cbuf = observer._scene_cbuf;
                const auto disabled_scene = *ConstantBuffer::As<CBufferPerSceneData>(disabled_scene_cbuf);
                const auto disabled_camera = *ConstantBuffer::As<CBufferPerCameraData>(observer._camera_cbuf);
                render_view(probe, MakeReflectionProbeRenderRequest(10.f));
                const auto enabled_camera = *ConstantBuffer::As<CBufferPerCameraData>(observer._camera_cbuf);
                const auto &unchanged_disabled_scene = *ConstantBuffer::As<CBufferPerSceneData>(disabled_scene_cbuf);
                const auto &unchanged_base_scene = *ConstantBuffer::As<CBufferPerSceneData>(first_scene_cbuf);
                const bool isolated_scene = std::memcmp(&scene_snapshot, base_scene_cbuf->GetData(), sizeof(scene_snapshot)) == 0 &&
                    first_scene_cbuf != disabled_scene_cbuf &&
                    disabled_scene_cbuf != observer._scene_cbuf &&
                    std::memcmp(&base_scene, &unchanged_base_scene, sizeof(base_scene)) == 0 &&
                    std::memcmp(&disabled_scene, &unchanged_disabled_scene, sizeof(disabled_scene)) == 0 &&
                    disabled_scene._DirectionalLights[0]._shadowmap_index == -1 &&
                    (disabled_camera._RenderFeatureFlags & kRenderFeatureEnvironmentIbl) == 0u &&
                    (enabled_camera._RenderFeatureFlags & kRenderFeatureEnvironmentIbl) != 0u &&
                    disabled_scene.g_EnvironmentIntensity == base_scene.g_EnvironmentIntensity;
                std::cout << "M3 scene/view constants isolation=" << isolated_scene << std::endl;
                passed &= isolated_scene;
                Camera reflection_camera(1.f, .1f, 100.f);
                Camera static_camera(1.f, .1f, 100.f);
                reflection_camera.TargetTexture(reflection_cube.get());
                static_camera.TargetTexture(static_cube.get());
                static_camera.Position({3.f, 2.f, -4.f});
                auto static_request = MakeStaticDiffuseProbeRenderRequest(10.f);
                static_request._feature_flags = 0u;
                const auto render_cube = [&](const Camera &source, const RenderRequest &settings)
                {
                    auto request = MakeRenderViewRequest(scene, source, settings);
                    for (u32 face_index = 0u; face_index < 6u; ++face_index)
                    {
                        request._camera = source.CreateCubemapRenderSnapshot(static_cast<ECubemapFace>(face_index + 1u));
                        request._camera->OutputSize(request._output->Width(), request._output->Height());
                        request._camera->PrepareRenderFrame(g_pGfxContext->GetFrameCount(), renderer.GetTextureMipBias());
                        request._array_slice = face_index;
                        request._is_cubemap = true;
                        request._view_id = MakeRenderViewId(scene.ID(), source.RuntimeId(), settings._purpose, face_index + 1u);
                        renderer.RenderView(request, scene);
                    }
                };
                render_cube(reflection_camera, MakeReflectionProbeRenderRequest(10.f));
                render_cube(static_camera, static_request);
                auto cube_views = observer._cubemap_view_ids;
                std::sort(cube_views.begin(), cube_views.end());
                cube_views.erase(std::unique(cube_views.begin(), cube_views.end()), cube_views.end());
                const bool cube_isolation = reflection_cube->Dimension() == ETextureDimension::kCube &&
                    static_cube->Dimension() == ETextureDimension::kCube && cube_views.size() == 12u &&
                    observer._cubemap_camera_cbufs.size() == 12u && observer._cubemap_flags_match &&
                    std::memcmp(&scene_snapshot, base_scene_cbuf->GetData(), sizeof(scene_snapshot)) == 0;
                std::cout << "M3 reflection/static cube isolation=" << cube_isolation << " views=" << cube_views.size() << std::endl;
                passed &= cube_isolation;
                break;
            }
        }
    };
    app.Run();
    app._after_render = {};
    auto finish = CommandBufferPool::Get("M3ValidationFinish");
    g_pGfxContext->ExecuteCommandBufferSync(finish);
    CommandBufferPool::Release(finish);
    g_pGfxContext->WaitForGpu();
    CheckValidationMessages();
    if (clouds != nullptr)
        passed &= renderer.RemoveFeature(clouds.get());
    passed &= renderer.RemoveFeature(&observer);
    return passed && frame == (raster_only_diagnostic ? 14u : 160u);
}

int wmain(int argc, wchar_t **argv)
{
    WString engine_res_root;
    if (argc >= 6 && WString(argv[argc - 2]) == L"--engine-res-root")
    {
        engine_res_root = argv[argc - 1];
        argc -= 2;
    }
    if (argc != 4 && argc != 5) return 2;
    const bool render_graph = argc == 5 && WString(argv[4]) == L"--rg";
    const bool feature_policy_mode = argc == 5 && WString(argv[4]) == L"--feature-policy";
    const bool capture_jobs_mode = argc == 5 && WString(argv[4]) == L"--capture-jobs";
    const bool static_probe_bake_mode = argc == 5 && WString(argv[4]) == L"--static-probe-bake";
    const bool control_mode = argc == 5 && WString(argv[4]) == L"--scene-controls";
    const bool transparent_mode = argc == 5 && WString(argv[4]) == L"--transparent";
    const bool cloud_mode = argc == 5 && WString(argv[4]) == L"--cloud";
    const bool lookup_mode = argc == 5 && WString(argv[4]) == L"--path-light-lookup";
    const bool reference_sky_mode = argc == 5 && WString(argv[4]) == L"--rtgi-reference-sky";
    const bool bindless_mode = argc == 5 && WString(argv[4]) == L"--rtgi-bindless";
    const bool rtgi_mode = reference_sky_mode || bindless_mode || (argc == 5 && WString(argv[4]) == L"--rtgi");
    const bool m8_long_run = argc == 5 && WString(argv[4]) == L"--m8-longrun";
    const bool m8_performance = argc == 5 && WString(argv[4]) == L"--m8-performance";
    const bool m8_mode = argc == 5 && (WString(argv[4]) == L"--m8" || m8_long_run || m8_performance);
    const bool scene_mode = argc == 5 && (WString(argv[4]) == L"--scene" || control_mode || transparent_mode ||
                                        cloud_mode || rtgi_mode || m8_mode);
    RENDERDOC_API_1_1_2 *renderdoc_api = nullptr;
    wchar_t renderdoc_path[MAX_PATH]{};
    if ((render_graph || m8_performance) &&
        GetEnvironmentVariableW(L"AILU_TAA_RENDERDOC_DLL", renderdoc_path, MAX_PATH) > 0u)
    {
        const HMODULE module = LoadLibraryW(renderdoc_path);
        const auto get_api = module ? reinterpret_cast<pRENDERDOC_GetAPI>(GetProcAddress(module, "RENDERDOC_GetAPI")) : nullptr;
        if (!get_api || get_api(eRENDERDOC_API_Version_1_1_2, reinterpret_cast<void **>(&renderdoc_api)) != 1)
            return 4;
    }
    pow2::Assert::SetLoggingHandler();
    InstallCrashHandler();
    AddVectoredExceptionHandler(1, RecordValidationFailure);
    LogMgr::Init();
    std::filesystem::create_directories(argv[2]);
    Application::SetEngineConfigPath(argv[3]);
    Microsoft::WRL::ComPtr<ID3D12Debug> debug;
    if (FAILED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) return 3;
    debug->EnableDebugLayer();
    Microsoft::WRL::ComPtr<ID3D12DeviceRemovedExtendedDataSettings1> dred_settings;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&dred_settings))))
    {
        dred_settings->SetAutoBreadcrumbsEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
        dred_settings->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    }
    AcceptanceApplication app;
    ApplicationInitContext init;
    init._project_file_path = argv[1]; init._enable_audio = false;
    init._runtime_engine_root = engine_res_root;
    ApplicationDesc desc;
    desc._window_width = desc._gameview_width = 320;
    desc._window_height = desc._gameview_height = 180;
    if (app.Initialize(desc, init) != 0) return 3;
    if (renderdoc_api)
    {
        const String capture_prefix = (std::filesystem::path(argv[2]) / "TAA_RG").string();
        renderdoc_api->SetCaptureFilePathTemplate(capture_prefix.c_str());
        renderdoc_api->SetActiveWindow(static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice(),
                                      app.GetWindow().GetNativeWindowPtr());
    }
    Microsoft::WRL::ComPtr<ID3D12InfoQueue> queue;
    auto *device = static_cast<RHI::DX12::D3DContext *>(g_pGfxContext)->GetDevice();
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&queue)))) return 3;
    queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, false);
    queue->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, false);
    s_debug_queue = queue.Get();
    app.SetMultiThreadRendering(false);
    ShowWindow(static_cast<HWND>(app.GetWindow().GetNativeWindowPtr()), SW_HIDE);
    Camera camera(16.f / 9.f, .1f, 100.f);
    camera.SetLens(60.f, 16.f / 9.f, .1f, 100.f);
    camera.Position({0, 0, -5}); camera.OutputSize(320, 180);
    camera._anti_aliasing = EAntiAliasing::kTAA;
    camera.MarkDirty(); camera.RecalculateMatrix();
    Camera::sScene = Camera::sMain = Camera::sCurrent = &camera;
    auto pipeline = MakeScope<RenderPipeline>();
    RenderPipeline::Register(pipeline.get());
    auto scene = MakeRef<Scene>("M3Temporary");
    SceneMgr::Get().OpenTemporaryScene(scene);
    Camera::sCurrent = &camera;
    auto *renderer = pipeline->GetRenderer();
    if (feature_policy_mode || capture_jobs_mode || static_probe_bake_mode)
    {
        const bool passed = capture_jobs_mode ? VerifyCaptureJobs(app, *pipeline, *scene, camera, std::filesystem::path(argv[2]))
            : static_probe_bake_mode ? VerifyStaticProbeBake(app, *pipeline, *scene, camera, std::filesystem::path(argv[2]))
                                     : VerifyRenderFeaturePolicy(app, *renderer, *scene, camera);
        g_pGfxContext->WaitForGpu();
        CheckValidationMessages();
        std::cout << "D3D12 errors=" << s_gpu_error_count << '\n';
        scene.reset();
        RenderPipeline::Register(nullptr);
        pipeline.reset();
        Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
        s_debug_queue = nullptr;
        app.Finalize();
        return passed && s_gpu_error_count == 0u ? 0 : 1;
    }
    for (auto *feature : renderer->GetFeatures()) feature->SetActive(false);
    TemporalAA *scene_taa = nullptr;
    Scope<TaaSceneAcceptanceFeature> scene_feature;
    Scope<TaaTransparentAcceptance> transparent_feature;
    Scope<TaaCloudAcceptance> cloud_feature;
    Scope<TaaRtgiAcceptance> rtgi_feature;
    Scope<TaaM8Acceptance> m8_feature;
    Ref<Material> bright_material;
    Vector<Ref<Texture2D>> path_test_textures;
    ECS::Entity rails_entity = ECS::kInvalidEntity;
    ECS::Entity occluder_entity = ECS::kInvalidEntity;
    if (transparent_mode)
    {
        transparent_feature = MakeScope<TaaTransparentAcceptance>(argv[2], camera, *scene, *renderer);
        renderer->AddFeature(transparent_feature.get());
    }
    if (cloud_mode)
    {
        const auto environment = scene->AddObject("M6ProceduralEnvironment");
        scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(environment);
        const auto sun_entity = scene->AddObject("M6Sun");
        auto &sun = scene->GetRegister().AddComponent<ECS::LightComponent>(sun_entity);
        sun._type = ECS::ELightType::kDirectional;
        sun._light = {};
        sun._light._light_color = Color(1.f, 1.f, 1.f, 1.f);
        sun._light._light_dir = Vector4f(0.f, -1.f, 0.f, 0.f);
        sun._light._intensity = 1.f;
        sun._light._intensity_unit = ECS::ELightIntensityUnit::kLux;
        sun._shadow = {};
        scene->GetRegister().GetComponent<ECS::TransformComponent>(sun_entity)->SetLocalRotation(
            Quaternion::EulerAngles(90.f, 0.f, 0.f));
        cloud_feature = MakeScope<TaaCloudAcceptance>(argv[2], camera, *renderer);
        renderer->AddFeature(cloud_feature.get());
    }
    if (rtgi_mode)
    {
        renderer->_is_use_raytracing = true;
        const auto environment = scene->AddObject("M7Environment");
        scene->GetRegister().AddComponent<ECS::EnvironmentComponent>(environment);
        rtgi_feature = MakeScope<TaaRtgiAcceptance>(argv[2], camera, *renderer);
        renderer->AddFeature(rtgi_feature.get());
    }
    if (m8_mode)
    {
        m8_feature = MakeScope<TaaM8Acceptance>(argv[2], camera, *scene, *renderer, m8_long_run, m8_performance);
        renderer->AddFeature(m8_feature.get());
        app._after_render = [&]() { m8_feature->AfterRender(); };
    }
    if (scene_mode && !transparent_mode && !cloud_mode && !m8_mode)
    {
        for (auto *existing_feature : renderer->GetFeatures())
            if (existing_feature->Name() == "TemporalAA")
                scene_taa = dynamic_cast<TemporalAA *>(existing_feature);
        if (!scene_taa)
            return 4;
        bright_material = Material::CreateStandard("M3BrightGeometry");
        auto dark_material = Material::CreateStandard("M3DarkGeometry");
        bright_material->SetCullMode(ECullMode::kNone);
        dark_material->SetCullMode(ECullMode::kNone);
        bright_material->SetVector("_AlbedoValue", Vector4f(0.f, 0.f, 0.f, 1.f));
        dark_material->SetVector("_AlbedoValue", Vector4f(0.f, 0.f, 0.f, 1.f));
        bright_material->SetVector("_EmissionValue", Vector4f(.8f, .8f, .8f, 1.f));
        dark_material->SetVector("_EmissionValue", Vector4f(.04f, .04f, .04f, 1.f));
        if (bindless_mode)
        {
            const Ref<Material> materials[] = {bright_material, dark_material};
            for (u32 material_index = 0; material_index < 2u; ++material_index)
            {
                auto texture = Texture2D::Create(8u, 8u, ETextureFormat::kRGBA32);
                Vector<u8> pixels(8u * 8u * 4u, 0u);
                for (u32 pixel_index = 0; pixel_index < 64u; ++pixel_index)
                {
                    pixels[pixel_index * 4u + material_index * 2u] = 255u;
                    pixels[pixel_index * 4u + 3u] = 255u;
                }
                texture->SetPixelData(pixels.data(), 0u, 0u);
                texture->ApplySync();
                materials[material_index]->SetTexture(ETextureUsage::kEmission, texture.get());
                materials[material_index]->SetVector("_EmissionValue", Vector4f(1.f));
                materials[material_index]->SetFloat("_MetallicValue", 1.f);
                materials[material_index]->SetFloat("_RoughnessValue", 0.f);
                path_test_textures.push_back(texture);
            }
        }
        if (!reference_sky_mode) scene->AddObject(CreateTaaSceneMesh(true), dark_material);
        rails_entity = scene->AddObject(CreateTaaSceneMesh(false), bright_material);
        if (control_mode)
        {
            occluder_entity = scene->AddObject(CreateTaaSceneMesh(true), dark_material);
            scene->GetRegister().GetComponent<ECS::TransformComponent>(occluder_entity)->SetLocalPosition({0.f, 0.f, 20.f});
        }
    }
    Scope<TaaAcceptanceFeature> feature;
    if (cloud_mode)
    {
        // BeginFrame updates TimeMgr after _before_update; freeze shader time at the last point before RenderFrame instead.
        app._prepare_render = []
        {
            TimeMgr::TickTimeSinceLoad = 0.f;
            TimeMgr::s_delta_time = TimeMgr::s_smooth_delta_time = 1.f / 60.f;
        };
    }
    u32 frame = 0u;
    bool failed = false;
    app._before_update += [&]()
    {
        ++frame;
        if (renderdoc_api && (frame == 140u || (m8_performance && frame == 540u)))
            renderdoc_api->TriggerMultiFrameCapture(2u);
        if (lookup_mode && frame == 90u)
        {
            failed = !RunPathLightLookupSmoke(argv[2]);
        }
        if (lookup_mode && frame == 95u) app.Stop();
        if (frame == 90u && !lookup_mode && !transparent_mode && !cloud_mode && !rtgi_mode && !m8_mode)
        {
            if (scene_mode)
            {
                scene_feature = MakeScope<TaaSceneAcceptanceFeature>(argv[2], camera);
                scene_feature->_pass._taa = scene_taa;
                scene_feature->_pass._bright_material = bright_material;
                if (control_mode)
                {
                    scene_feature->_pass._total_samples = 334u;
                    scene_feature->_pass._rails = scene->GetRegister().GetComponent<ECS::TransformComponent>(rails_entity);
                    scene_feature->_pass._occluder = scene->GetRegister().GetComponent<ECS::TransformComponent>(occluder_entity);
                }
                renderer->AddFeature(scene_feature.get());
            }
            else
            {
                feature = MakeScope<TaaAcceptanceFeature>(argv[2], camera);
                renderer->AddFeature(feature.get());
            }
        }
        if (scene_feature)
            scene_feature->_pass.Prepare(frame - 90u);
        if (m8_feature && frame >= 90u)
        {
            m8_feature->Prepare(frame - 90u);
            if (m8_feature->Finished())
            {
                failed = m8_feature->_failed;
                app.Stop();
            }
        }
        if (transparent_feature && frame >= 90u)
        {
            transparent_feature->Prepare(frame - 90u);
            if (transparent_feature->Finished())
            {
                failed = transparent_feature->_failed;
                app.Stop();
            }
        }
        if (cloud_feature && frame >= 90u)
        {
            cloud_feature->Prepare(frame - 90u);
            if (cloud_feature->Finished())
            {
                failed = cloud_feature->_failed;
                app.Stop();
            }
        }
        if (rtgi_feature && frame >= 90u)
        {
            rtgi_feature->Prepare(frame - 90u);
            if (rtgi_feature->Finished())
            {
                failed = rtgi_feature->_failed;
                app.Stop();
            }
        }
        if (scene_feature && scene_feature->_pass.Finished())
        {
            failed = scene_feature->_pass._failed;
            app.Stop();
        }
        const u32 frame_limit = m8_long_run ? 30000u : m8_mode ? 1600u : 900u;
        if ((feature && feature->_pass._done) || frame > frame_limit)
        {
            failed = !feature || feature->_pass._failed || frame > frame_limit;
            app.Stop();
        }
    };
    app.Run();
    CheckValidationMessages();
    std::cout << "D3D12 errors=" << s_gpu_error_count << '\n';
    failed |= s_gpu_error_count != 0u;
    std::ofstream status(std::filesystem::path(argv[2]) / "validation.txt");
    status << "D3D12_debug_layer=enabled\nERROR_CORRUPTION=" << s_gpu_error_count
           << "\nfailed=" << failed << "\n";
    status.close();
    if (feature) feature->SetActive(false);
    if (scene_feature) scene_feature->SetActive(false);
    if (transparent_feature) transparent_feature->RenderFeature::SetActive(false);
    if (cloud_feature) cloud_feature->RenderFeature::SetActive(false);
    if (rtgi_feature) rtgi_feature->RenderFeature::SetActive(false);
    if (m8_feature) m8_feature->RenderFeature::SetActive(false);
    app._after_render = {};
    m8_feature.reset();
    rtgi_feature.reset();
    cloud_feature.reset();
    transparent_feature.reset();
    scene_feature.reset();
    bright_material.reset();
    feature.reset(); scene.reset(); pipeline.reset();
    RenderPipeline::Register(nullptr);
    Camera::sCurrent = Camera::sScene = Camera::sMain = nullptr;
    s_debug_queue = nullptr;
    app.Finalize();
    return failed ? 1 : 0;
}
