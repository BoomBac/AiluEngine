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
    bool s_pixel_ab_pass = true;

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
                               const Vector3f &camera_position = Vector3f::kZero, bool bindless_ev = false)
        {
            constexpr u16 kWidth = 1280u, kHeight = 720u;
            _color = RenderTexture::Create(kWidth, kHeight, "VFX raw HDR output", ERenderTargetFormat::kRGBAFloat, false, true, false);
            _device_depth = RenderTexture::Create(kWidth, kHeight, "VFX hardware depth", ERenderTargetFormat::kShadowMap, false, true, false);
            _scene_depth = RenderTexture::Create(kWidth, kHeight, "VFX opaque depth copy", ERenderTargetFormat::kRFloat, false, true, false);
            Require(_color != nullptr && _device_depth != nullptr && _scene_depth != nullptr, "synthetic VFX graph textures could not be allocated");
            if (bindless_ev)
            {
                TextureDesc ev_desc(1u,1u,ERenderTargetFormat::kRFloat);
                ev_desc._is_random_access=true;
                _ev_history=RenderTexture::Create(ev_desc,"VFX real EV history");
                Require(_ev_history && _ev_history->GetBindlessSRVIndex()>=0,"real exposure history bindless SRV unavailable");
            }
            _camera.OutputSize(kWidth, kHeight);
            _camera.Type(camera_type);
            if (camera_type == ECameraType::kOrthographic) _camera.Size(14.0f);
            _camera.Position(camera_position);
            _camera.LookTo(Vector3f(0.0f, 0.0f, 1.0f), Vector3f(0.0f, 1.0f, 0.0f));
            _camera.Near(0.1f);
            _camera.Far(100.0f);
            _camera.RecalculateMatrix(true);
        }

        void BeginFrame(f32 opaque_eye_depth, u64 view_id, bool include_scene_depth, ECameraType camera_type, f32 exposure = 1.0f)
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
            camera_data->_pre_exposure_ev_texture_index = _ev_history
                ? static_cast<u32>(_ev_history->GetBindlessSRVIndex()) : RenderConstants::kInvalidBindlessHandle;
            camera_data->_pre_exposure = _ev_history ? 1.0f : exposure; // Deliberately different scalar fallback.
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
            _context._view._pre_exposure = exposure;
            _context._rg_handles._color_target = _color_handle;
            _context._rg_handles._depth_target = _depth_handle;
            _context._rg_handles._depth_tex = _scene_depth_handle;
            if (_ev_history)
                _context._rg_handles._pre_exposure_ev = _graph.Import(_ev_history.get());
            const f32 device_depth = DeviceDepthForEyeDepth(opaque_eye_depth, _camera.Near(), _camera.Far());
            _graph.AddPass(
                    "Vfx Render Smoke Inputs", RDG::PassDesc(),
                    [&](RDG::RenderGraphBuilder &builder)
                    {
                        _context._rg_handles._color_target = builder.Write(_context._rg_handles._color_target, EResourceUsage::kWriteRTV);
                        _context._rg_handles._depth_target = builder.Write(_context._rg_handles._depth_target, EResourceUsage::kDSV);
                        if (_context._rg_handles._depth_tex.IsValid())
                            _context._rg_handles._depth_tex = builder.Write(_context._rg_handles._depth_tex, EResourceUsage::kWriteRTV);
                        if (_ev_history)
                            _context._rg_handles._pre_exposure_ev = builder.Write(_context._rg_handles._pre_exposure_ev, EResourceUsage::kWriteRTV);
                    },
                    [color = _color, depth = _device_depth, scene_depth = _scene_depth, device_depth,
                     ev_history=_ev_history,ev=std::log2(exposure),include_scene_depth](RDG::RenderGraph &, CommandBuffer *command, const RenderPassContext &)
                    {
                        command->SetRenderTarget(color.get(), depth.get());
                        command->ClearRenderTarget(Color(0.2f, 0.4f, 0.6f, 1.0f), kZFar, 0u);
                        if (include_scene_depth)
                        {
                            command->SetRenderTarget(scene_depth.get());
                            command->ClearRenderTarget(Color(device_depth, device_depth, device_depth, 1.0f));
                        }
                        if (ev_history)
                        {
                            command->SetRenderTarget(ev_history.get());
                            command->ClearRenderTarget(Color(ev,ev,ev,1.0f));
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
        Ref<RenderTexture> _ev_history;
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
        Vector<f64> _sim, _cull, _draw, _total;
    };

    f64 Quantile(Vector<f64> values, f64 fraction)
    {
        Require(!values.empty(), "empty timing vector");
        std::sort(values.begin(), values.end());
        return values[static_cast<size_t>(std::ceil(fraction * values.size())) - 1u];
    }

    struct Workload
    {
        u32 _capacity, _live;
        f32 _size, _exposure;
        EVfxBlendMode _blend;
        Guid _texture = Guid::EmptyGuid();
        String _name;
        bool _bindless_ev=false;
    };

    struct Candidate
    {
        u32 _threadgroup = 128u, _pixel_path = 0u;
        bool _sparse_dispatch = false;
    };

    struct Receipt
    {
        u64 _state_hash = 0u;
        Vector<u32> _counts, _args, _dispatch_args;
    };

    Receipt ValidateActualCounts(VfxGpuRuntime &runtime, const Workload &work, const Candidate &candidate)
    {
        FlushReadbacks();
        const auto rb = runtime.LatestReadback();
        const u32 capacity = work._capacity, live = work._live;
        Require(rb._counts.size() == 16u && rb._args.size() == 5u && rb._alive.size() >= capacity && rb._free.size() >= capacity &&
                rb._particles.size() == static_cast<size_t>(capacity) * sizeof(GpuParticleState),
                "native count/arg/state readbacks missing");
        Require(rb._counts[0] == live && rb._counts[2] == capacity - live && rb._counts[7] == 0u &&
                rb._counts[13] == live && rb._counts[14] == 0u && rb._counts[15] == 0u &&
                rb._args[0] == 6u && rb._args[1] == live && rb._args[2] == 0u && rb._args[3] == 0u && rb._args[4] == 0u,
                "live/free/visible counts or indexed indirect arguments disagree with the workload");
        // GPU atomic compaction order and slot assignment may differ across
        // thread groups. Compare the actual 80B state by serial, never by slot.
        constexpr u32 kStateLanes = sizeof(GpuParticleState) / sizeof(u32);
        Vector<std::array<u32, kStateLanes>> states(live);
        Vector<u8> slot_seen(capacity, 0u), serial_seen(live, 0u);
        for (u32 i = 0; i < live; ++i)
        {
            const auto slot = rb._alive[i];
            Require(slot < capacity && slot_seen[slot]++ == 0u, "invalid/duplicate alive slot");
            GpuParticleState particle{};
            std::memcpy(&particle, rb._particles.data() + static_cast<size_t>(slot) * sizeof(particle), sizeof(particle));
            Require(particle._serial_hi == 0u && particle._serial_lo < live && serial_seen[particle._serial_lo]++ == 0u,
                    "invalid/duplicate particle serial");
            std::memcpy(states[particle._serial_lo].data(), &particle, sizeof(particle));
            for (u32 axis = 0; axis < 3u; ++axis)
                Require(std::isfinite(particle._position[axis]) && std::isfinite(particle._velocity[axis]), "nonfinite particle state");
        }
        for (u32 i = 0; i < capacity - live; ++i)
        {
            const auto slot = rb._free[i];
            Require(slot < capacity && slot_seen[slot]++ == 0u, "invalid/overlapping free slot");
        }
        Require(std::all_of(slot_seen.begin(), slot_seen.end(), [](u8 state) { return state == 1u; }), "alive/free partition incomplete");
        u64 hash = 14695981039346656037ull;
        for (const auto &state : states)
            for (u32 lane : state)
            {
                hash ^= lane;
                hash *= 1099511628211ull;
            }
        if (candidate._sparse_dispatch)
        {
            const u32 groups = std::max(1u, (live + 127u) / 128u);
            Require(rb._dispatch_args.size() == 3u && rb._dispatch_args[0] == groups && rb._dispatch_args[1] == 1u && rb._dispatch_args[2] == 1u,
                    "native indirect dispatch args disagree with actual alive count");
        }
        return {hash, rb._counts, rb._args, rb._dispatch_args};
    }

    void EqualReceipts(const Receipt &reference, const Receipt &candidate)
    {
        Require(reference._state_hash == candidate._state_hash, "A/B native full particle state differs at the same simulation tick");
        // Transient reservation metadata can contain slot allocation order; actual
        // life/free totals, spawn/death/drop and indirect args must be identical.
        for (u32 i : {0u, 2u, 7u, 13u, 14u, 15u})
            Require(reference._counts[i] == candidate._counts[i], "A/B counter mismatch");
        Require(reference._args == candidate._args, "A/B indirect args mismatch");
    }

    Guid CreatePixelTexture()
    {
        constexpr u32 kSize = 32u;
        std::array<u8, kSize * kSize * 4u> rgba{};
        for (u32 y = 0u; y < kSize; ++y)
            for (u32 x = 0u; x < kSize; ++x)
            {
                const u32 index = (y * kSize + x) * 4u;
                const f32 dx = static_cast<f32>(x) / (kSize - 1u) * 2.0f - 1.0f;
                const f32 dy = static_cast<f32>(y) / (kSize - 1u) * 2.0f - 1.0f;
                const f32 shape = std::clamp(1.15f - std::sqrt(dx * dx + dy * dy), 0.0f, 1.0f);
                rgba[index] = 212u; rgba[index + 1u] = 172u; rgba[index + 2u] = 134u;
                rgba[index + 3u] = static_cast<u8>(32.0f + 212.0f * shape);
            }
        const auto source = s_output_root / "PerfSprite.png";
        Require(stbi_write_png(source.string().c_str(), kSize, kSize, 4, rgba.data(), kSize * 4u) != 0, "texture fixture write failed");
        const auto target = s_output_root / "project" / "Assets" / "PerfTexture";
        fs::create_directories(target);
        TextureImportSetting setting;
        setting._is_copy = true;
        setting._is_srgb = false;
        setting._generate_mipmap = false;
        setting._compression = ETextureCompression::kNone;
        auto &resources = AssetSystem::Get();
        Require(resources.Authoring().Import(source, target, setting) != nullptr, "actual particle texture fixture import failed");
        const auto outputs = resources.Database().QueryDirectoryAssets(EAssetDomain::kProject, "project://PerfTexture", true);
        for (const auto &record : outputs)
            if (record._type == Texture2D::StaticType())
            {
                const auto texture = resources.LoadSnapshot<Texture2D>(record._guid);
                Require(texture != nullptr, "imported particle texture cannot be resolved");
                return record._guid;
            }
        throw std::runtime_error("texture fixture importer did not publish a Texture2D");
    }

    Ref<const ImageCaptureCpuImage> ReadbackColor(RenderTexture *texture, StringView label)
    {
        Require(texture != nullptr, "cannot capture null GPU output");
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
        auto command = CommandBufferPool::Get("M4 particle pixel validation");
        Require(ImageCaptureService::TryCapture(session, *command, texture, source), "image readback request rejected");
        GraphicsContext::Get().ExecuteCommandBuffer(command);
        CommandBufferPool::Release(command);
        FinishGpuFrame();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            ImageCaptureService::Tick();
            {
                std::lock_guard lock(image_mutex);
                if (image)
                    break;
            }
            const auto status = ImageCaptureService::GetStatus(session);
            Require(status._state != EImageCaptureState::kFailed && status._state != EImageCaptureState::kCancelled && status._error.empty(),
                    "GPU image readback failed");
            Require(std::chrono::steady_clock::now() < deadline, "GPU image readback timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        ImageCaptureService::ReleaseMemorySession(session);
        std::lock_guard lock(image_mutex);
        Require(image != nullptr && image->_format == EALGFormat::kALGFormatR32G32B32A32_FLOAT && image->_sub_resources.size() == 1u,
                "expected RGBA32F linear image receipt");
        const auto &subresource = image->_sub_resources.front();
        fs::create_directories(s_output_root / "captures");
        std::ofstream raw(s_output_root / "captures" / (String(label) + ".rgba32f"), std::ios::binary);
        raw.write(reinterpret_cast<const char *>(subresource._data), static_cast<std::streamsize>(subresource._data_size));
        Require(raw.good(), "could not save pixel A/B raw HDR");
        WriteText(s_output_root / "captures" / (String(label) + ".json"),
                  std::format(R"({{"width":{},"height":{},"format":"RGBA32F-linear","row_pitch":{},"bytes":{}}})",
                              subresource._width, subresource._height, subresource._row_pitch, subresource._data_size));
        String error;
        PngCaptureEncoder encoder;
        Require(encoder.Encode(*image, (s_output_root / "captures" / (String(label) + ".png")).wstring(), error), error);
        return image;
    }

    struct PixelError
    {
        f64 _mae = 0.0, _max = 0.0;
        u64 _nonzero_pixels = 0u;
    };

    PixelError ComparePixels(const ImageCaptureCpuImage &reference, const ImageCaptureCpuImage &candidate)
    {
        Require(reference._width == 1280u && reference._height == 720u && candidate._width == reference._width &&
                candidate._height == reference._height, "image dimensions differ");
        const auto &a = reference._sub_resources.front();
        const auto &b = candidate._sub_resources.front();
        Require(a._row_pitch >= reference._width * sizeof(Pixel) && b._row_pitch >= candidate._width * sizeof(Pixel),
                "invalid capture row pitch");
        PixelError result;
        for (u32 y = 0u; y < reference._height; ++y)
            for (u32 x = 0u; x < reference._width; ++x)
            {
                std::array<f32, 4> lhs{}, rhs{};
                std::memcpy(lhs.data(), a._data + static_cast<u64>(y) * a._row_pitch + x * sizeof(Pixel), sizeof(Pixel));
                std::memcpy(rhs.data(), b._data + static_cast<u64>(y) * b._row_pitch + x * sizeof(Pixel), sizeof(Pixel));
                bool nonzero = false;
                for (u32 lane = 0u; lane < 4u; ++lane)
                {
                    Require(std::isfinite(lhs[lane]) && std::isfinite(rhs[lane]), "nonfinite HDR pixel");
                    const f64 delta = std::abs(static_cast<f64>(lhs[lane]) - rhs[lane]);
                    result._mae += delta;
                    result._max = std::max(result._max, delta);
                    nonzero |= delta != 0.0;
                }
                result._nonzero_pixels += nonzero ? 1u : 0u;
            }
        result._mae /= static_cast<f64>(reference._width) * reference._height * 4.0;
        return result;
    }

    class PerfCase final
    {
    public:
        PerfCase(const Workload &work, Candidate candidate)
            : _work(work), _candidate(candidate),
              _tag(std::format("{}-tg{}-ps{}-{}", work._name, candidate._threadgroup, candidate._pixel_path,
                               candidate._sparse_dispatch ? "indirect" : "direct")),
              _csv(s_output_root / ("perf-" + _tag + "-raw.csv"), std::ios::binary | std::ios::trunc)
        {
            Require(_csv.good(), "could not open raw native timing CSV");
            Require(_runtime.SetBenchmarkThreadgroupSize(candidate._threadgroup) && _runtime.SetBenchmarkPixelPath(candidate._pixel_path) &&
                    _runtime.SetBenchmarkSparseDispatch(candidate._sparse_dispatch),
                    "runtime refused requested benchmark candidate before first pool allocation");
            auto effect = Effect(work._capacity, std::min(work._live, 4096u), 30.0f);
            auto &emitter = effect._emitters.front();
            emitter._id = Guid("fcd4e4af-9c12-4bdd-a4b4-fe5f88514f61");
            emitter._renderers.front()._id = Guid("fcd4e4af-9c12-4bdd-a4b4-fe5f88514f62");
            emitter._duration = 30.0f;
            emitter._initialize._shape._type = EVfxShape::kBox;
            emitter._initialize._shape._size = Vector3f(12.0f, 6.0f, 0.1f);
            emitter._initialize._size_x = emitter._initialize._size_y = {work._size, work._size};
            emitter._initialize._color = Vector4f(0.5f, 0.5f, 0.5f, 0.2f);
            auto &renderer = emitter._renderers.front();
            renderer._blend = work._blend;
            renderer._sort = EVfxSortMode::kNone;
            renderer._soft_particle_distance = 0.0f;
            renderer._texture_guid = work._texture;
            for (u32 birth = 4096u; birth < work._live; birth += 4096u)
                emitter._emission._bursts.push_back({static_cast<f32>((birth / 4096u + 0.25) / 60.0), std::min(4096u, work._live - birth)});
            _fixture = std::make_unique<SceneFixture>("GpuM4Perf-" + _tag, effect, false);
            _view = std::make_unique<RenderFixture>(20.0f, 0x100u, true, ECameraType::kOrthographic,Vector3f::kZero,work._bindless_ev);
            _fixture->Update(0.0f);
            _csv << "round,order,graphics_frame,completed_fence,simulation_ms,view_cull_ms,draw_ms,total_ms,dispatches,direct_groups,indirect_dispatches,indirect_commands,pixel_candidate_draws,logical_pool_bytes\n";
        }

        VfxGpuRuntime::Diagnostics Render(bool readback)
        {
            auto &graphics = GraphicsContext::Get();
            auto *timer = graphics.GetTimer();
            Require(timer != nullptr && Profiler::IsEngineProfilerEnabled(), "native timer unavailable");
            _runtime.BeginFrame();
            _runtime.SetReadbackEnabled(readback);
            _fixture->Update(1.0f / 60.0f);
            _runtime.PrepareScene(*_fixture->_scene);
            _view->BeginFrame(20.0f, 0x100u, true, ECameraType::kOrthographic, _work._exposure);
            _view->Record(_runtime, *_fixture->_scene);
            Require(_view->Compile() && _view->Execute(), "benchmark graph failed");
            _view->EndFrame();
            auto diag = _runtime.GetDiagnostics();
            Require(diag._pool_count == 1u && diag._submitted_indirect_commands == 1u && diag._rejected_emitters == 0u,
                    "expected one pool and one indirect draw for each workload");
            FinishGpuFrame();
            timer->EndFrame();
            return diag;
        }

        Receipt Validate()
        {
            Render(true);
            return ValidateActualCounts(_runtime, _work, _candidate);
        }

        Ref<const ImageCaptureCpuImage> Capture(StringView suffix)
        {
            return ReadbackColor(_view->ColorTarget(), _tag + "-" + String(suffix));
        }

        void Measure(u32 round, u32 order)
        {
            auto &graphics = GraphicsContext::Get();
            auto *timer = graphics.GetTimer();
            const auto before_frame = graphics.GetFrameCount();
            const auto before_fence = graphics.GetFenceValueGPU();
            const auto diag = Render(false);
            const auto completed = graphics.GetFenceValueGPU();
            Require(graphics.GetFrameCount() > before_frame && completed > before_fence && completed != ~u64(0),
                    "benchmark did not complete a new native graphics fence");
            Require(diag._submitted_indirect_dispatches == (_candidate._sparse_dispatch ? 2u : 0u), "unexpected native indirect dispatch count");
            Require(diag._submitted_pixel_candidate_draws == (_candidate._pixel_path == 0u ? 0u : 1u), "pixel candidate silently fell back to baseline");
            Require(diag._submitted_dispatches == 6u, "unexpected dispatch count: workload no longer equivalent");
            const u64 expected_direct_groups = _candidate._sparse_dispatch ? 4u :
                4u + 2u * ((_work._capacity + _candidate._threadgroup - 1u) / _candidate._threadgroup);
            Require(diag._submitted_direct_groups == expected_direct_groups, "native direct group count disagrees with selected candidate");
            const f64 sim = timer->GetElapsedMS(TimerIndex("VFX/GpuSimulate"));
            const f64 cull = timer->GetElapsedMS(TimerIndex("VFX/ViewCull"));
            const f64 draw = timer->GetElapsedMS(TimerIndex("VFX/Draw"));
            Require(std::isfinite(sim) && sim > 0.0 && std::isfinite(cull) && cull > 0.0 && std::isfinite(draw) && draw > 0.0,
                    "native raw timing unavailable");
            const f64 total = sim + cull + draw;
            _samples._sim.push_back(sim);
            _samples._cull.push_back(cull);
            _samples._draw.push_back(draw);
            _samples._total.push_back(total);
            _csv << std::format("{},{},{},{},{:.9f},{:.9f},{:.9f},{:.9f},{},{},{},{},{},{}\n", round, order, graphics.GetFrameCount(),
                    completed, sim, cull, draw, total, diag._submitted_dispatches, diag._submitted_direct_groups, diag._submitted_indirect_dispatches,
                    diag._submitted_indirect_commands, diag._submitted_pixel_candidate_draws, diag._logical_pool_bytes);
            _measured_dispatches = diag._submitted_dispatches;
            _measured_direct_groups = diag._submitted_direct_groups;
            _measured_indirect_dispatches = diag._submitted_indirect_dispatches;
            _measured_pixel_draws = diag._submitted_pixel_candidate_draws;
        }

        void WriteSummary(const Receipt &first, const Receipt &last)
        {
            _csv.flush();
            Require(_csv.good(), "raw GPU sample CSV write failed");
            const auto diag = _runtime.GetDiagnostics();
            const f64 px = static_cast<f64>(_work._size) * 1280.0 / 14.0;
            const f64 layers = _work._live * px * px / (1280.0 * 720.0);
            const String blend = _work._blend == EVfxBlendMode::kAdditive ? "additive" :
                                 _work._blend == EVfxBlendMode::kPremultiplied ? "premultiplied" : "alpha-unsorted";
            WriteText(s_output_root / ("perf-" + _tag + "-summary.json"),
                      std::format(R"json({{"workload":"{}","capacity":{},"live":{},"free":{},"visible":{},)json"
                                  R"json("threadgroup":{},"pixel_path":{},"blend":"{}","particle_size":{},"viewport":[1280,720],)json"
                                  R"json("pre_exposure":{},"bindless_ev_history":{},"texture_guid":"{}","estimated_geometric_full_view_layers":{},)json"
                                  R"json("estimate_scope":"unclipped quad area, not measured PS invocation count",)json"
                                  R"json("first_state_hash":"{:016x}","last_state_hash":"{:016x}","hash_scope":"full 80B native particle state by spawn serial",)json"
                                  R"json("warmup_frames":48,"samples":{},"time_source":"raw fence-completed GPU timestamp pairs",)json"
                                  R"json("interleave":"balanced rotating candidate order; actual telemetry included, explicit readback excluded",)json"
                                  R"json("simulation_median_ms":{},"simulation_p95_ms":{},"cull_median_ms":{},"cull_p95_ms":{},)json"
                                  R"json("draw_median_ms":{},"draw_p95_ms":{},"total_median_ms":{},"total_p95_ms":{},)json"
                                  R"json("sparse_dispatch":{},"dispatches":{},"direct_groups":{},"indirect_dispatches":{},"indirect_commands":1,"pixel_candidate_draws":{},"dispatch_args_x":{},"logical_pool_bytes":{},"resident_bytes":null}})json",
                                  _work._name, _work._capacity, last._counts[0], last._counts[2], last._args[1], _candidate._threadgroup,
                                  _candidate._pixel_path, blend, _work._size, _work._exposure, _work._bindless_ev?"true":"false",_work._texture.ToString(), layers,
                                  first._state_hash, last._state_hash, _samples._sim.size(),
                                  Quantile(_samples._sim, 0.5), Quantile(_samples._sim, 0.95), Quantile(_samples._cull, 0.5), Quantile(_samples._cull, 0.95),
                                  Quantile(_samples._draw, 0.5), Quantile(_samples._draw, 0.95), Quantile(_samples._total, 0.5), Quantile(_samples._total, 0.95),
                                  _candidate._sparse_dispatch ? "true" : "false", _measured_dispatches, _measured_direct_groups, _measured_indirect_dispatches,
                                  _measured_pixel_draws, last._dispatch_args.empty() ? String("null") : std::to_string(last._dispatch_args[0]), diag._logical_pool_bytes));
        }

        void Release()
        {
            _runtime.ReleaseSceneGpuVfx(_fixture->_scene->ID());
            FlushReadbacks();
        }

    private:
        Workload _work;
        Candidate _candidate;
        String _tag;
        std::ofstream _csv;
        Timings _samples;
        u64 _measured_dispatches = 0u, _measured_direct_groups = 0u, _measured_indirect_dispatches = 0u, _measured_pixel_draws = 0u;
        VfxGpuRuntime _runtime;
        std::unique_ptr<SceneFixture> _fixture;
        std::unique_ptr<RenderFixture> _view;
    };

    template<size_t N>
    void RunInterleaved(const Workload &work, const std::array<Candidate, N> &candidates, bool compare_pixels)
    {
        constexpr u32 kWarmup = 48u, kSamples = 180u;
        std::array<std::unique_ptr<PerfCase>, N> cases;
        for (u32 i = 0u; i < cases.size(); ++i)
            cases[i] = std::make_unique<PerfCase>(work, candidates[i]);
        for (u32 round = 0u; round < kWarmup; ++round)
            for (u32 order = 0u; order < cases.size(); ++order)
                cases[(round + order) % cases.size()]->Render(false);
        std::array<Receipt, N> first{}, last{};
        for (u32 i = 0u; i < cases.size(); ++i)
        {
            first[i] = cases[i]->Validate();
            if (i)
                EqualReceipts(first[0], first[i]);
        }
        Ref<const ImageCaptureCpuImage> before;
        if (compare_pixels)
            before = cases[0]->Capture("AA-before");
        // Each round visits all candidates. Every candidate occupies each
        // temporal order slot an equal number of times.
        for (u32 round = 0u; round < kSamples; ++round)
            for (u32 order = 0u; order < cases.size(); ++order)
                cases[(round + order) % cases.size()]->Measure(round, order);
        std::array<Ref<const ImageCaptureCpuImage>, N> after{};
        for (u32 i = 0u; i < cases.size(); ++i)
        {
            last[i] = cases[i]->Validate();
            if (i)
                EqualReceipts(last[0], last[i]);
            cases[i]->WriteSummary(first[i], last[i]);
            if (compare_pixels)
                after[i] = cases[i]->Capture("final");
        }
        if constexpr (N == 3u)
        if (compare_pixels)
        {
            const auto aa = ComparePixels(*before, *after[0]);
            const auto ab = ComparePixels(*after[0], *after[1]);
            const auto ac = ComparePixels(*after[0], *after[2]);
            // Preserve raw image evidence and measured error even when a candidate
            // is rejected. Equal states do not guarantee bitwise alpha accumulation
            // order; A/A illustrates the native atomic-order error floor.
            const f64 tolerance = std::min(1e-3, std::max(1e-4, aa._max * 2.0 + 1e-6));
            WriteText(s_output_root / ("perf-" + work._name + "-image-ab.json"),
                std::format(R"({{"AA_max":{},"AA_mae":{},"AB_max":{},"AB_mae":{},"AC_max":{},"AC_mae":{},"AB_different_pixels":{},"AC_different_pixels":{},"max_absolute_tolerance":{},"AB_pass":{},"AC_pass":{}}})",
                    aa._max, aa._mae, ab._max, ab._mae, ac._max, ac._mae, ab._nonzero_pixels, ac._nonzero_pixels, tolerance,
                    ab._max <= tolerance ? "true" : "false", ac._max <= tolerance ? "true" : "false"));
            s_pixel_ab_pass &= ab._max <= tolerance && ac._max <= tolerance;
        }
        for (auto &item : cases)
            item->Release();
        std::cout << "M4 interleaved performance " << work._name << " completed " << N << "x" << kSamples << " samples\n";
    }

    void RunGpuCases(NativeMessageState &messages, std::unique_ptr<D3DMessageProbe> &probe, const fs::path &native_report)
    {
        auto &graphics = GraphicsContext::Get();
        FinishGpuFrame();
        probe = std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics), messages, native_report);
        const std::array<Candidate, 3> widths{{{64u, 0u}, {128u, 0u}, {256u, 0u}}};
        RunInterleaved({65536u, 4096u, 0.02f, 1.0f, EVfxBlendMode::kAdditive, Guid::EmptyGuid(), "group-sparse"}, widths, false);
        RunInterleaved({65536u, 65536u, 0.02f, 1.0f, EVfxBlendMode::kAdditive, Guid::EmptyGuid(), "group-full"}, widths, false);
        RunInterleaved({16384u, 16384u, 0.02f, 1.0f, EVfxBlendMode::kAlpha, Guid::EmptyGuid(), "group-alpha"}, widths, false);
        const std::array<Candidate, 2> sparse{{{128u, 0u, false}, {128u, 0u, true}}};
        RunInterleaved({65536u, 4096u, 0.02f, 1.0f, EVfxBlendMode::kAdditive, Guid::EmptyGuid(), "indirect-sparse"}, sparse, false);
        RunInterleaved({65536u, 65536u, 0.02f, 1.0f, EVfxBlendMode::kAdditive, Guid::EmptyGuid(), "indirect-full"}, sparse, false);
        const auto texture = CreatePixelTexture();
        const std::array<Candidate, 3> pixels{{{128u, 0u}, {128u, 1u}, {128u, 2u}}};
        RunInterleaved({16384u, 16384u, 0.02f, 1.7f, EVfxBlendMode::kPremultiplied, texture, "pixel-low"}, pixels, true);
        RunInterleaved({16384u, 16384u, 0.24f, 1.7f, EVfxBlendMode::kPremultiplied, texture, "pixel-high"}, pixels, true);
        RunInterleaved({16384u, 16384u, 0.24f, 1.7f, EVfxBlendMode::kPremultiplied, texture, "pixel-high-bindless-ev",true}, pixels, true);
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
        Require(argc == 3 || argc == 4, "usage: VfxGpuM4PerfSmoke <fresh-output-directory> <engine-res-root> [M4-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        const auto m4_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/AiluEngine_GPU_VFX_ExecPlan/m4");
        const auto output_rel = fs::weakly_canonical(output).lexically_relative(m4_root);
        Require(!output_rel.empty() && output_rel != L"." && !output_rel.is_absolute() && *output_rel.begin() != L"..",
                "M4 performance artifacts must remain in a fresh child directory under the isolated M4 root");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuM4PerfSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuM4PerfSmoke requires a fresh artifact directory");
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
            const auto rel = seed.lexically_relative(m4_root);
            Require(!rel.empty() && !rel.is_absolute() && *rel.begin() != L".." && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing M4 artifact source");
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
        const fs::path report_path = output / L"VfxGpuM4PerfSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"native_transport":"{}",)json"
                              R"json("native_messages":{},"native_errors":0,"samples_per_case":180,"cases":22,"sparse_dispatch_ab":true,"all_pixel_ab_quality_checks_pass":{},"capacity_live":[[65536,4096],[65536,65536],[16384,16384]],"threadgroup_sizes":[64,128,256],"pixel_paths":[0,1,2],"interleaved":true,)json"
                              R"json("viewport":[1280,720],"actual_gpu_timestamp_pairs":true,"timing_debug_layer_enabled":true}})json",
                              native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_pixel_ab_pass ? "true" : "false");
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuM4PerfSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuM4PerfSmoke FAIL: " << error.what() << '\n';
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
