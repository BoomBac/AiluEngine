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
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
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
                               const Vector3f &camera_position = Vector3f::kZero, u16 width = 64u, u16 height = 64u)
        {
            _color = RenderTexture::Create(width, height, "VFX raw HDR output", ERenderTargetFormat::kRGBAFloat, false, true, false);
            _device_depth = RenderTexture::Create(width, height, "VFX hardware depth", ERenderTargetFormat::kShadowMap, false, true, false);
            _scene_depth = RenderTexture::Create(width, height, "VFX opaque depth copy", ERenderTargetFormat::kRFloat, false, true, false);
            Require(_color != nullptr && _device_depth != nullptr && _scene_depth != nullptr, "synthetic VFX graph textures could not be allocated");
            _camera.OutputSize(width, height);
            _camera.Type(camera_type);
            if (camera_type == ECameraType::kOrthographic) _camera.Size(4.0f);
            _camera.Position(camera_position);
            _camera.LookTo(Vector3f(0.0f, 0.0f, 1.0f), Vector3f(0.0f, 1.0f, 0.0f));
            _camera.Near(0.1f);
            _camera.Far(100.0f);
            _camera.RecalculateMatrix(true);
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

    void CheckRender(VfxGpuRuntime &runtime, SceneFixture &fixture)
    {
        runtime.BeginFrame();
        fixture.Update(0.0f);
        runtime.PrepareScene(*fixture._scene);
        Require(runtime.GetDiagnostics()._submitted_dispatches == 0u, "same scene publication dispatched twice");
        RenderFixture first(20.0f, 0x101u), second(20.0f, 0x202u, true, ECameraType::kPerspective, Vector3f(0.25f, 0.0f, 0.0f));
        first.Record(runtime, *fixture._scene);
        second.Record(runtime, *fixture._scene);
        Require(first.Compile() && second.Compile(), "GPU view render graph did not compile");
        Require(first.Execute() && second.Execute(), "GPU view render graph did not execute");
        first.EndFrame();
        second.EndFrame();
        FlushReadbacks();
        auto read = runtime.LatestReadback();
        Require(read._args.size() == 5u && read._args[0] == 6u && read._args[1] == 16u &&
                read._args[2] == 0u && read._args[3] == 0u && read._args[4] == 0u, "actual GPU indexed indirect args incorrect");
        auto diag = runtime.GetDiagnostics();
        Require(diag._submitted_indirect_commands == 2u && diag._submitted_dispatches == 4u && diag._pool_count == 1u,
                "GPU simulation duplicated or view draw omitted");
        auto a = first.Capture("gpu-view-first");
        auto b = second.Capture("gpu-view-second");
        const auto center_a = ReadPixel(*a, 32u, 32u);
        Require(center_a._r >= 0.8f, "GPU indirect draw did not modify first view HDR pixels");
        f32 first_x = 0.0f, second_x = 0.0f;
        u32 count_a = 0, count_b = 0;
        for (u32 y = 0; y < 64u; ++y)
            for (u32 x = 0; x < 64u; ++x)
            {
                if (ReadPixel(*a, x, y)._r > 0.4f) { first_x += static_cast<f32>(x); ++count_a; }
                if (ReadPixel(*b, x, y)._r > 0.4f) { second_x += static_cast<f32>(x); ++count_b; }
            }
        Require(count_a > 8u && count_b > 8u && std::abs(first_x / count_a - second_x / count_b) > 2.0f,
                "two actual GPU views did not render distinct footprints from same simulation");
        // Cull away all slots in a third view, preserving the scene state.
        RenderFixture culled_view(20.0f, 0x303u, true, ECameraType::kPerspective, Vector3f(100.0f, 0.0f, 0.0f));
        culled_view.Record(runtime, *fixture._scene);
        Require(culled_view.Compile() && culled_view.Execute(), "zero-visible GPU view graph failed");
        culled_view.EndFrame();
        FlushReadbacks();
        read = runtime.LatestReadback();
        Require(read._args.size() == 5u && read._args[0] == 6u && read._args[1] == 0u, "GPU view culling failed to generate zero args");
        auto image = culled_view.Capture("gpu-view-zero-visible");
        Require(Near(ReadPixel(*image, 32u, 32u)._r, 0.2f), "zero instances changed HDR background");
        const auto bytes = runtime.GetDiagnostics()._logical_pool_bytes;
        runtime.BeginFrame();
        // Same view identity, changed viewport extent: reuse private visible/args storage but reconstruct camera/targets.
        RenderFixture resized(20.0f, 0x101u, true, ECameraType::kPerspective, Vector3f::kZero, 96u, 72u);
        resized.Record(runtime, *fixture._scene);
        Require(resized.Compile() && resized.Execute(), "resized same-ID GPU view graph failed");
        resized.EndFrame();
        FlushReadbacks();
        read = runtime.LatestReadback();
        Require(read._args.size() == 5u && read._args[1] == 16u && runtime.GetDiagnostics()._submitted_dispatches == 2u &&
                runtime.GetDiagnostics()._logical_pool_bytes == bytes, "viewport resize rebuilt the pool or damaged visible args");
        auto resized_image = resized.Capture("gpu-view-resized");
        Require(resized_image->_width == 96u && resized_image->_height == 72u && ReadPixel(*resized_image, 48u, 36u)._r >= 0.8f,
                "resized same-ID GPU view lost visible HDR particles");
    }

    void RunGpuCases(NativeMessageState &messages, std::unique_ptr<D3DMessageProbe> &probe, const fs::path &report)
    {
        auto &graphics = GraphicsContext::Get();
        FinishGpuFrame();
        probe = std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics), messages, report);
        VfxGpuRuntime runtime;
        runtime.SetReadbackEnabled(true);
        {
            auto empty = MakeRef<SceneManagement::Scene>("Empty GPU VFX scene", false);
            runtime.BeginFrame();
            runtime.PrepareScene(*empty);
            Require(runtime.GetDiagnostics()._submitted_dispatches == 0u && runtime.GetDiagnostics()._logical_pool_bytes == 0u,
                    "empty GPU scene allocates or dispatches");
        }
        {
            SceneFixture fixture("GpuFull16", Effect(16u, 17u), false);
            fixture.Update(0.0f);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            const auto initial = VerifyPool(runtime, 16u, 16u, 16u, 0u, 1u, "full16");
            Require(runtime.GetDiagnostics()._submitted_dispatches != 0u, "GPU init/update dispatches missing");
            CheckRender(runtime, fixture);
            fixture.Control(ECS::EVfxPlaybackAction::kPause);
            runtime.BeginFrame();
            fixture.Update(1.0f / 60.0f);
            runtime.PrepareScene(*fixture._scene);
            Require(runtime.GetDiagnostics()._submitted_dispatches == 0u, "paused scene performed simulation dispatches");
            fixture.Control(ECS::EVfxPlaybackAction::kResume);
            fixture.Update(1.0f / 60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            const auto next = VerifyPool(runtime, 16u, 16u, 16u, 0u, 1u, "resume16");
            Require(Near(ParticleState(next, next._alive[0])._age, 1.0f / 60.0f, 1.0e-6f),
                    "GPU update did not advance fixed-step age once");
            fixture.Control(ECS::EVfxPlaybackAction::kRestart);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            const auto restarted = VerifyPool(runtime, 16u, 16u, 16u, 0u, 1u, "restart16");
            Require(restarted._epoch != initial._epoch && ParticleState(restarted, restarted._alive[0])._age == 0.0f,
                    "restart reused old generation or age");
            fixture.Control(ECS::EVfxPlaybackAction::kStopAndClear);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            Require(runtime.GetDiagnostics()._pool_count == 0u, "stop-and-clear left an active GPU pool");
        }
        {
            SceneFixture fixture("GpuBurst10000", Effect(65536u, 10000u), false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 65536u, 4096u, 4096u, 0u, 5904u, "burst10000");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
            Require(runtime.GetDiagnostics()._pool_count == 0u, "explicit release did not retire GPU scene pool");
        }
        {
            auto short_lived = Effect(256u, 256u, 0.003f, 0.005f);
            SceneFixture fixture("GpuShortLived", short_lived, false);
            fixture.Update(1.0f / 60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 256u, 0u, 256u, 256u, 0u, "spawn-compact-dead");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        }
        {
            auto loop = Effect(16u, 16u, 0.025f);
            loop._emitters.front()._duration = 0.055f;
            loop._emitters.front()._loop = true;
            SceneFixture fixture("GpuLoopReuse", loop, false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            auto initial = VerifyPool(runtime, 16u, 16u, 16u, 0u, 0u, "loop-first-burst");
            for (u32 i=0u; i<2u; ++i)
                fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16u, 0u, 16u, 16u, 0u, "loop-all-dead");
            for (u32 i=0u; i<2u; ++i)
                fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            auto reused = VerifyPool(runtime, 16u, 16u, 32u, 16u, 0u, "loop-full-reuse");
            Require(initial._epoch == reused._epoch, "loop allocated a new generation instead of reusing free slots");
            for (u32 i=0u; i<16u; ++i)
                Require(ParticleState(reused, reused._alive[i])._serial_lo >= 16u, "old generation particle survived loop reuse");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        }
        {
            auto drain = Effect(16u, 1u, 0.025f);
            drain._emitters.front()._emission._rate = 0.0f;
            SceneFixture fixture("GpuDrain", drain, false);
            fixture.Update(0.0f);
            fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16u, 1u, 1u, 0u, 0u, "drain-before");
            fixture.Control(ECS::EVfxPlaybackAction::kStopEmitting);
            fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16u, 0u, 1u, 1u, 0u, "drain-native-zero");
            // Particle is actually dead while conservative timeline still owns the pool.
            Require(runtime.GetDiagnostics()._pool_count==1u, "drain retired pool before actual GPU death readback");
            fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            Require(runtime.GetDiagnostics()._pool_count==0u, "completed drain did not retire GPU pool");
        }
        {
            auto zero = Effect(16u, 1u);
            zero._emitters.front()._emission._bursts.clear();
            SceneFixture fixture("GpuZeroSpawn", zero, false);
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16u, 0u, 0u, 0u, 0u, "zero-spawn");
            RenderFixture view(20.0f,0x404u);
            view.Record(runtime,*fixture._scene);
            Require(view.Compile() && view.Execute(), "zero-spawn view graph failed");
            view.EndFrame();
            FlushReadbacks();
            const auto rb=runtime.LatestReadback();
            Require(rb._args.size()==5u && rb._args[0]==6u && rb._args[1]==0u, "zero-spawn view had nonzero indirect instances");
            auto captured=view.Capture("gpu-view-zero-spawn");
            Require(Near(ReadPixel(*captured,32u,32u)._r,0.2f), "zero-spawn view modified HDR output");
            // Deliberate omission of ReleaseSceneGpuVfx: exercise the weak Scene lifetime token path.
            std::weak_ptr<SceneManagement::Scene> weak_scene = fixture._scene;
            fixture._scene.reset();
            Require(weak_scene.expired(), "GPU runtime retained a strong scene owner");
            runtime.BeginFrame();
            Require(runtime.GetDiagnostics()._pool_count==0u && runtime.GetDiagnostics()._logical_pool_bytes==0u,
                    "dead-scene weak token did not retire GPU pool");
        }
        {
            auto movement = Effect(16u, 1u, 20.0f);
            auto &emitter = movement._emitters.front();
            emitter._initialize._speed = {0.4f, 0.4f};
            emitter._initialize._direction = Vector3f(1.0f, 0.0f, 0.0f);
            emitter._update._acceleration = Vector3f(0.025f, 0.0f, 0.0f);
            emitter._update._drag = 0.02f;
            emitter._update._angular_velocity_degrees = 5.0f;
            SceneFixture fixture("GpuMotion10s", movement, false);
            auto cpu_desc = MakeRef<VfxEffectDesc>(movement);
            cpu_desc->_emitters.front()._backend = EVfxBackend::kCpu;
            VfxInstance reference(cpu_desc);
            Require(reference.IsValid() && reference.Play(), "deterministic CPU movement reference failed");
            auto &registry = fixture._scene->GetRegister();
            const auto matrix = registry.GetComponent<ECS::TransformComponent>(fixture._entity)->GetWorldMatrix();
            Require(reference.Advance(0.0f, matrix), "CPU initial boundary failed");
            fixture.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            VerifyPool(runtime, 16u, 1u, 1u, 0u, 0u, "motion-start");
            // Batch eight fixed owner ticks per GPU submission, rather than waiting for 600 frames.
            runtime.SetReadbackEnabled(false);
            for (u32 batch = 0u; batch < 75u; ++batch)
            {
                for (u32 tick = 0u; tick < 8u; ++tick)
                {
                    Require(reference.Advance(1.0f / 60.0f, matrix), "CPU movement step failed");
                    fixture.Update(1.0f / 60.0f);
                }
                runtime.BeginFrame();
                runtime.SetReadbackEnabled(batch == 74u);
                runtime.PrepareScene(*fixture._scene);
                FinishGpuFrame();
            }
            auto actual = VerifyPool(runtime, 16u, 1u, 1u, 0u, 0u, "motion-10s");
            auto gpu = ParticleState(actual, actual._alive[0]);
            Vector<VfxParticleSample> cpu;
            reference.CopySamples(cpu);
            Require(cpu.size() == 1u && Near(cpu[0]._age, 10.0f, 0.002f) && Near(gpu._age, cpu[0]._age, 0.002f),
                    "GPU/CPU deterministic 10-second ages did not match");
            f32 error_position = 0.0f, error_velocity = 0.0f;
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                error_position += std::pow(gpu._position[axis] - cpu[0]._position[axis], 2.0f);
                error_velocity += std::pow(gpu._velocity[axis] - cpu[0]._velocity[axis], 2.0f);
            }
            error_position = std::sqrt(error_position);
            error_velocity = std::sqrt(error_velocity);
            WriteText(s_output_root / "motion-error.json", std::format("{{\"position_metres\":{},\"velocity_metres_per_second\":{}}}",
                                                                      error_position, error_velocity));
            Require(error_position <= 0.01f && error_velocity <= 0.001f, "deterministic CPU/GPU motion error exceeds M1 tolerance");
            runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        }
        {
            auto seeded = Effect(16u, 1u);
            seeded._emitters.front()._initialize._shape._type = EVfxShape::kBox;
            seeded._emitters.front()._initialize._shape._size = Vector3f(1.0f,1.0f,1.0f);
            SceneFixture preview("GpuPreview", seeded, true);
            preview.Update(0.0f);
            preview.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*preview._scene);
            const auto original = VerifyPool(runtime, 16u, 1u, 1u, 0u, 0u, "preview-zero-burst");
            auto &registry = preview._scene->GetRegister();
            const auto guid = registry.GetComponent<ECS::VfxComponent>(preview._entity)->_asset_guid;
            auto asset = AssetSystem::Get().LoadSnapshot<VfxAsset>(guid);
            String error;
            Require(asset && preview._system->BindPreview(registry, preview._entity, asset, 1u, 2u, VfxSimulationConfig{}, true, 4321u, error),
                    "preview seed rebind failed: " + error);
            preview.Update(0.0f);
            preview.Update(0.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*preview._scene);
            const auto changed = VerifyPool(runtime, 16u, 1u, 1u, 0u, 0u, "preview-changed-seed");
            const auto p0 = ParticleState(original, original._alive[0]);
            const auto p1 = ParticleState(changed, changed._alive[0]);
            Require(original._epoch!=changed._epoch && p0._seed!=p1._seed && p1._serial_lo==0u &&
                    (std::abs(p0._position[0]-p1._position[0])+std::abs(p0._position[1]-p1._position[1])+std::abs(p0._position[2]-p1._position[2]))>1e-4f,
                    "changed preview seed reused old random samples or generation");
            runtime.ReleaseSceneGpuVfx(preview._scene->ID());
        }
        FlushReadbacks();
        Require(runtime.GetDiagnostics()._pool_count == 0u, "GPU pool remained after explicit release");
    }
}// namespace
int wmain(int argc, wchar_t **argv)
{
    TestLogScope log_scope;
    Application app;
    bool app_initialized = false;
    NativeMessageState native_messages;
    std::unique_ptr<D3DMessageProbe> native_probe;
    try
    {
        Require(argc == 3 || argc == 4, "usage: VfxGpuRenderSmoke <fresh-output-directory> <engine-res-root> [M1-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxGpuRenderSmoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuRenderSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuRenderSmoke requires a fresh artifact directory");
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
            const fs::path m1_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m1");
            const fs::path m2_root=fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m2");
            const auto rel=seed.lexically_relative(m1_root);
            const auto rel2=seed.lexically_relative(m2_root);
            const auto rel3=seed.lexically_relative(fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m3"));
            const auto rel4=seed.lexically_relative(fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m4"));
            const auto under=[](const fs::path &p){return !p.empty()&&!p.is_absolute()&&*p.begin()!=L"..";};
            Require((under(rel)||under(rel2)||under(rel3)||under(rel4))&&fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing M1/M2/M3/M4 artifact source");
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
        const fs::path report_path = output / L"VfxGpuRenderSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(
            R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"native_transport":"{}",)json"
            R"json("native_messages":{},"native_errors":0,"captures":{},"actual_gpu_readback":true,)json"
            R"json("alive_free_partition":true,"capacity16_256_65536":true,"burst10000":true,"same_tick_death_compact":true,)json"
            R"json("pause_resume_restart_clear":true,"empty_scene_no_pool_or_dispatch":true,"preview_zero_dt":true,)json"
            R"json("two_views_same_scene_indirect_draw":true,"zero_visible_args":true,"deterministic_motion_10s":true,)json"
            R"json("full_death_slot_reuse":true,"stop_emitting_drain_native_zero":true,"zero_spawn":true,"changed_preview_seed":true,)json"
            R"json("same_id_resize":true,"scene_weak_token_release":true,"timing":"NOT_MEASURED",)json"
            R"json("full_render_pipeline_or_visual_acceptance":"NOT_COVERED"}})json",
            native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuRenderSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuRenderSmoke FAIL: " << error.what() << '\n';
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
