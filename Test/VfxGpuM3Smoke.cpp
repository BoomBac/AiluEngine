#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "FrameResourceValidation.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Color.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Ext/stb/stb_image_write.h"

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
#include "Render/Vfx/VfxGpuAbi.h"
#include "Render/Vfx/VfxRenderPass.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Scene/WindField.h"
#include <bit>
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

    Ref<const ImageCaptureCpuImage> Readback(RenderTexture *texture, StringView label)
    {
        Require(texture != nullptr, "cannot capture null VFX output");
        std::mutex image_mutex;
        Ref<const ImageCaptureCpuImage> image;
        ImageCaptureSequenceDesc sequence;
        sequence._output_directory = (s_output_root / "memory-only-captures").wstring();
        sequence._memory_sink = [&](Ref<const ImageCaptureCpuImage> captured, u64)
        {
            std::lock_guard lock(image_mutex);
            image = std::move(captured);
        };
        const ImageCaptureSessionId session = ImageCaptureService::BeginSequence(sequence);
        Require(session != 0u, "memory image capture session creation failed");
        ImageCaptureTextureDesc source;
        source._debug_name = String(label);
        source._all_sub_resources = false;
        source._mip_level = 0u;
        source._array_slice = 0u;
        source._has_explicit_restore_state = true;
        source._restore_state = EResourceState::kRenderTarget;
        auto command = CommandBufferPool::Get("VFX Render Smoke Readback");
        Require(ImageCaptureService::TryCapture(session, *command, texture, source), "VFX readback request was rejected");
        GraphicsContext::Get().ExecuteCommandBuffer(command);
        CommandBufferPool::Release(command);
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            ImageCaptureService::Tick();
            {
                std::lock_guard lock(image_mutex);
                if (image != nullptr) break;
            }
            const ImageCaptureStatus status = ImageCaptureService::GetStatus(session);
            Require(status._state != EImageCaptureState::kFailed && status._state != EImageCaptureState::kCancelled && status._error.empty(),
                    "VFX GPU readback failed");
            Require(std::chrono::steady_clock::now() < deadline, "VFX GPU readback timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ImageCaptureService::ReleaseMemorySession(session);
        std::lock_guard lock(image_mutex);
        Require(image != nullptr && image->_sub_resources.size() == 1u, "VFX readback requires one mip and slice");
        const auto &subresource = image->_sub_resources.front();
        const fs::path capture_path = s_output_root / "captures" / (String(label) + ".rgba32f");
        fs::create_directories(capture_path.parent_path());
        std::ofstream capture(capture_path, std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(subresource._data), static_cast<std::streamsize>(subresource._data_size));
        Require(capture.good(), "raw HDR capture file could not be saved");
        std::ofstream metadata(s_output_root / "captures" / (String(label) + ".json"), std::ios::binary | std::ios::trunc);
        metadata << std::format("{{\"selector\":\"{}\",\"width\":{},\"height\":{},\"format\":\"RGBA32F-linear\",\"row_pitch\":{},\"bytes\":{}}}\n", label,
                                subresource._width, subresource._height, subresource._row_pitch, subresource._data_size);
        Require(metadata.good(), "raw HDR capture metadata could not be saved");
        String png_error;
        PngCaptureEncoder png_encoder;
        Require(png_encoder.Encode(*image, (s_output_root / "captures" / (String(label) + ".png")).wstring(), png_error),
                "VFX PNG preview encoding failed: " + png_error);
        ++s_capture_count;
        return image;
    }

    Pixel ReadPixel(const ImageCaptureCpuImage &image, u32 x, u32 y)
    {
        Require(x < image._width && y < image._height && image._sub_resources.size() == 1u, "capture pixel coordinate is invalid");
        const auto &source = image._sub_resources.front();
        Require(image._format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && source._row_pitch >= (x + 1u) * sizeof(Pixel),
                "raw HDR oracle requires an RGBA32F target");
        Pixel pixel;
        std::memcpy(&pixel, source._data + static_cast<u64>(y) * source._row_pitch + x * sizeof(Pixel), sizeof(Pixel));
        return pixel;
    }

    bool Near(f32 actual, f32 expected, f32 epsilon = 0.035f) { return std::isfinite(actual) && std::abs(actual - expected) <= epsilon; }

    f32 DeviceDepthForEyeDepth(f32 eye_depth, f32 near_plane, f32 far_plane)
    {
#if defined(_REVERSED_Z)
        return near_plane * (far_plane - eye_depth) / (eye_depth * (far_plane - near_plane));
#else
        return far_plane * (eye_depth - near_plane) / (eye_depth * (far_plane - near_plane));
#endif
    }

    class RenderFixture final
    {
    public:
        explicit RenderFixture(f32 opaque_eye_depth, u64 view_id = 1u, bool include_scene_depth = true, ECameraType camera_type = ECameraType::kPerspective,
                               const Vector3f &camera_position = Vector3f::kZero, u16 width = 64u, u16 height = 64u, const Vector3f &look = Vector3f(0.0f,0.0f,1.0f))
        {
            _color = RenderTexture::Create(width, height, "VFX raw HDR output", ERenderTargetFormat::kRGBAFloat, false, true, false);
            _device_depth = RenderTexture::Create(width, height, "VFX hardware depth", ERenderTargetFormat::kShadowMap, false, true, false);
            _scene_depth = RenderTexture::Create(width, height, "VFX opaque depth copy", ERenderTargetFormat::kRFloat, false, true, false);
            Require(_color != nullptr && _device_depth != nullptr && _scene_depth != nullptr, "synthetic VFX graph textures could not be allocated");
            _camera.OutputSize(width, height);
            _camera.Type(camera_type);
            if (camera_type == ECameraType::kOrthographic) _camera.Size(4.0f);
            _camera.Position(camera_position);
            // RecalculateMatrix derives basis from rotation; LookTo alone would be reset to +Z.
            _camera.Rotation(Math::Quaternion::AngleAxis(look.z < 0.0f ? 180.0f : 0.0f, Vector3f::kUp));
            _camera.Near(0.1f);
            _camera.Far(100.0f);
            _camera.RecalculateMatrix(true);
            Require(_camera.Forward().z*look.z>0.99f,"fixture view direction was not retained");
            _camera_buffer = std::static_pointer_cast<ConstantBuffer>(ConstBufferPool::Acquire(sizeof(CBufferPerCameraData))->SharedFromThis());
            auto *camera_data = ConstantBuffer::As<CBufferPerCameraData>(_camera_buffer.get());
            *camera_data = {};
            camera_data->_MatrixV = _camera.GetView();
            camera_data->_MatrixP = _camera.GetProj();
            camera_data->_MatrixVP = _camera.GetViewProjJittered();
            camera_data->_MatrixVP_NoJitter = _camera.GetViewProjNoJitter();
            camera_data->_MatrixIVP = MatrixInverse(camera_data->_MatrixVP);
            camera_data->_MatrixVP_Pre = _camera.GetPrevViewProj();
            camera_data->_CameraPos = _camera.Position();
            camera_data->_ScreenParams = Vector4f(1.0f / width, 1.0f / height, width, height);
            Camera::CalculateZBUfferAndProjParams(_camera, camera_data->_ZBufferParams, camera_data->_ProjectionParams);
            camera_data->_pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            camera_data->_pre_exposure = 1.0f;
            _color_handle = _graph.Import(_color.get());
            _depth_handle = _graph.Import(_device_depth.get());
            if (include_scene_depth) _scene_depth_handle = _graph.Import(_scene_depth.get());
            _context._view._view_id = view_id;
            _context._view._source_camera_id = _camera.RuntimeId();
            _context._view._width = width;
            _context._view._height = height;
            _context._view._camera = &_camera;
            _context._view._p_per_camera_cbuf = _camera_buffer.get();
            _context._view._config._purpose = ERenderPurpose::kCamera;
            _context._view._config._path = ERenderPath::kDeferred;
            _context._view._config._is_perspective = camera_type == ECameraType::kPerspective;
            _context._view._pre_exposure = 1.0f;
            _context._rg_handles._color_target = _color_handle;
            _context._rg_handles._depth_target = _depth_handle;
            _context._rg_handles._depth_tex = _scene_depth_handle;
            const f32 device_depth = DeviceDepthForEyeDepth(opaque_eye_depth, _camera.Near(), _camera.Far());
            _graph.AddPass(
                    "Vfx Render Smoke Inputs", RDG::PassDesc(),
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        _context._rg_handles._color_target = builder.Write(_context._rg_handles._color_target, EResourceUsage::kWriteRTV);
                        _context._rg_handles._depth_target = builder.Write(_context._rg_handles._depth_target, EResourceUsage::kDSV);
                        if (_context._rg_handles._depth_tex.IsValid())
                            _context._rg_handles._depth_tex = builder.Write(_context._rg_handles._depth_tex, EResourceUsage::kWriteRTV);
                    },
                    [color = _color, depth = _device_depth, scene_depth = _scene_depth, device_depth,
                     include_scene_depth](RDG::RenderGraph &, CommandBuffer *command, const RenderPassContext &)
                    {
                        command->SetRenderTarget(color.get(), depth.get());
                        command->ClearRenderTarget(Color(0.2f, 0.4f, 0.6f, 1.0f), kZFar, 0u);
                        if (include_scene_depth)
                        {
                            command->SetRenderTarget(scene_depth.get());
                            command->ClearRenderTarget(Color(device_depth, device_depth, device_depth, 1.0f));
                        }
                    });
        }

        void Record(VfxGpuRuntime &runtime, SceneManagement::Scene &scene)
        {
            _context._scene_data._scene = &scene;
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _camera_buffer.get());
            runtime.RecordView(_graph, _context);
        }
        void RecordCpu(VfxRenderPass &pass, const Ref<const VfxCpuRenderSnapshot> &snapshot)
        {
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _camera_buffer.get());
            pass.Record(_graph,_context,Vector<Ref<const VfxCpuRenderSnapshot>>{snapshot});
        }
        bool Compile() { return _graph.Compile(); }
        bool Execute() { return _graph.Execute(GraphicsContext::Get(), _context); }
        void EndFrame() { _graph.EndFrame(); }
        Ref<const ImageCaptureCpuImage> Capture(StringView name) const { return Readback(_color.get(), name); }
        const RenderPassContext &Context() const { return _context; }
        RenderTexture *ColorTarget() const { return _color.get(); }
        std::weak_ptr<RenderTexture> ColorOwner() const { return _color; }

    private:
        Ref<RenderTexture> _color;
        Ref<RenderTexture> _device_depth;
        Ref<RenderTexture> _scene_depth;
        Camera _camera{1.0f, 0.1f, 100.0f};
        Ref<ConstantBuffer> _camera_buffer;
        RenderPassContext _context;
        RDG::RenderGraph _graph;
        RDG::RGHandle _color_handle;
        RDG::RGHandle _depth_handle;
        RDG::RGHandle _scene_depth_handle;
    };


    // Each case uses actual VfxAsset + Scene/VfxSystem producer, not a fabricated CPU particle packet.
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

    void SetTransform(SceneFixture &fixture,const Vector3f &position)
    {
        auto &registry=fixture._scene->GetRegister();
        registry.GetComponent<ECS::TransformComponent>(fixture._entity)->SetLocalPosition(position);
        registry.ExecutePhase(ECS::ESystemPhase::kTransform,0.0f);
    }

    VfxGpuRuntime::Readback CheckSortedView(VfxGpuRuntime &runtime,SceneFixture &fixture,const VfxGpuRuntime::Readback &pool,
                                           bool opposite,const VfxEffectDesc &effect)
    {
        const Vector3f direction=opposite?Vector3f(0.0f,0.0f,-1.0f):Vector3f(0.0f,0.0f,1.0f);
        const Vector3f position=opposite?Vector3f(0.0f,0.0f,8.0f):Vector3f::kZero;
        RenderFixture view(20.0f,opposite?0x720u:0x710u,true,ECameraType::kOrthographic,position,64u,64u,direction);
        runtime.BeginFrame();
        view.Record(runtime,*fixture._scene);
        Require(view.Compile() && view.Execute(),"sorted real GPU view graph failed");
        view.EndFrame();FlushReadbacks();
        auto rb=runtime.LatestReadback();
        Require(rb._args.size()==5u && rb._args[0]==6u && rb._args[1]==5u && rb._sorted_records.size()==32u,
                std::format("sort readback count mismatch: argsWords={} instances={} recordsWords={}",rb._args.size(),rb._args.size()>1u?rb._args[1]:0u,rb._sorted_records.size()));
        Vector<u32> expected=opposite?Vector<u32>{0,1,3,2,4}:Vector<u32>{2,4,3,0,1};
        Vector<u8> used(7,0u);
        Vector4f expected_rgb(0.2f,0.4f,0.6f,1.0f);
        f32 previous_depth=1000.0f;
        std::ofstream json(s_output_root/(opposite?"sort-opposite.csv":"sort-forward.csv"));
        json<<"depth,serial_hi,serial_lo,slot\n";
        for(u32 i=0u;i<8u;++i)
        {
            const f32 depth=std::bit_cast<f32>(rb._sorted_records[4u*i]);
            const u32 hi=rb._sorted_records[4u*i+1u],serial=rb._sorted_records[4u*i+2u],slot=rb._sorted_records[4u*i+3u];
            json<<std::format("{},{},{},{}\n",depth,hi,serial,slot);
            if(i>=5u)
            {
                Require(slot==0xffffffffu,"invalid padding entered visible sorted region");
                continue;
            }
            Require(slot<7u && !used[slot] && hi==0u && serial==expected[i] && depth<=previous_depth,
                    "GPU depth ordering or stable serial tie failed");
            previous_depth=depth;used[slot]=1u;
            const auto p=ParticleState(pool,slot);
            Require(p._serial_lo==serial && Near(depth,opposite?8.0f-p._position[2]:p._position[2],1e-5f),
                    "GPU sort record depth/identity detached from state");
            const auto gradient=EvaluateVfxGradient(effect._emitters.front()._update._color_over_lifetime,p._age/p._lifetime);
            const auto alpha=gradient.a*p._base_color[3];
            for(u32 axis=0u;axis<3u;++axis)
                expected_rgb[axis]=gradient[axis]*p._base_color[axis]*alpha+expected_rgb[axis]*(1.0f-alpha);
        }
        Require(runtime.GetDiagnostics()._submitted_indirect_commands==1u,"sorted view did not issue exactly one draw");
        auto image=view.Capture(opposite?"sorted-alpha-opposite":"sorted-alpha-forward");
        const auto actual=ReadPixel(*image,32u,32u);
        Require(Near(actual._r,expected_rgb.r,0.035f) && Near(actual._g,expected_rgb.g,0.035f) &&
                Near(actual._b,expected_rgb.b,0.035f),"actual sorted alpha compositing disagrees with GPU record order");
        return rb;
    }

    void TestSorting(VfxGpuRuntime &runtime)
    {
        auto effect=Effect(7u,2u);
        auto &e=effect._emitters.front();
        e._initialize._color=Vector4f(1.0f,1.0f,1.0f,0.6f);
        e._update._color_over_lifetime._keys={{0.0f,Vector4f(0,0,1,1)},{0.02f,Vector4f(0,1,0,1)},
                                             {0.05f,Vector4f(1,0,0,1)},{1.0f,Vector4f(1,0,0,1)}};
        e._emission._bursts.push_back({0.005f,1u});
        e._emission._bursts.push_back({0.02f,1u});
        e._emission._bursts.push_back({0.04f,1u});
        e._renderers.front()._blend=EVfxBlendMode::kAlpha;
        e._renderers.front()._sort=EVfxSortMode::kBackToFront;
        const auto schedule=[&](SceneFixture &fixture)
        {
            fixture.Update(0.0f);
            runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);FinishGpuFrame();
            for(f32 z:{5.0f,3.0f,5.0f})
            {
                SetTransform(fixture,Vector3f(0,0,z));
                fixture.Update(1.0f/60.0f);
                runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);FinishGpuFrame();
            }
        };
        {
            SceneFixture fixture("M3Sorted",effect,false);
            schedule(fixture);
            auto pool=VerifyPool(runtime,7u,5u,5u,0u,0u,"sort-pool");
            auto front=CheckSortedView(runtime,fixture,pool,false,effect);
            auto back=CheckSortedView(runtime,fixture,pool,true,effect);
            Require(front._epoch==back._epoch,"second sorting view changed scene pool generation");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        }
        {
            auto unsorted=effect;
            unsorted._emitters.front()._renderers.front()._sort=EVfxSortMode::kNone;
            SceneFixture fixture("M3Unsorted",unsorted,false);
            schedule(fixture);
            VerifyPool(runtime,7u,5u,5u,0u,0u,"unsorted-pool");
            RenderFixture view(20.0f,0x730u,true,ECameraType::kOrthographic);
            runtime.BeginFrame();
            view.Record(runtime,*fixture._scene);
            Require(view.Compile() && view.Execute(),"unsorted alpha graph failed");
            view.EndFrame();FlushReadbacks();
            Require(runtime.GetDiagnostics()._submitted_dispatches==2u &&
                    runtime.GetDiagnostics()._submitted_indirect_commands==1u,"unsorted alpha unnecessarily dispatched sort");
            auto image=view.Capture("unsorted-alpha");
            const Pixel p=ReadPixel(*image,32u,32u);
            Require(std::isfinite(p._r) && std::isfinite(p._g) && std::isfinite(p._b) &&
                    std::abs(p._r-.2f)+std::abs(p._g-.4f)+std::abs(p._b-.6f)>.1f,"unsorted alpha did not draw visible particles");
            // Atomic compaction order may coincidentally match one sort order; do not assert an artificial visual difference.
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        }
    }

    Ref<Mesh> MakeTwoSubmesh()
    {
        HeapVector<Vector3f,EMemoryTag::kResource> vertices={{-.5f,-.5f,0},{-.5f,.5f,0},{.5f,.5f,0},{.5f,-.5f,0},
                                                           {-.6f,-.4f,0},{.7f,-.3f,0},{.15f,.8f,0}};
        HeapVector<Vector2f,EMemoryTag::kResource> uvs={{0,1},{0,0},{1,0},{1,1},{0,1},{1,1},{.5f,0}};
        HeapVector<HeapVector<u32,EMemoryTag::kResource>,EMemoryTag::kResource> submeshes={{0,1,2,0,2,3},{4,5,6}};
        auto mesh=Mesh::CreateFromData("M3 GPU submesh geometry",std::move(vertices),{}, {},std::move(uvs),std::move(submeshes),
                                       AABB(Vector3f(-.6f,-.5f,0.0f),Vector3f(.7f,.8f,0.0f)),false);
        Require(mesh && mesh->SubmeshCount()==2u,"two-submesh fixture unavailable");
        return mesh;
    }

    void TestMesh(VfxGpuRuntime &runtime)
    {
        auto mesh=MakeTwoSubmesh();
        auto registered=AssetSystem::Get().Authoring().CreateAndSave("project://Meshes/M3GpuMesh.alasset",mesh);
        Require(registered._success && !registered._guid.IsEmpty(),"could not persist actual two-submesh asset");
        FinishGpuFrame();
        auto effect=Effect(16u,1u);
        auto &e=effect._emitters.front();
        e._initialize._size_x={.3f,.3f};e._initialize._size_y={.4f,.4f};
        e._initialize._color=Vector4f(.7f,.3f,.2f,.6f);
        e._initialize._rotation_degrees={15,15};
        VfxRendererDesc r;
        r._type=EVfxRendererType::kMesh;
        r._blend=EVfxBlendMode::kAdditive;
        r._sort=EVfxSortMode::kNone;
        r._mesh_guid=registered._guid;
        r._mesh_submesh=1u;
        r._mesh_scale=Vector3f(3.0f,2.0f,1.0f);
        r._mesh_rotation_degrees=Vector3f(0,0,30);
        e._renderers.push_back(r);
        SceneFixture fixture("M3MixedMesh",effect,false);
        fixture.Update(0.0f);
        runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);
        VerifyPool(runtime,16u,1u,1u,0u,0u,"mesh-billboard-pool");
        runtime.BeginFrame();
        RenderFixture gpu_view(20.0f,0x740u,true,ECameraType::kOrthographic);
        gpu_view.Record(runtime,*fixture._scene);
        Require(gpu_view.Compile() && gpu_view.Execute(),"mixed billboard+mesh view graph failed");gpu_view.EndFrame();FlushReadbacks();
        auto actual=runtime.LatestReadback();
        Require(actual._mesh_args.size()==5u && actual._mesh_args[0]==3u && actual._mesh_args[1]==1u &&
                actual._mesh_args[2]==0u && actual._mesh_args[3]==0u && actual._mesh_args[4]==0u &&
                actual._args.size()==5u && actual._args[0]==6u && actual._args[1]==1u,
                "mesh submesh #1 actual args should be 3 indices; billboard 6, both same visible particle");
        const auto diag=runtime.GetDiagnostics();
        Require(diag._submitted_indirect_commands==2u && diag._submitted_dispatches==3u && diag._pool_count==1u,
                "billboard and mesh failed to share one simulation pool/cull");
        auto gpu_image=gpu_view.Capture("m3-mixed-mesh-gpu");
        auto cpu_desc=MakeRef<VfxEffectDesc>(effect);cpu_desc->_emitters.front()._backend=EVfxBackend::kCpu;
        VfxInstance cpu(cpu_desc);
        const auto transform=fixture._scene->GetRegister().GetComponent<ECS::TransformComponent>(fixture._entity)->GetWorldMatrix();
        Require(cpu.IsValid() && cpu.Play() && cpu.Advance(0.0f,transform),"CPU mixed mesh reference failed");
        auto snapshot=BuildVfxRenderSnapshot(cpu,*cpu_desc,1u);
        Require(snapshot && snapshot->_emitters.size()==1u && snapshot->_emitters[0]._mesh_snapshots.size()==2u,"CPU mesh packet absent");
        snapshot->_emitters[0]._mesh_snapshots[1]=mesh;
        VfxRenderPass cpu_pass;
        RenderFixture cpu_view(20.0f,0x741u,true,ECameraType::kOrthographic);
        cpu_view.RecordCpu(cpu_pass,snapshot);
        Require(cpu_view.Compile() && cpu_view.Execute(),"CPU mixed mesh render reference failed");cpu_view.EndFrame();FlushReadbacks();
        auto cpu_image=cpu_view.Capture("m3-mixed-mesh-cpu");
        u32 union_pixels=0u,intersection=0u;f64 absolute=0.0;
        for(u32 y=0u;y<64u;++y)
            for(u32 x=0u;x<64u;++x)
            {
                auto a=ReadPixel(*cpu_image,x,y),b=ReadPixel(*gpu_image,x,y);
                const bool am=a._r>.25f,bm=b._r>.25f;
                union_pixels+=am||bm;intersection+=am&&bm;
                if(am||bm)
                    absolute+=std::abs(a._r-b._r)+std::abs(a._g-b._g)+std::abs(a._b-b._b);
            }
        const f64 iou=union_pixels?static_cast<f64>(intersection)/union_pixels:0.0,mae=union_pixels?absolute/(3.0*union_pixels):1000.0;
        WriteText(s_output_root/"mixed-mesh-comparison.json",std::format("{{\"iou\":{},\"roi_rgb_mae\":{},\"visible_pixels\":{}}}",iou,mae,union_pixels));
        Require(union_pixels>50u && iou>=0.90 && mae<=0.04,"GPU mesh submesh/rotation or mixed output differs from CPU");
        runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
    }

    void TestWindPlane(VfxGpuRuntime &runtime,bool turbulent,bool enabled)
    {
        const String label=enabled?(turbulent?"wind-turbulent-plane":"wind-constant-plane"):"wind-disabled-baseline";
        auto effect=Effect(16u,1u,4.0f);
        auto &e=effect._emitters.front();
        e._initialize._direction=Vector3f(0,-1,0);
        e._initialize._speed={2,2};
        e._update._gravity=Vector3f(0,-3,0);
        e._update._wind_strength=enabled?3.0f:0.0f;
        if(enabled)e._update._collision_plane=VfxPlaneCollisionDesc{-0.05f,0.5f};
        SceneFixture fixture(label,effect,false);
        auto &registry=fixture._scene->GetRegister();
        const auto wind_entity=fixture._scene->AddObject("Actual Scene Wind");
        auto &wind=registry.AddComponent<ECS::WindGlobalComponent>(wind_entity);
        wind._direction=Vector3f(1.0f,.15f,.3f);
        wind._speed=2.0f;
        wind._gust_strength=turbulent?.7f:0.0f;
        wind._gust_spatial_frequency=.8f;
        wind._turbulence=turbulent?.4f:0.0f;
        wind._cloud_speed_scale=99.0f;
        fixture._scene->PrepareForRender();
        const auto snapshot=fixture._scene->GetWindFieldSnapshot();
        Require(snapshot._has_global_wind && snapshot._cloud_speed_scale==99.0f,"native owner wind snapshot not populated");
        auto cpu_desc=MakeRef<VfxEffectDesc>(effect);cpu_desc->_emitters.front()._backend=EVfxBackend::kCpu;
        VfxInstance cpu(cpu_desc);
        const auto matrix=registry.GetComponent<ECS::TransformComponent>(fixture._entity)->GetWorldMatrix();
        cpu.SetWindSnapshot(snapshot);
        Require(cpu.IsValid() && cpu.Play() && cpu.Advance(0.0f,matrix),"CPU wind fixture initialization failed");
        fixture.Update(0.0f);
        runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);
        VerifyPool(runtime,16u,1u,1u,0u,0u,label+"-initial");
        for(u32 batch=0u;batch<10u;++batch)
        {
            for(u32 step=0u;step<6u;++step)
            {
                cpu.SetWindSnapshot(fixture._scene->GetWindFieldSnapshot());
                Require(cpu.Advance(1.0f/60.0f,matrix),"CPU wind/plane advance failed");
                fixture.Update(1.0f/60.0f);
            }
            runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);FinishGpuFrame();
        }
        auto rb=VerifyPool(runtime,16u,1u,1u,0u,0u,label+"-60ticks");
        auto p=ParticleState(rb,rb._alive[0]);
        Vector<VfxParticleSample> reference;cpu.CopySamples(reference);
        Require(reference.size()==1u && Near(p._age,1.0f,1e-4f),"completed native wind time incorrect");
        f64 position_error=0.0,velocity_error=0.0;
        for(u32 axis=0u;axis<3u;++axis)
        {
            position_error+=std::pow(p._position[axis]-reference[0]._position[axis],2);
            velocity_error+=std::pow(p._velocity[axis]-reference[0]._velocity[axis],2);
        }
        position_error=std::sqrt(position_error);velocity_error=std::sqrt(velocity_error);
        WriteText(s_output_root/(label+"-comparison.json"),std::format("{{\"fixed_ticks\":60,\"position_error_m\":{},\"velocity_error_mps\":{},"
                  "\"gpu_position\":[{},{},{}],\"snapshot_static_phase\":{}}}",position_error,velocity_error,p._position[0],p._position[1],p._position[2],snapshot._cur_gust_phase));
        Require(position_error<=.001 && velocity_error<=.001,"CPU/GPU world wind/plane mismatch");
        if(enabled)
            Require(p._position[0]>.5f && p._position[1]>=-.05001f,"opt-in wind or plane did not affect particles");
        else
            Require(std::abs(p._position[0])<1e-6f && p._position[1]<-1.0f,"wind/plane affected disabled default route");
        runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
    }

    void TestMissingMedium(VfxGpuRuntime &runtime)
    {
        auto effect=Effect(16u,1u);
        auto &renderer=effect._emitters.front()._renderers.front();
        renderer._blend=EVfxBlendMode::kPremultiplied;
        renderer._apply_medium_fog=true;
        SceneFixture fixture("M3MissingMedium",effect,false);
        fixture.Update(0.0f);runtime.BeginFrame();runtime.PrepareScene(*fixture._scene);
        VerifyPool(runtime,16u,1u,1u,0u,0u,"medium-absence-pool");
        runtime.BeginFrame();
        RenderFixture view(20.0f,0x750u);
        view.Record(runtime,*fixture._scene);
        Require(view.Compile() && view.Execute(),"missing-medium graph failed");
        view.EndFrame();FlushReadbacks();
        const auto diag=runtime.GetDiagnostics();
        Require(diag._submitted_indirect_commands==0u && diag._rejected_emitters>0u,
                "opt-in medium fog silently drew via fallback with absent real medium resources");
        auto image=view.Capture("medium-missing-resources");
        Require(Near(ReadPixel(*image,32u,32u)._r,.2f),"unavailable medium modified background");
        runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
    }

    void RunGpuCases(NativeMessageState &messages,std::unique_ptr<D3DMessageProbe> &probe,const fs::path &report)
    {
        auto &graphics=GraphicsContext::Get();
        FinishGpuFrame();
        probe=std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext&>(graphics),messages,report);
        VfxGpuRuntime runtime;
        runtime.SetReadbackEnabled(true);
        TestSorting(runtime);
        TestMesh(runtime);
        TestWindPlane(runtime,false,true);
        TestWindPlane(runtime,true,true);
        TestWindPlane(runtime,true,false);
        TestMissingMedium(runtime);
        FlushReadbacks();
        Require(runtime.GetDiagnostics()._pool_count==0u,"M3 data smoke leaked active pool");
    }
} // namespace
int wmain(int argc, wchar_t **argv)
{
    TestLogScope log_scope;
    Application app;
    bool app_initialized = false;
    NativeMessageState native_messages;
    std::unique_ptr<D3DMessageProbe> native_probe;
    try
    {
        Require(argc == 3 || argc == 4, "usage: VfxGpuM3Smoke <fresh-output-directory> <engine-res-root> [M3-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxGpuM3Smoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuM3Smoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuM3Smoke requires a fresh artifact directory");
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
            const fs::path m3_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m3");
            const auto rel = seed.lexically_relative(m3_root);
            const auto rel4=seed.lexically_relative(fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m4"));
            Require(((!rel.empty() && !rel.is_absolute() && *rel.begin() != L"..")||(!rel4.empty()&&!rel4.is_absolute()&&*rel4.begin()!=L"..")) && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing M3/M4 artifact source");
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
        RunGpuCases(native_messages, native_probe, native_report);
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
        const fs::path report_path = output / L"VfxGpuM3Smoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(R"json({{"status":"PASS","backend":"DX12 GPU offscreen","native_errors":0,"native_messages":{},"captures":{},)json"
                              R"json("sort_stable_tie_two_views_and_padding":true,"sorted_alpha_pixels":true,"unsorted_alpha":true,)json"
                              R"json("mesh_submesh_and_billboard_shared_pool_cpu_hdr_comparison":true,"wind_plane_cpu_gpu":true,)json"
                              R"json("wind_default_disabled":true,"missing_medium_explicit_rejection":true,"valid_medium_visual":"NOT_RUN","timing":"NOT_MEASURED"}})json",
                              native_message_count,s_capture_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuM3Smoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuM3Smoke FAIL: " << error.what() << '\n';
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
