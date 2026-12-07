#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "Ext/stb/stb_image_write.h"

#include "Assets/AssetDatabase.h"
#include "Framework/Common/Application.h"
#include "Framework/Common/EngineConfig.h"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/ResourceMgr.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include "Render/Buffer.h"
#include "Render/Camera.h"
#include "Render/CommandBuffer.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/ImageCapture/ImageCaptureService.h"
#include "Render/ImageCapture/PngCaptureEncoder.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/RenderingData.h"
#include "Render/Shader.h"
#include "Render/ShaderInterop.h"
#include "Render/Texture.h"
#include "Render/Vfx/VfxRenderPass.h"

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
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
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

    Ref<const VfxCpuRenderSnapshot> MakeSnapshot(const Vector<VfxRendererDesc> &renderers, Vector<VfxRenderParticle> particles,
                                                 Ref<const Material> material = {}, Ref<const Texture2D> texture = {})
    {
        auto snapshot = MakeRef<VfxCpuRenderSnapshot>();
        VfxCpuEmitterPacket emitter;
        emitter._emitter_id = Guid::Generate();
        emitter._entity_identity = 0x100000001ull;
        emitter._tick = 1u;
        emitter._elapsed = 1.0 / 60.0;
        emitter._renderers = renderers;
        emitter._material_snapshots.resize(renderers.size());
        emitter._texture_snapshots.resize(renderers.size());
        for (size_t index = 0u; index < renderers.size(); ++index)
        {
            if (!renderers[index]._material_guid.IsEmpty()) emitter._material_snapshots[index] = material;
            if (!renderers[index]._texture_guid.IsEmpty()) emitter._texture_snapshots[index] = texture;
        }
        emitter._particles = std::move(particles);
        emitter._bounds = AABB::Infinity();
        for (const VfxRenderParticle &particle: emitter._particles)
        {
            AABB::Encapsulate(emitter._bounds, particle._position - Vector3f(particle._size.x, particle._size.y, 0.2f));
            AABB::Encapsulate(emitter._bounds, particle._position + Vector3f(particle._size.x, particle._size.y, 0.2f));
        }
        snapshot->_emitters.emplace_back(std::move(emitter));
        return snapshot;
    }

    VfxRenderParticle Particle(const Vector3f &position, const Vector4f &color, f32 normalized_age = 0.0f)
    {
        VfxRenderParticle particle;
        particle._position = position;
        particle._velocity = Vector3f(0.0f, 0.0f, 0.0f);
        particle._size = Vector2f(0.8f, 0.8f);
        particle._color = color;
        particle._normalized_age = normalized_age;
        particle._stable_id = 1u;
        return particle;
    }

    Ref<Texture2D> MakeAtlasTexture()
    {
        auto texture = Texture2D::Create(4u, 4u, ETextureFormat::kRGBA8UNorm, false, false);
        Require(texture != nullptr, "four-frame flipbook atlas allocation failed");
        constexpr u8 kAtlasPixels[] = {255u, 0u, 0u,   255u, 255u, 0u, 0u,   255u, 0u,   255u, 0u, 255u, 0u,   255u, 0u, 255u,
                                       255u, 0u, 0u,   255u, 255u, 0u, 0u,   255u, 0u,   255u, 0u, 255u, 0u,   255u, 0u, 255u,
                                       0u,   0u, 255u, 255u, 0u,   0u, 255u, 255u, 255u, 255u, 0u, 255u, 255u, 255u, 0u, 255u,
                                       0u,   0u, 255u, 255u, 0u,   0u, 255u, 255u, 255u, 255u, 0u, 255u, 255u, 255u, 0u, 255u};
        texture->SetPixelData(const_cast<u8 *>(kAtlasPixels), 0u);
        return texture;
    }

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
            constexpr u16 kSize = 64u;
            _color = RenderTexture::Create(kSize, kSize, "VFX raw HDR output", ERenderTargetFormat::kRGBAFloat, false, true, false);
            _device_depth = RenderTexture::Create(kSize, kSize, "VFX hardware depth", ERenderTargetFormat::kShadowMap, false, true, false);
            _scene_depth = RenderTexture::Create(kSize, kSize, "VFX opaque depth copy", ERenderTargetFormat::kRFloat, false, true, false);
            Require(_color != nullptr && _device_depth != nullptr && _scene_depth != nullptr, "synthetic VFX graph textures could not be allocated");
            _camera.OutputSize(kSize, kSize);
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
            camera_data->_ScreenParams = Vector4f(1.0f / kSize, 1.0f / kSize, kSize, kSize);
            Camera::CalculateZBUfferAndProjParams(_camera, camera_data->_ZBufferParams, camera_data->_ProjectionParams);
            camera_data->_pre_exposure_ev_texture_index = RenderConstants::kInvalidBindlessHandle;
            camera_data->_pre_exposure = 1.0f;
            _color_handle = _graph.Import(_color.get());
            _depth_handle = _graph.Import(_device_depth.get());
            if (include_scene_depth) _scene_depth_handle = _graph.Import(_scene_depth.get());
            _context._view._view_id = view_id;
            _context._view._source_camera_id = _camera.RuntimeId();
            _context._view._width = kSize;
            _context._view._height = kSize;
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

        void Record(VfxRenderPass &pass, const Ref<const VfxCpuRenderSnapshot> &snapshot)
        {
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _camera_buffer.get());
            pass.Record(_graph, _context, Vector<Ref<const VfxCpuRenderSnapshot>>{snapshot});
            const VfxRenderDiagnostics diagnostics = pass.Diagnostics();
            static u32 s_record_id = 0u;
            const fs::path diagnostics_dir = s_output_root / "diagnostics";
            fs::create_directories(diagnostics_dir);
            WriteText(diagnostics_dir / std::format("prepare-{}.json", ++s_record_id),
                      std::format("{{\"view\":{},\"draws\":{},\"particles\":{},\"upload_bytes\":{},\"culled\":{},"
                                  "\"pending\":{},\"invalid_materials\":{},\"missing\":{}}}",
                                  diagnostics._view_id, diagnostics._draws, diagnostics._particles, diagnostics._upload_bytes, diagnostics._culled_emitters,
                                  diagnostics._pending_materials, diagnostics._invalid_materials, diagnostics._missing_resources));
            if (diagnostics._draws == 0u)
            {
                const auto shader = ResourceMgr::Get().LoadAssetRef<Shader>("Shaders/hlsl/vfx_particle.alasset").Get();
                std::ofstream reflection(diagnostics_dir / std::format("shader-{}.txt", s_record_id));
                if (shader != nullptr)
                    for (i16 index = 0; index < shader->PassCount(); ++index)
                    {
                        const auto &blend = shader->PipelineBlendState(index);
                        const auto &depth = shader->PipelineDepthStencilState(index);
                        reflection << std::format("pass={} name={} blend={},{},{},{} mask={} depth_write={} depth_test={} cull={}\n", index,
                                                  shader->GetPassInfo(index)._name, static_cast<u32>(blend._src_color), static_cast<u32>(blend._dst_color),
                                                  static_cast<u32>(blend._src_alpha), static_cast<u32>(blend._dst_alpha), static_cast<u32>(blend._color_mask),
                                                  depth._b_depth_write, static_cast<u32>(depth._depth_test_func),
                                                  static_cast<u32>(shader->PipelineRasterizerState(index)._cull_mode));
                        for (const auto &[name, binding]: shader->GetBindResInfo(index, 0u))
                            reflection << name << " type=" << static_cast<u32>(binding._res_type) << '\n';
                    }
            }
        }

        bool Compile() { return _graph.Compile(); }
        bool Execute() { return _graph.Execute(GraphicsContext::Get(), _context); }
        void EndFrame() { _graph.EndFrame(); }
        Ref<const ImageCaptureCpuImage> Capture(StringView name) const { return Readback(_color.get(), name); }
        const RenderPassContext &Context() const { return _context; }
        RenderTexture *ColorTarget() const { return _color.get(); }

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

    void CheckBlendModes(VfxRenderPass &pass)
    {
        const Vector4f source(0.8f, 0.4f, 0.2f, 0.5f);
        const Pixel expected[] = {{0.5f, 0.4f, 0.4f, 1.0f}, {0.6f, 0.6f, 0.7f, 1.5f}, {0.5f, 0.4f, 0.4f, 1.0f}};
        const EVfxBlendMode modes[] = {EVfxBlendMode::kAlpha, EVfxBlendMode::kAdditive, EVfxBlendMode::kPremultiplied};
        for (u32 index = 0u; index < std::size(modes); ++index)
        {
            VfxRendererDesc renderer;
            renderer._blend = modes[index];
            renderer._sort = EVfxSortMode::kNone;
            RenderFixture fixture(20.0f);
            fixture.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), source)}));
            Require(fixture.Compile() && fixture.Execute(), "blend-mode VFX RenderGraph execution failed");
            fixture.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const auto image = fixture.Capture("blend_" + std::to_string(index));
            const Pixel pixel = ReadPixel(*image, 32u, 32u);
            Require(Near(pixel._r, expected[index]._r) && Near(pixel._g, expected[index]._g) && Near(pixel._b, expected[index]._b) &&
                            Near(pixel._a, expected[index]._a),
                    std::format("GPU blend {} actual=({},{},{},{}) expected=({},{},{},{}); draws={} pending={} invalid={} missing={}", index, pixel._r,
                                pixel._g, pixel._b, pixel._a, expected[index]._r, expected[index]._g, expected[index]._b, expected[index]._a,
                                pass.Diagnostics()._draws, pass.Diagnostics()._pending_materials, pass.Diagnostics()._invalid_materials,
                                pass.Diagnostics()._missing_resources));
            Require(pass.Diagnostics()._draws == 1u && pass.Diagnostics()._particles == 1u && pass.Diagnostics()._upload_bytes == 64u,
                    "GPU batch diagnostics do not match one-particle oracle");
        }
    }

    void CheckOrthographicZeroStretch(VfxRenderPass &pass)
    {
        VfxRendererDesc renderer;
        renderer._type = EVfxRendererType::kStretchedBillboard;
        renderer._sort = EVfxSortMode::kNone;
        RenderFixture fixture(20.0f, 3u, true, ECameraType::kOrthographic);
        fixture.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f::kZero + Vector3f(0.0f, 0.0f, 2.0f), Vector4f(0.8f, 0.6f, 0.2f, 1.0f))}));
        Require(fixture.Compile() && fixture.Execute(), "orthographic zero-velocity stretch graph failed");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const auto image = fixture.Capture("orthographic-zero-stretch");
        const Pixel center = ReadPixel(*image, 32u, 32u);
        Require(std::isfinite(center._r) && center._a > 0.9f && pass.Diagnostics()._draws == 1u,
                "zero projected velocity must fall back to a finite orthographic billboard");
    }

    void CheckNonSquareRotation(VfxRenderPass &pass)
    {
        struct PixelExtent
        {
            u32 _width;
            u32 _height;
        };
        VfxRendererDesc renderer;
        renderer._sort = EVfxSortMode::kNone;
        const Vector4f white(1.0f, 1.0f, 1.0f, 1.0f);
        const auto capture_extent = [&](f32 rotation, StringView label)
        {
            VfxRenderParticle particle = Particle(Vector3f(0.0f, 0.0f, 2.0f), white);
            particle._size = Vector2f(0.25f, 1.0f);
            particle._rotation = rotation;
            RenderFixture fixture(20.0f, 4u, true, ECameraType::kOrthographic);
            fixture.Record(pass, MakeSnapshot({renderer}, {particle}));
            Require(fixture.Compile() && fixture.Execute(), "non-square rotation VFX graph failed");
            fixture.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const auto image = fixture.Capture(label);
            u32 min_x = image->_width, min_y = image->_height, max_x = 0u, max_y = 0u, covered_pixels = 0u;
            for (u32 y = 0u; y < image->_height; ++y)
                for (u32 x = 0u; x < image->_width; ++x)
                {
                    const Pixel pixel = ReadPixel(*image, x, y);
                    if (pixel._r > 0.8f && pixel._g > 0.8f && pixel._b > 0.8f)
                    {
                        min_x = std::min(min_x, x);
                        min_y = std::min(min_y, y);
                        max_x = std::max(max_x, x);
                        max_y = std::max(max_y, y);
                        ++covered_pixels;
                    }
                }
            Require(covered_pixels > 0u && pass.Diagnostics()._draws == 1u, "non-square rotation must produce a visible GPU particle");
            return PixelExtent{max_x - min_x + 1u, max_y - min_y + 1u};
        };
        constexpr f32 kHalfPi = 1.57079632679f;
        const PixelExtent zero_extent = capture_extent(0.0f, "orthographic-nonsquare-rotation-0");
        const PixelExtent quarter_extent = capture_extent(kHalfPi, "orthographic-nonsquare-rotation-90");
        Require(zero_extent._width * 2u < zero_extent._height && quarter_extent._height * 2u < quarter_extent._width,
                "a 90-degree rotation must exchange the narrow and long raster axes");
        Require(std::abs(static_cast<i32>(zero_extent._width) - static_cast<i32>(quarter_extent._height)) <= 2 &&
                        std::abs(static_cast<i32>(zero_extent._height) - static_cast<i32>(quarter_extent._width)) <= 2,
                "rotated non-square particle extents must match the exchanged axes within rasterization tolerance");
    }

    void CheckHdrOutput(VfxRenderPass &pass)
    {
        VfxRendererDesc renderer;
        renderer._blend = EVfxBlendMode::kAdditive;
        renderer._sort = EVfxSortMode::kNone;
        RenderFixture fixture(20.0f);
        fixture.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(4.0f, 2.0f, 0.5f, 1.0f))}));
        Require(fixture.Compile() && fixture.Execute(), "HDR VFX RenderGraph execution failed");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const auto image = fixture.Capture("hdr-additive");
        const Pixel pixel = ReadPixel(*image, 32u, 32u);
        Require(pixel._r > 3.9f && pixel._g > 1.9f && pixel._b > 0.45f, "VFX must preserve HDR linear RGB above one before tone mapping");
    }

    void CheckSoftParticles(VfxRenderPass &pass)
    {
        VfxRendererDesc renderer;
        renderer._soft_particle_distance = 0.25f;
        renderer._blend = EVfxBlendMode::kAlpha;
        renderer._sort = EVfxSortMode::kNone;
        const Vector4f color(1.0f, 0.4f, 0.2f, 1.0f);
        const auto capture = [&](f32 scene_eye_depth, StringView name)
        {
            RenderFixture fixture(scene_eye_depth);
            fixture.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), color)}));
            Require(fixture.Compile() && fixture.Execute(), "soft-particle VFX RenderGraph execution failed");
            fixture.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            return fixture.Capture(name);
        };
        const Pixel far_pixel = ReadPixel(*capture(8.0f, "soft-far"), 32u, 32u);
        Require(Near(far_pixel._r, 1.0f) && Near(far_pixel._a, 1.0f), "scene depth behind the particle must retain full opacity");
        const Pixel intersection_pixel = ReadPixel(*capture(2.0625f, "soft-intersection"), 32u, 32u);
        Require(Near(intersection_pixel._r, 0.4f) && Near(intersection_pixel._g, 0.4f) && Near(intersection_pixel._b, 0.5f) &&
                        Near(intersection_pixel._a, 1.0f),
                "soft intersection source alpha 0.25 must blend RGB over the loaded opaque-alpha background");
        const Pixel occluded_pixel = ReadPixel(*capture(1.0f, "soft-occluded"), 32u, 32u);
        Require(Near(occluded_pixel._r, 0.2f) && Near(occluded_pixel._g, 0.4f) && Near(occluded_pixel._b, 0.6f) && Near(occluded_pixel._a, 1.0f),
                "a foreground surface must suppress particle contribution while preserving the loaded background RGBA");
        RenderFixture unavailable(8.0f, 9u, false);
        unavailable.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), color)}));
        Require(unavailable.Compile() && unavailable.Execute(), "soft-depth-unavailable graph did not execute");
        Require(pass.Diagnostics()._soft_depth_unavailable == 1u, "soft-particle request without a depth copy must report the unavailable input");
        unavailable.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const Pixel unavailable_pixel = ReadPixel(*unavailable.Capture("soft-depth-unavailable"), 32u, 32u);
        Require(Near(unavailable_pixel._r, 1.0f) && Near(unavailable_pixel._g, 0.4f) && Near(unavailable_pixel._b, 0.2f) && Near(unavailable_pixel._a, 1.0f),
                "unavailable soft depth must disable fade and keep the particle visible");
    }

    void CheckFlipbook(VfxRenderPass &pass, const Guid &atlas_guid, Ref<const Texture2D> atlas)
    {
        VfxRendererDesc renderer;
        renderer._type = EVfxRendererType::kFlipbook;
        renderer._texture_guid = atlas_guid;
        renderer._flipbook_columns = 2u;
        renderer._flipbook_rows = 2u;
        renderer._sort = EVfxSortMode::kNone;
        const Vector4f white(1.0f, 1.0f, 1.0f, 1.0f);
        const Pixel expected[] = {{1.0f, 0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.0f, 1.0f}, {1.0f, 1.0f, 0.0f, 1.0f}};
        for (u32 frame = 0u; frame < std::size(expected); ++frame)
        {
            RenderFixture fixture(20.0f);
            const f32 age = (static_cast<f32>(frame) + 0.1f) * 0.25f;
            fixture.Record(pass, MakeSnapshot({renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), white, age)}, {}, atlas));
            Require(fixture.Compile() && fixture.Execute(), "flipbook VFX RenderGraph execution failed");
            fixture.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const Pixel pixel = ReadPixel(*fixture.Capture("flipbook_" + std::to_string(frame)), 32u, 32u);
            Require(Near(pixel._r, expected[frame]._r, 0.04f) && Near(pixel._g, expected[frame]._g, 0.04f) && Near(pixel._b, expected[frame]._b, 0.04f) &&
                            Near(pixel._a, 1.0f, 0.04f),
                    "flipbook frame or 2x2 atlas UV orientation differs from the raw GPU oracle");
        }
    }

    void CheckTwoViews(VfxRenderPass &pass)
    {
        VfxRendererDesc renderer;
        renderer._blend = EVfxBlendMode::kAlpha;
        renderer._sort = EVfxSortMode::kNone;
        VfxRenderParticle particle = Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(1.0f, 0.0f, 0.0f, 1.0f));
        particle._size = Vector2f(0.25f, 0.25f);
        const auto snapshot = MakeSnapshot({renderer}, {particle});
        RenderFixture first(20.0f, 0x101u), second(20.0f, 0x202u, true, ECameraType::kPerspective, Vector3f(0.8f, 0.0f, 0.0f));
        first.Record(pass, snapshot);
        second.Record(pass, snapshot);
        Require(first.Compile() && second.Compile(), "two-view VFX RenderGraphs did not compile");
        Require(first.Execute() && second.Execute(), "two-view VFX RenderGraphs did not execute");
        first.EndFrame();
        second.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const Pixel first_pixel = ReadPixel(*first.Capture("multiview_101"), 32u, 32u);
        const auto second_image = second.Capture("multiview_202");
        const Pixel second_center = ReadPixel(*second_image, 32u, 32u);
        u32 red_pixels = 0u;
        for (u32 y = 0u; y < second_image->_height; ++y)
            for (u32 x = 0u; x < second_image->_width; ++x)
            {
                const Pixel pixel = ReadPixel(*second_image, x, y);
                if (pixel._r > 0.9f && pixel._g < 0.1f) ++red_pixels;
            }
        Require(first_pixel._r > 0.9f && first_pixel._g < 0.1f && Near(second_center._r, 0.2f) && Near(second_center._g, 0.4f) && red_pixels > 0u,
                "two camera views must retain distinct camera constants and independent GPU instance uploads");
        Require(snapshot->_emitters.front()._tick == 1u && snapshot->_emitters.front()._particles.size() == 1u,
                "multi-view rendering must only consume the same immutable simulation snapshot");
        Require(pass.Diagnostics()._view_id == 0x202u && pass.Diagnostics()._particles == 1u,
                "per-view VFX diagnostics must identify the second camera and its one-particle draw");
    }

    void RunGpuCases(NativeMessageState &native_messages, std::unique_ptr<D3DMessageProbe> &native_probe, const fs::path &native_report)
    {
        NativeMessageState startup_messages;
        auto &context = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        auto startup_probe =
                std::make_unique<D3DMessageProbe>(context, startup_messages, s_output_root / "D3D12StartupFlush.json", "fixture_startup_upload_flush");
        Ref<Texture2D> atlas = MakeAtlasTexture();
        GraphicsContext::Get().CreateResourceSync(atlas.get());
        const auto atlas_asset = ResourceMgr::Get().Authoring().Create("project://Textures/VfxAtlas.altex", std::static_pointer_cast<Object>(atlas), false);
        Require(atlas_asset._success, "could not register owned flipbook atlas fixture");
        const Guid atlas_guid = atlas_asset._guid;
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
        startup_probe->Finish();
        startup_probe.reset();
        Require(startup_messages._native_errors == 0u, "native startup upload flush contains an error; inspect startup message log");
        native_probe = std::make_unique<D3DMessageProbe>(context, native_messages, native_report);
        VfxRenderPass pass;
        CheckBlendModes(pass);
        CheckHdrOutput(pass);
        CheckSoftParticles(pass);
        CheckOrthographicZeroStretch(pass);
        CheckNonSquareRotation(pass);
        CheckFlipbook(pass, atlas_guid, std::static_pointer_cast<const Texture2D>(atlas));
        CheckTwoViews(pass);
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Require(!fs::exists(s_output_root / "memory-only-captures"), "memory-sink readback must not create a disk capture directory");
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
        Require(argc == 3, "usage: VfxRenderSmoke <fresh-output-directory> <engine-res-root>");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxRenderSmoke artifacts must remain on the isolated F: test volume");
        Require(engine_res.root_name() == fs::path(L"F:"), "VfxRenderSmoke engine resources must come from the isolated F: worktree");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxRenderSmoke requires a fresh artifact directory");
        s_output_root = output;
        fs::create_directories(output / L"Engine");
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
        FrameResourceManager::Get().NewFrame(
            FrameResourceManager::Get().GetActiveFrameId() == ~u64(0) ? 0u : FrameResourceManager::Get().GetActiveFrameId() + 1u);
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
        const fs::path report_path = output / L"VfxRenderSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(
                R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"pso_compilation":"synchronous","native_capture_transport":"{}",)json"
                R"json("native_messages":{},"cache_miss_warnings":{},"fixture_clear_warnings":{},"scope":"vfx_execution_after_startup_before_device_teardown","native_errors":0,"captures":17,"render_modes":["alpha","additive","premultiplied"],)json"
                R"json("hdr":true,"soft_particle":"far+intersection+front+unavailable-depth","flipbook":"2x2 four-frame atlas",)json"
                R"json("raw_target":"RGBA32F linear","png_preview":"tone-mapped","two_view_upload_isolation":true,)json"
                R"json("two_distinct_camera_views":true,"zero_velocity_orthographic":true,"nonsquare_rotation_extent_swap":true,)json"
                R"json("scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, cache_miss_warnings,
                native_messages._fixture_clear_warnings);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxRenderSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxRenderSmoke FAIL: " << error.what() << '\n';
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
