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
#include "Framework/Common/TimeMgr.h"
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
#include <array>
#include <bit>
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
                               const Vector3f &camera_position = Vector3f::kZero)
        {
            constexpr u16 kWidth = 1280u, kHeight = 720u;
            _color = RenderTexture::Create(kWidth, kHeight, "VFX raw HDR output", ERenderTargetFormat::kRGBAFloat, false, true, false);
            _device_depth = RenderTexture::Create(kWidth, kHeight, "VFX hardware depth", ERenderTargetFormat::kShadowMap, false, true, false);
            _scene_depth = RenderTexture::Create(kWidth, kHeight, "VFX opaque depth copy", ERenderTargetFormat::kRFloat, false, true, false);
            Require(_color != nullptr && _device_depth != nullptr && _scene_depth != nullptr, "synthetic VFX graph textures could not be allocated");
            _camera.OutputSize(kWidth, kHeight);
            _camera.Type(camera_type);
            if (camera_type == ECameraType::kOrthographic) _camera.Size(14.0f);
            _camera.Position(camera_position);
            _camera.LookTo(Vector3f(0.0f, 0.0f, 1.0f), Vector3f(0.0f, 1.0f, 0.0f));
            _camera.Near(0.1f);
            _camera.Far(100.0f);
            _camera.RecalculateMatrix(true);
        }

        void BeginFrame(f32 opaque_eye_depth, u64 view_id, bool include_scene_depth, ECameraType camera_type)
        {
            constexpr u16 kWidth=1280u,kHeight=720u;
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
            camera_data->_ScreenParams = Vector4f(1.0f / kWidth, 1.0f / kHeight, kWidth, kHeight);
            Camera::CalculateZBUfferAndProjParams(_camera, camera_data->_ZBufferParams, camera_data->_ProjectionParams);
            camera_data->_pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            camera_data->_pre_exposure = 1.0f;
            _color_handle = _graph.Import(_color.get());
            _depth_handle = _graph.Import(_device_depth.get());
            if (include_scene_depth) _scene_depth_handle = _graph.Import(_scene_depth.get());
            _context._view._view_id = view_id;
            _context._view._source_camera_id = _camera.RuntimeId();
            _context._view._width = kWidth;
            _context._view._height = kHeight;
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

    u32 TimerIndex(StringView name)
    {
        for (u32 i=0u; i<Profiler::kMaxProfileNum; ++i)
            if (Profiler::Get().GetGpuProfileData(i)->Name==name)
                return i;
        throw std::runtime_error("missing native GPU timestamp pass: "+String(name));
    }

    struct Timings
    {
        Vector<f64> _sim, _cull, _sort, _draw, _total;
    };

    f64 Quantile(Vector<f64> values, f64 fraction)
    {
        Require(!values.empty(), "empty timing vector");
        std::sort(values.begin(), values.end());
        return values[static_cast<size_t>(std::ceil(fraction * values.size())) - 1u];
    }

    // Read real particle/args buffers only outside the measured interval. Stable
    // per-serial position digest proves the A/B modes see the same distribution.
    u64 ValidateActualCounts(VfxGpuRuntime &runtime, u32 capacity, bool sorted)
    {
        FlushReadbacks();
        const auto rb = runtime.LatestReadback();
        Require(rb._counts.size() == 16u && rb._args.size() == 5u && rb._alive.size() >= capacity &&
                rb._particles.size() == static_cast<size_t>(capacity) * sizeof(GpuParticleState),
                "GPU benchmark native count/arg/state readbacks missing");
        Require(rb._counts[0] == capacity && rb._counts[2] == 0u && rb._counts[7] == 0u &&
                rb._counts[13] == capacity && rb._counts[14] == 0u && rb._counts[15] == 0u &&
                rb._args[0] == 6u && rb._args[1] == capacity && rb._args[2] == 0u && rb._args[3] == 0u && rb._args[4] == 0u,
                "GPU benchmark did not draw target live/visible particle count");
        Vector<std::array<u32, 3>> positions(capacity);
        Vector<u8> serial_seen(capacity, 0u);
        for (u32 i = 0; i < capacity; ++i)
        {
            const auto slot = rb._alive[i];
            Require(slot < capacity, "out-of-range alive slot");
            GpuParticleState particle{};
            std::memcpy(&particle, rb._particles.data() + static_cast<size_t>(slot) * sizeof(particle), sizeof(particle));
            Require(particle._serial_hi == 0u && particle._serial_lo < capacity && serial_seen[particle._serial_lo]++ == 0u,
                    "particle serials are not unique in full pool");
            for (u32 axis = 0u; axis < 3u; ++axis)
            {
                Require(std::isfinite(particle._position[axis]), "nonfinite particle center");
                positions[particle._serial_lo][axis] = std::bit_cast<u32>(particle._position[axis]);
            }
        }
        u64 hash = 14695981039346656037ull;
        for (const auto &position : positions)
            for (u32 lane : position)
            {
                hash ^= lane;
                hash *= 1099511628211ull;
            }
        if (sorted)
        {
            Require(rb._sorted_records.size() == static_cast<size_t>(capacity) * 4u, "sort readback missing records");
            f32 prior_depth = std::numeric_limits<f32>::infinity();
            u32 prior_serial = 0u;
            Vector<u8> slot_seen(capacity, 0u);
            for (u32 i = 0; i < capacity; ++i)
            {
                const auto *record = rb._sorted_records.data() + i * 4u;
                const f32 depth = std::bit_cast<f32>(record[0]);
                Require(std::isfinite(depth) && depth <= prior_depth && record[1] == 0u &&
                        record[2] < capacity && record[3] < capacity && slot_seen[record[3]]++ == 0u,
                        "sorted view records are invalid or not back-to-front");
                if (i && depth == prior_depth)
                    Require(record[2] > prior_serial, "equal-depth serial tie is unstable");
                prior_depth = depth;
                prior_serial = record[2];
            }
        }
        return hash;
    }

    enum class Mode { kAdditive, kAlphaUnsorted, kAlphaSorted };

    const char *ModeName(Mode mode)
    {
        switch (mode)
        {
            case Mode::kAdditive: return "additive";
            case Mode::kAlphaUnsorted: return "alpha-unsorted";
            case Mode::kAlphaSorted: return "alpha-sorted";
        }
        return "unknown";
    }

    u64 RunCase(u32 count, bool high_overdraw, Mode mode)
    {
        constexpr u32 kSamples = 180u, kWarmup = 48u;
        const bool sorted = mode == Mode::kAlphaSorted;
        const f32 particle_size = high_overdraw ? 0.24f : 0.02f;
        const String tag = std::format("{}-{}-{}", count, high_overdraw ? "high" : "low", ModeName(mode));
        auto effect = Effect(count, 4096u, 30.0f);
        auto &emitter = effect._emitters.front();
        // The RNG mixes the emitter GUID with the effect seed; keep it fixed
        // across independent assets to guarantee identical center samples.
        emitter._id = Guid("77ae1379-2a1e-4b2d-9f2a-cf0db7f0a501");
        emitter._renderers.front()._id = Guid("77ae1379-2a1e-4b2d-9f2a-cf0db7f0a502");
        emitter._duration = 30.0f;
        emitter._initialize._shape._type = EVfxShape::kBox;
        emitter._initialize._shape._size = Vector3f(12.0f, 6.0f, 0.1f);
        emitter._initialize._size_x = emitter._initialize._size_y = {particle_size, particle_size};
        emitter._initialize._color = Vector4f(0.5f, 0.5f, 0.5f, 0.2f);
        auto &renderer = emitter._renderers.front();
        renderer._blend = mode == Mode::kAdditive ? EVfxBlendMode::kAdditive : EVfxBlendMode::kAlpha;
        renderer._sort = sorted ? EVfxSortMode::kBackToFront : EVfxSortMode::kNone;
        for (u32 i = 1u; i < count / 4096u; ++i)
            emitter._emission._bursts.push_back({static_cast<f32>((i + 0.25) / 60.0), 4096u});
        SceneFixture fixture("GpuM3Perf-" + tag, effect, false);
        RenderFixture view(20.0f, 0x100u, true, ECameraType::kOrthographic);
        VfxGpuRuntime runtime;
        auto &graphics = GraphicsContext::Get();
        auto *timer = graphics.GetTimer();
        Require(timer != nullptr && Profiler::IsEngineProfilerEnabled(), "native GPU timestamp profiler not enabled");
        fixture.Update(0.0f);
        const auto render_frame = [&](bool explicit_readback)
        {
            runtime.BeginFrame();
            runtime.SetReadbackEnabled(explicit_readback);
            fixture.Update(1.0f / 60.0f);
            runtime.PrepareScene(*fixture._scene);
            view.BeginFrame(20.0f, 0x100u, true, ECameraType::kOrthographic);
            view.Record(runtime, *fixture._scene);
            Require(view.Compile() && view.Execute(), "native benchmark render graph failed");
            view.EndFrame();
            auto diag = runtime.GetDiagnostics();
            Require(diag._pool_count == 1u && diag._submitted_indirect_commands == 1u && diag._rejected_emitters == 0u,
                    "expected one scene pool, one indirect draw per benchmark frame");
            FinishGpuFrame();
            timer->EndFrame(); // Drain timestamp pairs only after native queue completion.
            return diag;
        };
        for (u32 warm = 0; warm < kWarmup; ++warm)
            render_frame(false);
        render_frame(true);
        const u64 initial_hash = ValidateActualCounts(runtime, count, sorted);

        Timings samples;
        std::ofstream csv(s_output_root / ("perf-" + tag + "-raw.csv"), std::ios::binary | std::ios::trunc);
        Require(csv.good(), "could not save raw native timestamp samples");
        csv << "sample,graphics_frame,completed_fence,simulation_ms,view_cull_ms,view_sort_ms,draw_ms,total_ms,dispatches,indirect_commands\n";
        const u32 sim_index = TimerIndex("VFX/GpuSimulate");
        const u32 cull_index = TimerIndex("VFX/ViewCull");
        const u32 sort_index = sorted ? TimerIndex("VFX/ViewSort") : 0u;
        const u32 draw_index = TimerIndex("VFX/Draw");
        const u32 levels = std::bit_width(count) - 1u;
        const u32 sort_dispatches = sorted ? 1u + levels * (levels + 1u) / 2u : 0u;
        for (u32 sample = 0; sample < kSamples; ++sample)
        {
            const auto frame = graphics.GetFrameCount();
            const auto previous_fence = graphics.GetFenceValueGPU();
            const auto diag = render_frame(false);
            const auto completed_fence = graphics.GetFenceValueGPU();
            Require(graphics.GetFrameCount() > frame && completed_fence > previous_fence && completed_fence != ~u64(0),
                    "native benchmark frame did not complete a new GPU fence");
            Require(diag._submitted_dispatches == 6u + sort_dispatches, "unexpected dispatch count: missing sort or extra simulation/birth");
            const f64 sim = timer->GetElapsedMS(sim_index);
            const f64 cull = timer->GetElapsedMS(cull_index);
            const f64 sort = sorted ? timer->GetElapsedMS(sort_index) : 0.0;
            const f64 draw = timer->GetElapsedMS(draw_index);
            Require(std::isfinite(sim) && sim > 0 && std::isfinite(cull) && cull > 0 && std::isfinite(draw) && draw > 0 &&
                    std::isfinite(sort) && (!sorted || sort > 0), "native raw pass times unavailable or invalid");
            const f64 total = sim + cull + sort + draw;
            samples._sim.push_back(sim);
            samples._cull.push_back(cull);
            samples._sort.push_back(sort);
            samples._draw.push_back(draw);
            samples._total.push_back(total);
            csv << std::format("{},{},{},{:.9f},{:.9f},{:.9f},{:.9f},{:.9f},{},{}\n", sample, graphics.GetFrameCount(), completed_fence,
                              sim, cull, sort, draw, total, diag._submitted_dispatches, diag._submitted_indirect_commands);
        }
        csv.flush();
        Require(csv.good(), "raw GPU timestamp CSV write failed");
        render_frame(true);
        const u64 final_hash = ValidateActualCounts(runtime, count, sorted);
        Require(initial_hash == final_hash, "non-moving particle distribution changed across timed frames");
        const auto diag = runtime.GetDiagnostics();
        const f64 projected_size_px = static_cast<f64>(particle_size) * 1280.0 / 14.0;
        // Analytical primitive coverage only, not a measured fragment/PS invocation count.
        const f64 geometric_layers = count * projected_size_px * projected_size_px / (1280.0 * 720.0);
        WriteText(s_output_root / ("perf-" + tag + "-summary.json"),
                  std::format(R"json({{"particles":{},"mode":"{}","overdraw":"{}","viewport":[1280,720],"ortho_width":14,"box_size":[12,6,0.1],)json"
                              R"json("particle_size":{},"projected_quad_width_px":{},"estimated_geometric_full_view_layers":{},)json"
                              R"json("overdraw_estimate_scope":"unclipped geometric quad area, not measured fragment count","center_hash":"{:016x}",)json"
                              R"json("warmup_frames":{},"samples":{},"source":"raw fence-completed GetElapsedMS (not running average)",)json"
                              R"json("explicit_validation_readback_outside_timing":true,"automatic_runtime_telemetry_included":true,)json"
                              R"json("sort_dispatches":{},"native_dispatches":{},"indirect_commands":1,)json"
                              R"json("simulation_median_ms":{},"simulation_p95_ms":{},"cull_median_ms":{},"cull_p95_ms":{},)json"
                              R"json("sort_median_ms":{},"sort_p95_ms":{},"draw_median_ms":{},"draw_p95_ms":{},)json"
                              R"json("total_median_ms":{},"total_p95_ms":{},"logical_pool_bytes":{},"committed_resident_bytes":"NOT_MEASURED",)json"
                              R"json("scope":"single emitter/view; sorted mode uses extended draw/cull path, total includes that cost"}})json",
                              count, ModeName(mode), high_overdraw ? "high" : "low", particle_size, projected_size_px, geometric_layers, final_hash,
                              kWarmup, kSamples, sort_dispatches, 6u + sort_dispatches,
                              Quantile(samples._sim, 0.5), Quantile(samples._sim, 0.95), Quantile(samples._cull, 0.5), Quantile(samples._cull, 0.95),
                              Quantile(samples._sort, 0.5), Quantile(samples._sort, 0.95), Quantile(samples._draw, 0.5), Quantile(samples._draw, 0.95),
                              Quantile(samples._total, 0.5), Quantile(samples._total, 0.95), diag._logical_pool_bytes));
        runtime.ReleaseSceneGpuVfx(fixture._scene->ID());
        FlushReadbacks();
        std::cout << "M3 performance completed " << tag << " samples=" << kSamples << '\n';
        return final_hash;
    }

    void RunGpuCases(NativeMessageState &messages, std::unique_ptr<D3DMessageProbe> &probe, const fs::path &native_report)
    {
        auto &graphics = GraphicsContext::Get();
        FinishGpuFrame();
        probe = std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext&>(graphics), messages, native_report);
        u64 hash16k = 0u, hash64k = 0u;
        for (const u32 count : {16384u, 65536u})
            for (const bool high : {false, true})
            {
                if (count == 65536u && high)
                    continue; // 64K is the low-overdraw sort scaling fixture only.
                for (const Mode mode : {Mode::kAdditive, Mode::kAlphaUnsorted, Mode::kAlphaSorted})
                {
                    const u64 hash = RunCase(count, high, mode);
                    auto &expected = count == 16384u ? hash16k : hash64k;
                    if (!expected)
                        expected = hash;
                    else
                        Require(hash == expected, "A/B modes have different native center distributions");
                }
            }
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
        Require(argc == 3 || argc == 4, "usage: VfxGpuM3PerfSmoke <fresh-output-directory> <engine-res-root> [M3-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        const auto m3_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m3");
        const auto output_rel = fs::weakly_canonical(output).lexically_relative(m3_root);
        Require(!output_rel.empty() && output_rel != L"." && !output_rel.is_absolute() && *output_rel.begin() != L"..",
                "M3 performance artifacts must remain in a fresh child directory under the isolated M3 root");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuM3PerfSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuM3PerfSmoke requires a fresh artifact directory");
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
            const auto rel = seed.lexically_relative(m3_root);
            Require(!rel.empty() && !rel.is_absolute() && *rel.begin() != L".." && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing M3 artifact source");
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
        app_desc._window_width = app_desc._gameview_width = 1280u; app_desc._window_height = app_desc._gameview_height = 720u;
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
        const fs::path report_path = output / L"VfxGpuM3PerfSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"native_transport":"{}",)json"
                              R"json("native_messages":{},"native_errors":0,"samples_per_case":180,"cases":9,"counts":[16384,65536],"modes":["additive","alpha-unsorted","alpha-sorted"],"high_overdraw_at_16k":true,)json"
                              R"json("viewport":[1280,720],"actual_gpu_timestamp_pairs":true,"timing_debug_layer_enabled":true}})json",
                              native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuM3PerfSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuM3PerfSmoke FAIL: " << error.what() << '\n';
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
