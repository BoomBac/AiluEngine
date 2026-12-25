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
#include <map>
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

    struct SparseCheckpoint
    {
        VfxGpuRuntime::Readback _state;
        Vector<u32> _first_args,_second_args;
        VfxGpuRuntime::Diagnostics _diagnostics;
    };
    struct SparseResult
    {
        Vector<SparseCheckpoint> _checkpoints;
        Ref<const ImageCaptureCpuImage> _first_image,_second_image;
    };

    using StableStates=std::map<u64,GpuParticleState>;
    StableStates BuildStates(const VfxGpuRuntime::Readback &read)
    {
        StableStates out;
        for (u32 i=0;i<read._counts[0];++i)
        {
            auto particle=ParticleState(read,read._alive[i]);
            const u64 key=static_cast<u64>(particle._serial_lo)|(static_cast<u64>(particle._serial_hi)<<32u);
            Require(out.emplace(key,particle).second,"sparse duplicate stable particle ID");
        }
        return out;
    }

    void VerifyResult(const SparseCheckpoint &a,const SparseCheckpoint &b)
    {
        Require(a._state._counts==b._state._counts,"sparse changed native count/serial/death accounting");
        Require(a._first_args==b._first_args && a._second_args==b._second_args,"sparse changed native indirect draw arguments");
        const auto baseline=BuildStates(a._state), candidate=BuildStates(b._state);
        Require(baseline.size()==candidate.size(),"sparse changed alive state count");
        for (const auto &[id,old]:baseline)
        {
            const auto found=candidate.find(id);
            Require(found!=candidate.end(),"sparse changed stable alive particle identity");
            const auto &actual=found->second;
            Require(old._seed==actual._seed && old._age==actual._age && old._lifetime==actual._lifetime &&
                    old._rotation==actual._rotation && old._angular_velocity==actual._angular_velocity,
                    "sparse changed age/seed/lifetime/rotation");
            for (u32 axis=0;axis<3;++axis)
                Require(std::abs(old._position[axis]-actual._position[axis])<=1e-6f &&
                        std::abs(old._velocity[axis]-actual._velocity[axis])<=1e-6f,
                        "sparse changed position or velocity");
            for (u32 axis=0;axis<2;++axis)
                Require(old._base_size[axis]==actual._base_size[axis],"sparse changed particle size");
            for (u32 axis=0;axis<4;++axis)
                Require(old._base_color[axis]==actual._base_color[axis],"sparse changed particle color");
        }
        Require(a._diagnostics._submitted_dispatches==b._diagnostics._submitted_dispatches &&
                a._diagnostics._submitted_indirect_dispatches==0u && b._diagnostics._submitted_indirect_dispatches>=2u &&
                b._diagnostics._submitted_direct_groups<a._diagnostics._submitted_direct_groups,
                "sparse path did not replace fixed update/cull with actual indirect dispatch commands");
        Require(b._state._dispatch_args.size()==3 &&
                b._state._dispatch_args[0]==std::max(1u,(b._state._counts[0]+127u)/128u) &&
                b._state._dispatch_args[1]==1u && b._state._dispatch_args[2]==1u,
                "GPU-generated dispatch argument record incorrect");
        Require(b._diagnostics._logical_pool_bytes==a._diagnostics._logical_pool_bytes+12u,
                "sparse added more than one explicit 12B argument record per pool");
    }

    struct ExpectedCheckpoint
    {
        u32 _steps, _alive, _spawned, _died, _dropped;
    };

    SparseResult RunCase(const String &name,const VfxEffectDesc &effect,const Vector<ExpectedCheckpoint> &checkpoints,
                         bool sparse,bool capture)
    {
        VfxGpuRuntime runtime;
        Require(runtime.SetBenchmarkThreadgroupSize(128u),"128 benchmark group rejected");
        Require(runtime.SetBenchmarkSparseDispatch(sparse),"sparse benchmark option rejected");
        if (sparse)
            Require(!runtime.SetBenchmarkThreadgroupSize(64u),"non-128 group accepted with sparse ABI");
        runtime.SetReadbackEnabled(true);
        SceneFixture fixture(name,effect,false);
        fixture.Update(0.0f);
        SparseResult result;
        const auto capacity=effect._emitters.front()._capacity;
        const auto state_token=fixture._scene->ID();
        for (u32 step=0;step<checkpoints.size();++step)
        {
            const auto &expected=checkpoints[step];
            for (u32 i=0;i<expected._steps;++i)
                fixture.Update(1.0f/60.0f);
            runtime.BeginFrame();
            runtime.PrepareScene(*fixture._scene);
            const auto label=std::format("{}-{}",name,step);
            auto rb=VerifyPool(runtime,capacity,expected._alive,expected._spawned,expected._died,expected._dropped,label);
            if (sparse)
                Require(rb._dispatch_args==Vector<u32>{std::max(1u,(expected._alive+127u)/128u),1u,1u},
                        "sparse finalize failed to write current live-count dispatch arguments or empty-group guard");
            else
                Require(rb._dispatch_args.empty(),"normal path allocated sparse indirect dispatch arguments");
            Require(!runtime.SetBenchmarkSparseDispatch(!sparse),"sparse path changed after pool creation");
            RenderFixture view_a(20.f,0x401u);
            RenderFixture view_b(20.f,0x402u,true,ECameraType::kPerspective,Vector3f(.25f,0,0));
            view_a.Record(runtime,*fixture._scene);
            view_b.Record(runtime,*fixture._scene);
            Require(view_a.Compile() && view_b.Compile() && view_a.Execute(),"sparse first view graph failed");
            view_a.EndFrame();
            FlushReadbacks();
            auto first_args=runtime.LatestReadback()._args;
            Require(view_b.Execute(),"sparse second view graph failed");
            view_b.EndFrame();
            FlushReadbacks();
            auto second_args=runtime.LatestReadback()._args;
            Require(first_args==Vector<u32>{6u,expected._alive,0u,0u,0u} &&
                    second_args==Vector<u32>{6u,expected._alive,0u,0u,0u},
                    "actual GPU view draw arguments differ from expected visible count");
            const auto diagnostics=runtime.GetDiagnostics();
            Require(diagnostics._submitted_indirect_commands==2u && diagnostics._pool_count==1u,"two-view sparse draw count/pool changed");
            const bool initial_zero_boundary=step==0u && effect._emitters.front()._start_delay==0.0f &&
                std::any_of(effect._emitters.front()._emission._bursts.begin(),effect._emitters.front()._emission._bursts.end(),
                    [](const auto &burst){return burst._time==0.0f && burst._count!=0u;});
            const u64 expected_indirect=static_cast<u64>(expected._steps)+2u+(initial_zero_boundary?1u:0u);
            Require(diagnostics._submitted_indirect_dispatches==(sparse?expected_indirect:0u),
                    "sparse command count differs from actual update + two view cull dispatches");
            if (capture && step+1==checkpoints.size())
            {
                result._first_image=view_a.Capture(label+"-view-a");
                result._second_image=view_b.Capture(label+"-view-b");
                const auto pixel=ReadPixel(*result._first_image,32,32);
                if (expected._alive)
                    Require(pixel._r>.2f,"sparse native billboard draw did not change HDR output");
                else
                    Require(Near(pixel._r,.2f,.0001f),"empty sparse frame altered HDR background");
            }
            WriteText(s_output_root/(label+"-dispatch.json"),
                std::format(R"({{"alive":{},"dispatches":{},"direct_groups":{},"indirect_dispatches":{},"alive_dispatch_x":{},"logical_pool_bytes":{}}})",
                    expected._alive,diagnostics._submitted_dispatches,diagnostics._submitted_direct_groups,
                    diagnostics._submitted_indirect_dispatches,sparse?rb._dispatch_args[0]:0u,diagnostics._logical_pool_bytes));
            result._checkpoints.push_back({std::move(rb),std::move(first_args),std::move(second_args),diagnostics});
        }
        runtime.ReleaseSceneGpuVfx(state_token);
        Require(runtime.GetDiagnostics()._pool_count==0u && runtime.GetDiagnostics()._logical_pool_bytes==0u,
                "sparse argument allocation leaked past pool release");
        FlushReadbacks();
        return result;
    }

    f32 CompareImages(const Ref<const ImageCaptureCpuImage> &a,const Ref<const ImageCaptureCpuImage> &b)
    {
        Require(a && b && a->_width==b->_width && a->_height==b->_height,
                "missing sparse real native HDR capture");
        f32 max_error=0.0f;
        for (u32 y=0;y<a->_height;++y)
            for (u32 x=0;x<a->_width;++x)
            {
                const auto left=ReadPixel(*a,x,y),right=ReadPixel(*b,x,y);
                max_error=std::max({max_error,std::abs(left._r-right._r),std::abs(left._g-right._g),
                                    std::abs(left._b-right._b),std::abs(left._a-right._a)});
            }
        return max_error;
    }

    void RunSparseCases(NativeMessageState &messages,std::unique_ptr<D3DMessageProbe> &probe,const fs::path &report)
    {
        auto &graphics=GraphicsContext::Get();
        FinishGpuFrame();
        probe=std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics),messages,report);
        f32 max_hdr=0.f;
        const auto compare_case=[&](const String &name,const VfxEffectDesc &desc,const Vector<ExpectedCheckpoint> &expect,bool capture)
        {
            const auto base=RunCase(name+"-direct",desc,expect,false,capture);
            const auto sparse=RunCase(name+"-sparse",desc,expect,true,capture);
            Require(base._checkpoints.size()==sparse._checkpoints.size(),"sparse checkpoint length differs");
            for (u32 i=0;i<base._checkpoints.size();++i)
                VerifyResult(base._checkpoints[i],sparse._checkpoints[i]);
            if (capture)
            {
                max_hdr=std::max(max_hdr,CompareImages(base._first_image,sparse._first_image));
                max_hdr=std::max(max_hdr,CompareImages(base._second_image,sparse._second_image));
            }
        };
        auto zero=Effect(512u,1u);
        zero._emitters.front()._emission._bursts.clear();
        compare_case("zero",zero,{{0,0,0,0,0},{1,0,0,0,0}},true);
        auto one=Effect(4096u,1u,1.0f);
        compare_case("one",one,{{0,1,1,0,0},{1,1,1,0,0}},true);
        auto reuse=Effect(512u,129u,.025f);
        reuse._emitters.front()._duration=.055f;
        reuse._emitters.front()._loop=true;
        compare_case("sparse129-death-reuse",reuse,{{0,129,129,0,0},{2,0,129,129,0},{2,129,258,129,0}},true);
        auto dense=Effect(512u,512u,1.0f);
        compare_case("dense512",dense,{{0,512,512,0,0},{1,512,512,0,0}},true);
        Require(max_hdr<=1e-5f,"sparse/direct actual HDR image difference exceeds tolerance");
        WriteText(s_output_root/"sparse-summary.json",std::format(R"({{"actual_hdr_max_abs_error":{},"sparse_allocation_extra_bytes":12,"native_state_parity":true,"zero_one_129_dense_death_reuse":true}})",max_hdr));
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
        Require(argc == 3 || argc == 4, "usage: VfxGpuSparseDispatchSmoke <fresh-output-directory> <engine-res-root> [M1-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxGpuSparseDispatchSmoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuSparseDispatchSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuSparseDispatchSmoke requires a fresh artifact directory");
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
            const fs::path m1_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan");
            const auto rel = seed.lexically_relative(m1_root);
            Require(!rel.empty() && !rel.is_absolute() && *rel.begin() != L".." && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing isolated VFX artifact source");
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
        RunSparseCases(native_messages, native_probe, native_report);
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
        const fs::path report_path = output / L"VfxGpuSparseDispatchSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(
            R"json({{"status":"PASS","backend":"DX12 GPU offscreen","native_transport":"{}",)json"
            R"json("native_messages":{},"native_errors":0,"zero_one_129_dense_death_reuse":true,)json"
            R"json("native_dispatch_args_and_indirect_command_count":true,"native_state_parity":true,"dual_view_indirect_draw":true,)json"
            R"json("extra_pool_bytes":12,"raw_captures":{},"actual_hdr_numeric_parity":true,"performance_measurement":"SEPARATE_BENCHMARK"}})json",
            native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuSparseDispatchSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuSparseDispatchSmoke FAIL: " << error.what() << '\n';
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
