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
#include "Render/Vfx/VfxRenderPass.h"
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

    Ref<const VfxCpuRenderSnapshot> MakeSnapshot(const Vector<VfxRendererDesc> &renderers, Vector<VfxRenderParticle> particles,
                                                 Ref<const Material> material = {}, Ref<const Texture2D> texture = {}, Ref<const Mesh> mesh = {})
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
        emitter._mesh_snapshots.resize(renderers.size());
        for (size_t index = 0u; index < renderers.size(); ++index)
        {
            if (!renderers[index]._material_guid.IsEmpty()) emitter._material_snapshots[index] = material;
            if (!renderers[index]._texture_guid.IsEmpty()) emitter._texture_snapshots[index] = texture;
            if (!renderers[index]._mesh_guid.IsEmpty()) emitter._mesh_snapshots[index] = mesh;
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
            Record(pass, Vector<Ref<const VfxCpuRenderSnapshot>>{snapshot});
        }

        void Record(VfxRenderPass &pass, const Vector<Ref<const VfxCpuRenderSnapshot>> &snapshots)
        {
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _camera_buffer.get());
            pass.Record(_graph, _context, snapshots);
            const VfxRenderDiagnostics diagnostics = pass.Diagnostics();
            static u32 s_record_id = 0u;
            const fs::path diagnostics_dir = s_output_root / "diagnostics";
            fs::create_directories(diagnostics_dir);
            WriteText(diagnostics_dir / std::format("prepare-{}.json", ++s_record_id),
                      std::format("{{\"view\":{},\"draws\":{},\"particles\":{},\"upload_bytes\":{},\"culled\":{},"
                                  "\"pending\":{},\"invalid_materials\":{},\"missing\":{},\"trail_points\":{},\"trail_vertices\":{},"
                                  "\"trail_indices\":{},\"invalid_trail_points\":{},\"dropped_trail_points\":{},\"degenerate_trail_segments\":{}}}",
                                  diagnostics._view_id, diagnostics._draws, diagnostics._particles, diagnostics._upload_bytes, diagnostics._culled_emitters,
                                  diagnostics._pending_materials, diagnostics._invalid_materials, diagnostics._missing_resources, diagnostics._trail_points,
                                  diagnostics._trail_vertices, diagnostics._trail_indices, diagnostics._invalid_trail_points,
                                  diagnostics._budget_dropped_trail_points, diagnostics._degenerate_trail_segments));
            if (diagnostics._draws == 0u)
            {
                const auto shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/vfx_particle.alasset").Get();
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

    Ref<Mesh> MakeMeshFixture(bool include_uvs = true)
    {
        HeapVector<Vector3f, EMemoryTag::kResource> vertices = {
                {-0.5f, -0.5f, 0.0f}, {-0.5f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.0f}, {0.5f, -0.5f, 0.0f},
                {-0.5f, 0.0f, -0.5f}, {-0.5f, 0.0f, 0.5f}, {0.5f, 0.0f, 0.5f}, {0.5f, 0.0f, -0.5f}};
        HeapVector<Vector2f, EMemoryTag::kResource> uvs = {
                {0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f},
                {0.0f, 1.0f}, {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}};
        HeapVector<HeapVector<u32, EMemoryTag::kResource>, EMemoryTag::kResource> submeshes = {
                {0u, 1u, 2u, 0u, 2u, 3u}, {4u, 5u, 6u, 4u, 6u, 7u}};
        if (!include_uvs)
        {
            uvs.clear();
        }
        auto mesh = Mesh::CreateFromData(include_uvs ? "VFX owned two-plane mesh" : "VFX owned no-UV mesh", std::move(vertices), {}, {},
                                         std::move(uvs), std::move(submeshes), AABB(Vector3f(-0.5f), Vector3f(0.5f)), false);
        Require(mesh != nullptr && mesh->SubmeshCount() == 2u, "owned VFX mesh fixture creation failed");
        return mesh;
    }

    VfxRendererDesc MeshRenderer()
    {
        VfxRendererDesc renderer;
        renderer._type = EVfxRendererType::kMesh;
        renderer._mesh_guid = Guid("d5d415bf-e429-4690-93be-bcfcad000001");
        renderer._sort = EVfxSortMode::kNone;
        return renderer;
    }

    Ref<const ImageCaptureCpuImage> CaptureMesh(VfxRenderPass &pass, const VfxRendererDesc &renderer, const VfxRenderParticle &particle,
                                               Ref<const Mesh> mesh, StringView label)
    {
        RenderFixture fixture(20.0f, 0x301u, true, ECameraType::kOrthographic);
        fixture.Record(pass, MakeSnapshot({renderer}, {particle}, {}, {}, std::move(mesh)));
        Require(fixture.Compile() && fixture.Execute(), "mesh VFX RenderGraph execution failed");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        return fixture.Capture(label);
    }

    struct MeshPixelExtent
    {
        u32 _width;
        u32 _height;
        u32 _covered;
    };

    MeshPixelExtent WhiteExtent(const ImageCaptureCpuImage &image)
    {
        u32 min_x = image._width, min_y = image._height, max_x = 0u, max_y = 0u, covered = 0u;
        for (u32 y = 0u; y < image._height; ++y)
        {
            for (u32 x = 0u; x < image._width; ++x)
            {
                const Pixel pixel = ReadPixel(image, x, y);
                Require(std::isfinite(pixel._r) && std::isfinite(pixel._g) && std::isfinite(pixel._b) && std::isfinite(pixel._a),
                        "mesh raster output contains a non-finite channel");
                if (pixel._r > 0.9f && pixel._g > 0.9f && pixel._b > 0.9f)
                {
                    min_x = std::min(min_x, x);
                    min_y = std::min(min_y, y);
                    max_x = std::max(max_x, x);
                    max_y = std::max(max_y, y);
                    ++covered;
                }
            }
        }
        Require(covered > 0u, "mesh raster must contain actual white geometry pixels");
        return {max_x - min_x + 1u, max_y - min_y + 1u, covered};
    }

    void RequireSwapped(const MeshPixelExtent &first, const MeshPixelExtent &second)
    {
        Require(first._height > first._width * 2u && second._width > second._height * 2u,
                "mesh rotation or velocity alignment must exchange the narrow and long raster axes");
        Require(std::abs(static_cast<i32>(first._width) - static_cast<i32>(second._height)) <= 2 &&
                        std::abs(static_cast<i32>(first._height) - static_cast<i32>(second._width)) <= 2,
                "mesh transformed raster extents differ from the expected exchanged axes");
    }

    void CheckMeshBlendAndHdr(VfxRenderPass &pass, const Ref<Mesh> &mesh)
    {
        const Pixel expected[] = {{0.5f, 0.4f, 0.4f, 1.0f}, {0.6f, 0.6f, 0.7f, 1.5f}, {0.5f, 0.4f, 0.4f, 1.0f}};
        const EVfxBlendMode modes[] = {EVfxBlendMode::kAlpha, EVfxBlendMode::kAdditive, EVfxBlendMode::kPremultiplied};
        for (u32 index = 0u; index < std::size(modes); ++index)
        {
            auto renderer = MeshRenderer();
            renderer._blend = modes[index];
            const auto image = CaptureMesh(pass, renderer, Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(0.8f, 0.4f, 0.2f, 0.5f)),
                                           mesh, "mesh-blend-" + std::to_string(index));
            const Pixel pixel = ReadPixel(*image, 32u, 32u);
            Require(Near(pixel._r, expected[index]._r) && Near(pixel._g, expected[index]._g) && Near(pixel._b, expected[index]._b) &&
                            Near(pixel._a, expected[index]._a), "mesh blend output differs from the independent loaded-background RGBA oracle");
            Require(pass.Diagnostics()._draws == 1u && pass.Diagnostics()._particles == 1u && pass.Diagnostics()._upload_bytes == 64u,
                    "one mesh particle must use one instanced draw and one instance record");
        }
        auto renderer = MeshRenderer();
        renderer._blend = EVfxBlendMode::kAdditive;
        const auto image = CaptureMesh(pass, renderer, Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(4.0f, 2.0f, 0.5f, 1.0f)), mesh, "mesh-hdr");
        const Pixel pixel = ReadPixel(*image, 32u, 32u);
        Require(Near(pixel._r, 4.2f) && Near(pixel._g, 2.4f) && Near(pixel._b, 1.1f) && Near(pixel._a, 2.0f),
                "mesh additive output must preserve unclipped linear HDR before tone mapping");
    }

    void CheckMeshTransforms(VfxRenderPass &pass, const Ref<Mesh> &mesh)
    {
        auto renderer = MeshRenderer();
        auto particle = Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(1.0f));
        particle._size = Vector2f(0.25f, 1.0f);
        const MeshPixelExtent upright = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-world-upright"));
        particle._rotation = 1.57079632679f;
        const MeshPixelExtent spin = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-particle-spin90"));
        RequireSwapped(upright, spin);
        particle._rotation = 0.0f;
        renderer._mesh_rotation_degrees.z = 90.0f;
        const MeshPixelExtent euler = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-euler-z90"));
        RequireSwapped(upright, euler);
        renderer._mesh_rotation_degrees.z = 0.0f;
        renderer._mesh_scale = Vector3f(2.0f, 0.5f, 1.0f);
        const MeshPixelExtent scaled = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-nonuniform-scale"));
        Require(std::abs(static_cast<i32>(scaled._width) - static_cast<i32>(scaled._height)) <= 2 &&
                        scaled._width > upright._width && scaled._height < upright._height,
                "mesh output must independently scale the authored X/Y size axes");
        renderer._mesh_scale = Vector3f(1.0f);
        renderer._mesh_submesh = 1u;
        renderer._mesh_rotation_degrees.x = 90.0f;
        particle._size = Vector2f(0.5f, 1.5f);
        const MeshPixelExtent z_size = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-submesh-xz-size-mapping"));
        Require(z_size._width >= 6u && std::abs(static_cast<i32>(z_size._width) - static_cast<i32>(z_size._height)) <= 2,
                "rotated XZ submesh must map mesh Z scale from particle size.x rather than size.y");
        renderer._mesh_submesh = 0u;
        renderer._mesh_rotation_degrees = Vector3f(0.0f);
        renderer._mesh_alignment = EVfxMeshAlignment::kVelocity;
        particle._size = Vector2f(0.25f, 1.0f);
        particle._velocity = Vector3f(2.0f, 0.0f, 0.0f);
        const MeshPixelExtent velocity_x = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-velocity-x"));
        RequireSwapped(upright, velocity_x);
        particle._velocity = Vector3f(0.0f);
        const MeshPixelExtent zero_velocity = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, "mesh-zero-velocity"));
        Require(zero_velocity._width == upright._width && zero_velocity._height == upright._height && zero_velocity._covered == upright._covered,
                "zero velocity mesh alignment must retain the finite world-aligned shape");
        renderer._mesh_submesh = 1u;
        particle._size = Vector2f(0.5f, 1.5f);
        for (const f32 direction: {1.0f, -1.0f})
        {
            particle._velocity = Vector3f(0.0f, 0.0f, direction);
            const auto label = direction > 0.0f ? "mesh-parallel-positive-z" : "mesh-parallel-negative-z";
            const MeshPixelExtent parallel = WhiteExtent(*CaptureMesh(pass, renderer, particle, mesh, label));
            Require(parallel._width >= 6u && std::abs(static_cast<i32>(parallel._width) - static_cast<i32>(parallel._height)) <= 2,
                    "velocity parallel to the regular reference axis must use a stable finite alternative basis");
        }
    }

    void CheckMeshRejections(VfxRenderPass &pass, const Ref<Mesh> &mesh, const Ref<Mesh> &no_uv_mesh)
    {
        auto renderer = MeshRenderer();
        const auto particle = Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(1.0f));
        const auto missing = CaptureMesh(pass, renderer, particle, {}, "mesh-missing-resource");
        Require(pass.Diagnostics()._draws == 0u && pass.Diagnostics()._missing_resources == 1u,
                "an unresolved mesh must report a missing resource and submit no draw");
        renderer._mesh_submesh = 2u;
        const auto invalid = CaptureMesh(pass, renderer, particle, mesh, "mesh-missing-submesh");
        Require(pass.Diagnostics()._draws == 0u && pass.Diagnostics()._invalid_materials == 1u,
                "an absent submesh must reject the output rather than silently draw submesh zero");
        renderer._mesh_submesh = 0u;
        const auto missing_uv = CaptureMesh(pass, renderer, particle, no_uv_mesh, "mesh-missing-uv-stream");
        Require(pass.Diagnostics()._draws == 0u && pass.Diagnostics()._invalid_materials == 1u && pass.Diagnostics()._pending_materials == 0u,
                "a ready mesh lacking the shader UV input must reject before recording a native draw");
        for (const auto &image: {missing, invalid, missing_uv})
        {
            const Pixel pixel = ReadPixel(*image, 32u, 32u);
            Require(Near(pixel._r, 0.2f) && Near(pixel._g, 0.4f) && Near(pixel._b, 0.6f) && Near(pixel._a, 1.0f),
                    "rejected mesh output must leave the actual loaded background unchanged");
        }
    }

    void CheckMeshInstancing(VfxRenderPass &pass, const Ref<Mesh> &mesh)
    {
        const auto renderer = MeshRenderer();
        Vector<VfxRenderParticle> particles = {
                Particle(Vector3f(-1.0f, 0.0f, 2.0f), Vector4f(1.0f, 0.0f, 0.0f, 1.0f)),
                Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(0.0f, 1.0f, 0.0f, 1.0f)),
                Particle(Vector3f(1.0f, 0.0f, 2.0f), Vector4f(0.0f, 0.0f, 1.0f, 1.0f))};
        for (u32 index = 0u; index < particles.size(); ++index)
        {
            particles[index]._size = Vector2f(0.4f, 0.4f);
            particles[index]._stable_id = index + 1u;
        }
        for (const bool preceding_batch: {false, true})
        {
            auto snapshot = MakeRef<VfxCpuRenderSnapshot>(*MakeSnapshot({renderer}, particles, {}, {}, mesh));
            if (preceding_batch)
            {
                VfxRendererDesc billboard;
                billboard._sort = EVfxSortMode::kNone;
                // Its farther depth sorts this different record before the mesh batch, making the mesh base instance one.
                const auto prefix = MakeSnapshot({billboard}, {Particle(Vector3f(0.0f, 1.0f, 4.0f), Vector4f(1.0f, 1.0f, 0.0f, 1.0f))});
                snapshot->_emitters.insert(snapshot->_emitters.begin(), prefix->_emitters.front());
            }
            RenderFixture fixture(20.0f, 0x303u, true, ECameraType::kOrthographic);
            fixture.Record(pass, snapshot);
            const u32 records = preceding_batch ? 4u : 3u;
            Require(pass.Diagnostics()._draws == (preceding_batch ? 2u : 1u) && pass.Diagnostics()._particles == records &&
                            pass.Diagnostics()._upload_bytes == 64u * records,
                    "three mesh particles must use one indexed instanced draw and three instance records");
            Require(fixture.Compile() && fixture.Execute(), "multi-instance mesh graph failed");
            fixture.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const auto image = fixture.Capture(preceding_batch ? "mesh-three-instances-nonzero-base" : "mesh-three-instances");
            const Pixel red = ReadPixel(*image, 16u, 32u);
            const Pixel green = ReadPixel(*image, 32u, 32u);
            const Pixel blue = ReadPixel(*image, 48u, 32u);
            Require(Near(red._r, 1.0f) && Near(red._g, 0.0f) && Near(red._b, 0.0f) && Near(red._a, 1.0f) &&
                            Near(green._r, 0.0f) && Near(green._g, 1.0f) && Near(green._b, 0.0f) && Near(green._a, 1.0f) &&
                            Near(blue._r, 0.0f) && Near(blue._g, 0.0f) && Near(blue._b, 1.0f) && Near(blue._a, 1.0f),
                    "SV_InstanceID plus batch base must rasterize all three distinct mesh positions and colors");
            Require(snapshot->_emitters.back()._particles.size() == 3u && snapshot->_emitters.back()._tick == 1u,
                    "multi-instance drawing only consumes the immutable simulation records");
        }
    }

    void CheckMeshOutputComposition(VfxRenderPass &pass, const Ref<Mesh> &mesh)
    {
        auto renderer = MeshRenderer();
        renderer._blend = EVfxBlendMode::kAdditive;
        VfxRendererDesc billboard;
        billboard._blend = EVfxBlendMode::kAdditive;
        billboard._sort = EVfxSortMode::kNone;
        const auto snapshot = MakeSnapshot({billboard, renderer}, {Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(0.4f, 0.2f, 0.1f, 1.0f))},
                                            {}, {}, mesh);
        RenderFixture fixture(20.0f, 0x302u, true, ECameraType::kOrthographic);
        fixture.Record(pass, snapshot);
        Require(pass.Diagnostics()._draws == 2u && pass.Diagnostics()._particles == 1u && pass.Diagnostics()._upload_bytes == 128u,
                "billboard and mesh outputs share one simulation particle while uploading their two draw records");
        Require(fixture.Compile() && fixture.Execute(), "combined billboard and mesh graph failed");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const auto image = fixture.Capture("mesh-billboard-composition");
        const Pixel pixel = ReadPixel(*image, 32u, 32u);
        Require(Near(pixel._r, 1.0f) && Near(pixel._g, 0.8f) && Near(pixel._b, 0.8f) && Near(pixel._a, 3.0f),
                "combined outputs must both contribute exactly once to the actual HDR target");
        Require(snapshot->_emitters.front()._tick == 1u && snapshot->_emitters.front()._particles.size() == 1u,
                "render composition must not mutate the shared simulation packet");
    }

    void CheckMeshTwoViews(VfxRenderPass &pass, Ref<Mesh> mesh)
    {
        const std::weak_ptr<Mesh> weak_mesh = mesh;
        {
            auto renderer = MeshRenderer();
            auto particle = Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(1.0f, 0.0f, 0.0f, 1.0f));
            particle._size = Vector2f(0.25f, 0.25f);
            Ref<const VfxCpuRenderSnapshot> snapshot = MakeSnapshot({renderer}, {particle}, {}, {}, mesh);
            RenderFixture first(20.0f, 0x401u), second(20.0f, 0x402u, true, ECameraType::kPerspective, Vector3f(0.8f, 0.0f, 0.0f));
            first.Record(pass, snapshot);
            second.Record(pass, snapshot);
            snapshot.reset();
            mesh.reset();
            Require(!weak_mesh.expired(), "prepared mesh draws must retain geometry after producer snapshot and owner references are released");
            Require(first.Compile() && second.Compile() && first.Execute() && second.Execute(), "two-view pinned mesh graphs failed");
            first.EndFrame();
            second.EndFrame();
            GraphicsContext::Get().EndFrame();
            GraphicsContext::Get().WaitForGpu();
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const Pixel first_center = ReadPixel(*first.Capture("mesh-multiview-401"), 32u, 32u);
            const auto second_image = second.Capture("mesh-multiview-402");
            const Pixel second_center = ReadPixel(*second_image, 32u, 32u);
            u32 red_pixels = 0u;
            for (u32 y = 0u; y < second_image->_height; ++y)
            {
                for (u32 x = 0u; x < second_image->_width; ++x)
                {
                    const Pixel pixel = ReadPixel(*second_image, x, y);
                    if (pixel._r > 0.9f && pixel._g < 0.1f)
                    {
                        ++red_pixels;
                    }
                }
            }
            Require(first_center._r > 0.9f && first_center._g < 0.1f && Near(second_center._r, 0.2f) && Near(second_center._g, 0.4f) && red_pixels > 0u,
                    "two mesh views must preserve their different cameras, instance uploads and pinned geometry");
            Require(pass.Diagnostics()._view_id == 0x402u && pass.Diagnostics()._particles == 1u && pass.Diagnostics()._draws == 1u,
                    "second mesh view diagnostics must retain one shared particle and its own view identity");
        }
        Require(weak_mesh.expired(), "owned Mesh must be released after both completed view graphs and fixtures are destroyed");
    }

    VfxRendererDesc TrailRenderer(const Vector4f &color = Vector4f(1.0f))
    {
        VfxRendererDesc renderer;
        renderer._type = EVfxRendererType::kTrail;
        renderer._sort = EVfxSortMode::kNone;
        renderer._trail._width = 0.4f;
        renderer._trail._color_over_age._keys = {{0.0f, color}, {1.0f, color}};
        return renderer;
    }

    Vector<VfxTrailPoint> HorizontalTrail()
    {
        return {{{-0.75f, 0.0f, 2.0f}, 0.0, 0.0, false}, {{0.75f, 0.0f, 2.0f}, 0.25, 1.5, false}};
    }

    Ref<const VfxCpuRenderSnapshot> TrailSnapshot(const VfxRendererDesc &renderer, Vector<VfxTrailPoint> points)
    {
        auto snapshot = MakeRef<VfxCpuRenderSnapshot>(*MakeSnapshot({renderer}, {}));
        auto &emitter = snapshot->_emitters.front();
        emitter._elapsed = 0.5;
        emitter._trail_points.resize(1u);
        emitter._trail_points.front() = std::move(points);
        emitter._bounds = AABB::Infinity();
        for (const auto &point: emitter._trail_points.front())
        {
            AABB::Encapsulate(emitter._bounds, point._position - Vector3f(renderer._trail._width));
            AABB::Encapsulate(emitter._bounds, point._position + Vector3f(renderer._trail._width));
        }
        return snapshot;
    }

    Ref<const ImageCaptureCpuImage> CaptureTrail(VfxRenderPass &pass, const VfxRendererDesc &renderer, Vector<VfxTrailPoint> points,
                                                StringView name, f32 opaque_depth = 20.0f, bool include_depth = true,
                                                ECameraType camera_type = ECameraType::kOrthographic)
    {
        RenderFixture fixture(opaque_depth, 0x501u, include_depth, camera_type);
        fixture.Record(pass, TrailSnapshot(renderer, std::move(points)));
        Require(fixture.Compile() && fixture.Execute(), "Trail RenderGraph executes");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        return fixture.Capture(name);
    }

    void RequireTrailPixel(const Pixel &actual, const Pixel &expected, StringView message)
    {
        Require(Near(actual._r, expected._r) && Near(actual._g, expected._g) && Near(actual._b, expected._b) && Near(actual._a, expected._a), message);
    }

    void CheckTrailBlendAndHdr(VfxRenderPass &pass)
    {
        const EVfxBlendMode modes[] = {EVfxBlendMode::kAlpha, EVfxBlendMode::kAdditive, EVfxBlendMode::kPremultiplied};
        const Pixel expected[] = {{0.5f, 0.4f, 0.4f, 1.0f}, {0.6f, 0.6f, 0.7f, 1.5f}, {0.5f, 0.4f, 0.4f, 1.0f}};
        for (u32 index = 0u; index < 3u; ++index)
        {
            auto renderer = TrailRenderer(Vector4f(0.8f, 0.4f, 0.2f, 0.5f));
            renderer._blend = modes[index];
            const auto image = CaptureTrail(pass, renderer, HorizontalTrail(), std::format("trail-blend-{}", index));
            RequireTrailPixel(ReadPixel(*image, 32u, 32u), expected[index], "Trail RGBA equals independently calculated blend oracle");
            const auto diagnostics = pass.Diagnostics();
            Require(diagnostics._particles == 0u && diagnostics._draws == 1u && diagnostics._trail_points == 2u &&
                            diagnostics._trail_vertices == 4u && diagnostics._trail_indices == 6u && diagnostics._upload_bytes == 184u,
                    "zero-particle Trail uploads only four native vertices and six indices, with no dummy instance payload");
        }
        auto renderer = TrailRenderer(Vector4f(4.0f, 2.0f, 0.5f, 1.0f));
        renderer._blend = EVfxBlendMode::kAdditive;
        const auto image = CaptureTrail(pass, renderer, HorizontalTrail(), "trail-hdr-additive");
        RequireTrailPixel(ReadPixel(*image, 32u, 32u), Pixel{4.2f, 2.4f, 1.1f, 2.0f}, "Trail preserves HDR linear radiance before tonemapping");
    }

    void CheckTrailSoftDepth(VfxRenderPass &pass)
    {
        auto renderer = TrailRenderer(Vector4f(1.0f, 0.4f, 0.2f, 1.0f));
        renderer._soft_particle_distance = 0.25f;
        const f32 depths[] = {8.0f, 2.0625f, 1.0f};
        const Pixel expected[] = {{1.0f, 0.4f, 0.2f, 1.0f}, {0.4f, 0.4f, 0.5f, 1.0f}, {0.2f, 0.4f, 0.6f, 1.0f}};
        for (u32 index = 0u; index < 3u; ++index)
        {
            const auto image = CaptureTrail(pass, renderer, HorizontalTrail(), std::format("trail-soft-{}", index), depths[index], true,
                                             ECameraType::kPerspective);
            RequireTrailPixel(ReadPixel(*image, 32u, 32u), expected[index], "Trail soft depth follows eye-space intersection oracle");
        }
        const auto unavailable = CaptureTrail(pass, renderer, HorizontalTrail(), "trail-soft-unavailable", 8.0f, false, ECameraType::kPerspective);
        RequireTrailPixel(ReadPixel(*unavailable, 32u, 32u), expected[0], "missing depth disables fade without losing Trail");
        Require(pass.Diagnostics()._soft_depth_unavailable == 1u, "Trail missing soft depth is explicitly diagnosed");
    }

    void CheckTrailAxesAndTeleport(VfxRenderPass &pass)
    {
        auto renderer = TrailRenderer();
        renderer._trail._width = 0.25f;
        const auto horizontal = CaptureTrail(pass, renderer, HorizontalTrail(), "trail-horizontal");
        const auto vertical = CaptureTrail(pass, renderer, {{{0.0f, -0.75f, 2.0f}, 0.0, 0.0, false},
                                                           {{0.0f, 0.75f, 2.0f}, 0.25, 1.5, false}}, "trail-vertical");
        const auto horizontal_extent = WhiteExtent(*horizontal);
        const auto vertical_extent = WhiteExtent(*vertical);
        Require(horizontal_extent._width > horizontal_extent._height * 3u && vertical_extent._height > vertical_extent._width * 3u,
                "world horizontal/vertical centerlines rasterize along their actual long axes");
        Require(std::abs(static_cast<i32>(horizontal_extent._width) - static_cast<i32>(vertical_extent._height)) <= 1 &&
                        std::abs(static_cast<i32>(horizontal_extent._height) - static_cast<i32>(vertical_extent._width)) <= 1,
                "rotating the world path by ninety degrees exchanges its raster extents");
        const auto red = TrailRenderer(Vector4f(1.0f, 0.0f, 0.0f, 1.0f));
        const auto broken = CaptureTrail(pass, red, {{{-1.0f, 0.0f, 2.0f}, 0.0, 0.0, false}, {{-0.6f, 0.0f, 2.0f}, 0.1, 0.4, false},
                                                    {{0.6f, 0.0f, 2.0f}, 0.2, 0.4, true}, {{1.0f, 0.0f, 2.0f}, 0.3, 0.8, false}},
                                         "trail-teleport-break");
        RequireTrailPixel(ReadPixel(*broken, 19u, 32u), Pixel{1.0f, 0.0f, 0.0f, 1.0f}, "first Teleport segment remains visible");
        RequireTrailPixel(ReadPixel(*broken, 44u, 32u), Pixel{1.0f, 0.0f, 0.0f, 1.0f}, "second Teleport segment remains visible");
        RequireTrailPixel(ReadPixel(*broken, 32u, 32u), Pixel{0.2f, 0.4f, 0.6f, 1.0f}, "Teleport gap contains no giant connecting triangle");
        Require(pass.Diagnostics()._trail_vertices == 8u && pass.Diagnostics()._trail_indices == 12u,
                "Teleport gap draws exactly two disconnected quads");
    }

    void CheckTrailMixedOutputs(VfxRenderPass &pass, const Ref<Mesh> &mesh)
    {
        auto trail = TrailRenderer(Vector4f(0.4f, 0.2f, 0.1f, 1.0f));
        trail._blend = EVfxBlendMode::kAdditive;
        auto mesh_renderer = MeshRenderer();
        mesh_renderer._blend = EVfxBlendMode::kAdditive;
        VfxRendererDesc billboard;
        billboard._sort = EVfxSortMode::kNone;
        billboard._blend = EVfxBlendMode::kAdditive;
        auto snapshot = MakeRef<VfxCpuRenderSnapshot>(*MakeSnapshot({billboard, mesh_renderer, trail},
                {Particle(Vector3f(0.0f, 0.0f, 2.0f), Vector4f(0.4f, 0.2f, 0.1f, 1.0f))}, {}, {}, mesh));
        auto &packet = snapshot->_emitters.front();
        packet._elapsed = 0.5;
        packet._trail_points.resize(3u);
        packet._trail_points[2] = HorizontalTrail();
        RenderFixture fixture(20.0f, 0x502u, true, ECameraType::kOrthographic);
        fixture.Record(pass, snapshot);
        const auto diagnostics = pass.Diagnostics();
        Require(diagnostics._particles == 1u && diagnostics._draws == 3u && diagnostics._trail_points == 2u && diagnostics._trail_vertices == 4u &&
                        diagnostics._trail_indices == 6u && diagnostics._upload_bytes == 312u,
                "billboard/Mesh/Trail share one packet and one particle, with separate actual draw uploads");
        Require(fixture.Compile() && fixture.Execute(), "mixed output graph executes");
        fixture.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        RequireTrailPixel(ReadPixel(*fixture.Capture("trail-mixed-three-outputs"), 32u, 32u), Pixel{1.4f, 1.0f, 0.9f, 4.0f},
                          "each mixed output contributes once to actual RGBA");
        Require(packet._tick == 1u && packet._particles.size() == 1u && packet._trail_points[2].size() == 2u,
                "three render outputs do not mutate simulation values");
    }

    void CheckTrailTwoViewsOwnership(VfxRenderPass &pass)
    {
        const auto renderer = TrailRenderer(Vector4f(1.0f, 0.0f, 0.0f, 1.0f));
        Ref<const VfxCpuRenderSnapshot> snapshot = TrailSnapshot(renderer, {{{0.0f, -0.6f, 2.0f}, 0.0, 0.0, false},
                                                                          {{0.0f, 0.6f, 2.0f}, 0.25, 1.2, false}});
        const std::weak_ptr<const VfxCpuRenderSnapshot> producer = snapshot;
        RenderFixture first(20.0f, 0x601u), second(20.0f, 0x602u, true, ECameraType::kPerspective, Vector3f(0.8f, 0.0f, 0.0f));
        first.Record(pass, snapshot);
        second.Record(pass, snapshot);
        Require(snapshot->_emitters.front()._particles.empty() && snapshot->_emitters.front()._tick == 1u &&
                        snapshot->_emitters.front()._trail_points.front().size() == 2u, "two Views only consume one immutable Trail centerline");
        snapshot.reset();
        Require(producer.expired(), "prepared Trail geometry owns uploaded values independently of the producer snapshot");
        Require(first.Compile() && second.Compile() && first.Execute() && second.Execute(), "two distinct Trail View graphs execute after producer release");
        first.EndFrame();
        second.EndFrame();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
        const auto first_image = first.Capture("trail-multiview-601");
        const auto second_image = second.Capture("trail-multiview-602");
        RequireTrailPixel(ReadPixel(*first_image, 32u, 32u), Pixel{1.0f, 0.0f, 0.0f, 1.0f}, "first View retains its centered Trail geometry");
        RequireTrailPixel(ReadPixel(*second_image, 32u, 32u), Pixel{0.2f, 0.4f, 0.6f, 1.0f}, "shifted second camera leaves its center uncovered");
        u32 red_pixels = 0u;
        for (u32 y = 0u; y < second_image->_height; ++y)
        {
            for (u32 x = 0u; x < second_image->_width; ++x)
            {
                const auto pixel = ReadPixel(*second_image, x, y);
                Require(std::isfinite(pixel._r) && std::isfinite(pixel._g) && std::isfinite(pixel._b) && std::isfinite(pixel._a),
                        "per-View Trail output contains no NaN");
                if (Near(pixel._r, 1.0f) && Near(pixel._g, 0.0f) && Near(pixel._b, 0.0f))
                    ++red_pixels;
            }
        }
        Require(red_pixels > 8u && pass.Diagnostics()._view_id == 0x602u && pass.Diagnostics()._particles == 0u && pass.Diagnostics()._draws == 1u,
                "shifted second View has its own finite visible camera-facing Trail, not an overwritten first upload");
    }

    void CheckTrailBudgetAndInvalidUv(VfxRenderPass &pass)
    {
        auto renderer = TrailRenderer();
        Vector<VfxTrailPoint> oversized(65537u, VfxTrailPoint{{0.0f, 0.0f, 2.0f}, 0.0, 0.0, false});
        const auto dropped = CaptureTrail(pass, renderer, std::move(oversized), "trail-view-budget-drop");
        const auto diagnostics = pass.Diagnostics();
        Require(diagnostics._draws == 0u && diagnostics._trail_vertices == 0u && diagnostics._upload_bytes == 0u &&
                        diagnostics._budget_dropped_trail_points == 65537u, "oversized Trail output drops before geometry/upload/draw");
        RequireTrailPixel(ReadPixel(*dropped, 32u, 32u), Pixel{0.2f, 0.4f, 0.6f, 1.0f}, "budget drop preserves actual background");
        renderer._trail._uv_distance = std::numeric_limits<f32>::denorm_min();
        const auto invalid = CaptureTrail(pass, renderer, HorizontalTrail(), "trail-invalid-uv-range");
        Require(pass.Diagnostics()._draws == 0u && pass.Diagnostics()._invalid_trail_points == 2u && pass.Diagnostics()._upload_bytes == 0u,
                "unrepresentable Trail UV is explicitly diagnosed before a native draw");
        RequireTrailPixel(ReadPixel(*invalid, 32u, 32u), Pixel{0.2f, 0.4f, 0.6f, 1.0f}, "invalid UV preserves actual background");
    }

    void RunCompositionGpuCases(NativeMessageState &native_messages, std::unique_ptr<D3DMessageProbe> &native_probe,
                                const fs::path &native_report)
    {
        auto &resources = AssetSystem::Get();
        auto &graphics = GraphicsContext::Get();
        VfxRenderPass pass;
        Require(resources.LoadSnapshot<Shader>("Shaders/hlsl/vfx_particle.alasset") != nullptr, "production VFX shader is available");
        graphics.EndFrame();
        graphics.WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        Require(FrameResourceManager::IsFrontendUploadPhaseOpen(), "composition extraction and resource resolution run in frontend upload");
        native_probe = std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics), native_messages, native_report);
        VfxEffectDesc child;
        auto &child_emitter = child._emitters.front();
        child_emitter._space = EVfxSimulationSpace::kWorld;
        child_emitter._capacity = 8u;
        child_emitter._duration = 0.2f;
        child_emitter._emission._rate = 0.0f;
        child_emitter._emission._bursts = {{0.0f, 1u}};
        child_emitter._initialize._lifetime = {1.0f, 1.0f};
        child_emitter._initialize._speed = {0.0f, 0.0f};
        // A .25-wide child leaves subpixel side bands beside the typed .2-wide Trail at 64px/default FOV.
        // This .6 marker exposes robust disjoint pixels while its y=-.4 upper edge remains below the first View center.
        child_emitter._initialize._size_x = child_emitter._initialize._size_y = {0.6f, 0.6f};
        child_emitter._initialize._color = Vector4f(0.0f, 1.0f, 0.0f, 1.0f);
        const auto store = [&](const char *name, const VfxEffectDesc &description)
        {
            auto asset = MakeRef<VfxAsset>(name);
            asset->SetDescription(description);
            const auto saved = resources.Authoring().CreateAndSave(String("project://Vfx/") + name + ".alasset", asset);
            Require(saved._success, "composition render fixture saves through normal VFX handler: " + saved._code + ": " + saved._message);
            return saved._guid;
        };
        const Guid child_guid = store("CompositionGpuChild", child);
        VfxEffectDesc root;
        auto &root_emitter = root._emitters.front();
        root_emitter._space = EVfxSimulationSpace::kWorld;
        root_emitter._capacity = 8u;
        root_emitter._duration = 2.0f;
        root_emitter._emission._rate = 0.0f;
        root_emitter._emission._bursts.clear();
        root_emitter._renderers = {TrailRenderer(Vector4f(1.0f, 0.0f, 0.0f, 1.0f))};
        root_emitter._renderers.front()._trail._max_points = 16u;
        root_emitter._renderers.front()._trail._width = 0.1f;
        VfxParameterDesc width;
        width._name = "Composition width";
        width._type = EVfxParameterType::kFloat;
        width._default_value._type = EVfxParameterType::kFloat;
        width._default_value._value = Vector4f(1.0f, 0.0f, 0.0f, 0.0f);
        width._minimum = 0.0f;
        width._maximum = 4.0f;
        width._bindings = {{root_emitter._id, EVfxParameterTarget::kSizeMultiplier}};
        root._parameters = {width};
        VfxEventDesc gameplay;
        gameplay._trigger = EVfxEventTrigger::kGameplay;
        gameplay._child_asset_guid = child_guid;
        root._events = {gameplay};
        const Guid root_guid = store("CompositionGpuRoot", root);
        auto scene = MakeRef<SceneManagement::Scene>("CompositionRenderSmoke", false);
        const auto entity = scene->AddObject("CompositionOwner");
        auto &registry = scene->GetRegister();
        auto &component = registry.AddComponent<ECS::VfxComponent>(entity);
        component._asset_guid = root_guid;
        component._play_on_awake = false;
        auto *transform = registry.GetComponent<ECS::TransformComponent>(entity);
        transform->SetLocalPosition(Vector3f(0.0f, -0.6f, 2.0f));
        registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
        auto *system = registry.GetSystem<ECS::VfxSystem>();
        String error;
        Require(system && system->Control(registry, entity, ECS::EVfxPlaybackAction::kPlay, error), "real composition owner starts");
        VfxParameterValue parameter;
        parameter._type = EVfxParameterType::kFloat;
        parameter._value = Vector4f(2.0f, 0.0f, 0.0f, 0.0f);
        Require(system->SetParameter(registry, entity, width._id, parameter, error), "typed root width queues without changing child defaults");
        system->Update(registry, 0.0f);
        Require(system->Trigger(registry, entity, gameplay._id, error), "real child gameplay event queues");
        for (u32 step = 1u; step <= 6u; ++step)
        {
            Require(FrameResourceManager::IsFrontendUploadPhaseOpen(), "each render smoke owner step remains in the frontend harness");
            transform->SetLocalPosition(Vector3f(0.0f, -0.6f + static_cast<f32>(step) * 0.2f, 2.0f));
            registry.ExecutePhase(ECS::ESystemPhase::kTransform, 0.0f);
            system->Update(registry, 1.0f / 60.0f);
        }
        ECS::VfxRuntimeSnapshot before;
        Require(system->Inspect(registry, entity, before, error) && before._composition_tick == 6u && before._children.size() == 1u &&
                        before._root_diagnostics._alive == 0u && before._diagnostics._alive == 1u && before._diagnostics._spawned == 1u,
                "production composition supplies one child particle plus an independently sampled root Trail");
        const u64 child_serial = before._children.front()._instance_serial;
        auto snapshots = system->RenderSnapshots();
        Require(snapshots && snapshots->size() == 2u && snapshots->front()->_instance_serial == 0u &&
                        snapshots->back()->_instance_serial == child_serial, "both Views consume the same actual root and child publication");
        const std::weak_ptr<const VfxCpuRenderSnapshot> weak_root = snapshots->front(), weak_child = snapshots->back();
        const std::weak_ptr<SceneManagement::Scene> weak_scene = scene;
        std::weak_ptr<RenderTexture> weak_first_target, weak_second_target;
        {
            RenderFixture first(20.0f, 0x701u), second(20.0f, 0x702u, true, ECameraType::kPerspective, Vector3f(0.8f, 0.0f, 0.0f));
            weak_first_target = first.ColorOwner();
            weak_second_target = second.ColorOwner();
            const auto &packet = snapshots->front()->_emitters.front();
            Require(packet._trail_points.front().size() >= 6u, "root Trail is real owner trajectory history");
            FrameAllocator allocator;
            VfxTrailGeometry first_geometry, second_geometry;
            Require(BuildVfxTrailGeometry(packet._trail_points.front(), packet._renderers.front()._trail, packet._elapsed,
                                         first.Context()._view._camera->Position(), first.Context()._view._camera->Forward(), true, allocator,
                                         first_geometry) &&
                            BuildVfxTrailGeometry(packet._trail_points.front(), packet._renderers.front()._trail, packet._elapsed,
                                                  second.Context()._view._camera->Position(), second.Context()._view._camera->Forward(), true,
                                                  allocator, second_geometry) && !first_geometry._positions.empty() &&
                            std::abs(first_geometry._positions.front().z - second_geometry._positions.front().z) > 0.01f,
                    "two actual View inputs produce different facing geometry from one immutable centerline");
            Require(snapshots->back()->_emitters.size() == 1u && snapshots->back()->_emitters.front()._particles.size() == 1u,
                    "projection diagnostics require the actual single child render particle");
            const auto child_particle = snapshots->back()->_emitters.front()._particles.front();
            const f32 effective_trail_width = packet._renderers.front()._trail._width;
            struct ProjectionFootprint
            {
                Vector2f _child_min = Vector2f(std::numeric_limits<f32>::max());
                Vector2f _child_max = Vector2f(-std::numeric_limits<f32>::max());
                Vector2f _trail_min = Vector2f(std::numeric_limits<f32>::max());
                Vector2f _trail_max = Vector2f(-std::numeric_limits<f32>::max());
            };
            const auto footprint = [&](const RenderFixture &fixture, const VfxTrailGeometry &geometry)
            {
                ProjectionFootprint value;
                const auto *camera = fixture.Context()._view._camera;
                const auto project = [&](const Vector3f &point)
                {
                    const auto clip = Math::TransformVector(camera->GetViewProjNoJitter(), Vector4f(point, 1.0f));
                    Require(std::isfinite(clip.x) && std::isfinite(clip.y) && std::isfinite(clip.w) && clip.w > 0.0f,
                            "fixture projection requires finite actual clip coordinates in front of each camera");
                    return Vector2f((clip.x / clip.w + 1.0f) * fixture.Context()._view._width * 0.5f,
                                    (1.0f - clip.y / clip.w) * fixture.Context()._view._height * 0.5f);
                };
                const auto include = [](Vector2f &minimum, Vector2f &maximum, const Vector2f &point)
                {
                    minimum.x = std::min(minimum.x, point.x);
                    minimum.y = std::min(minimum.y, point.y);
                    maximum.x = std::max(maximum.x, point.x);
                    maximum.y = std::max(maximum.y, point.y);
                };
                const f32 sine = std::sin(child_particle._rotation), cosine = std::cos(child_particle._rotation);
                for (const f32 x_sign: {-1.0f, 1.0f})
                    for (const f32 y_sign: {-1.0f, 1.0f})
                    {
                        const Vector2f corner(x_sign * child_particle._size.x * 0.5f, y_sign * child_particle._size.y * 0.5f);
                        const Vector2f rotated(corner.x * cosine - corner.y * sine, corner.x * sine + corner.y * cosine);
                        include(value._child_min, value._child_max,
                                project(child_particle._position + camera->Right() * rotated.x + camera->Up() * rotated.y));
                    }
                for (const auto &point: geometry._positions)
                    include(value._trail_min, value._trail_max, project(point));
                return value;
            };
            const ProjectionFootprint footprints[] = {footprint(first, first_geometry), footprint(second, second_geometry)};
            first.Record(pass, *snapshots);
            const auto first_diagnostics = pass.Diagnostics();
            second.Record(pass, *snapshots);
            const auto second_diagnostics = pass.Diagnostics();
            for (const auto &diagnostics: {first_diagnostics, second_diagnostics})
            {
                Require(diagnostics._draws == 2u && diagnostics._particles == 1u && diagnostics._trail_points >= 6u &&
                                diagnostics._draw_sources.size() == 2u && diagnostics._draw_sources_truncated == 0u &&
                                std::any_of(diagnostics._draw_sources.begin(), diagnostics._draw_sources.end(),
                                            [&](const auto &source) { return source._instance_serial == child_serial && source._particle_count == 1u; }) &&
                                std::any_of(diagnostics._draw_sources.begin(), diagnostics._draw_sources.end(),
                                            [](const auto &source) { return source._instance_serial == 0u && source._trail_points >= 6u; }),
                        "both View draws preserve root/child identity without duplicate simulation");
            }
            ECS::VfxRuntimeSnapshot after;
            Require(system->Inspect(registry, entity, after, error) && after._composition_tick == before._composition_tick &&
                            after._children.front()._simulation_time == before._children.front()._simulation_time &&
                            after._diagnostics._spawned == before._diagnostics._spawned && system->RenderSnapshots().get() == snapshots.get(),
                    "recording two Views cannot step, replace or resample the composition publication");
            WriteText(s_output_root / "composition-views.json",
                      std::format("{{\"tick\":{},\"alive\":1,\"spawned\":1,\"child_serial\":{},\"views\":[{},{}],"
                                  "\"draws_per_view\":2,\"trail_vertices\":[{},{}],\"upload_bytes\":[{},{}]}}",
                                  before._composition_tick, child_serial, first_diagnostics._view_id, second_diagnostics._view_id,
                                  first_diagnostics._trail_vertices, second_diagnostics._trail_vertices,
                                  first_diagnostics._upload_bytes, second_diagnostics._upload_bytes));
            system->Reset();
            Require(system->ReservedParticleCount() == 0u && system->ReservedTrailPointCount() == 0u &&
                            resources.GetAssetRegistry().QueryResidency(resources.GetHandle<VfxAsset>(root_guid))
                                    ._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == 0u &&
                            resources.GetAssetRegistry().QueryResidency(resources.GetHandle<VfxAsset>(child_guid))
                                    ._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == 0u,
                    "producer Reset releases actual Scene reserves and graph consumer pins while recorded uploads remain owned");
            snapshots.reset();
            SceneManagement::SceneShutdownContext shutdown;
            scene->Shutdown(shutdown);
            scene.reset();
            Require(weak_root.expired() && weak_child.expired() && weak_scene.expired(),
                    "Scene and both producer snapshots release before graph execution");
            Require(first.Compile() && second.Compile() && first.Execute() && second.Execute(),
                    "two View graphs execute using owned uploads after Scene/System producer release");
            first.EndFrame();
            second.EndFrame();
            graphics.EndFrame();
            const u64 submitted_fence = graphics.GetFenceValueCPU();
            graphics.WaitForGpu();
            Require(graphics.GetFenceValueGPU() >= submitted_fence, "actual native fence completes before View owner destruction");
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, static_cast<ConstantBuffer *>(nullptr));
            const auto first_image = first.Capture("composition-view-701"), second_image = second.Capture("composition-view-702");
            struct PixelObservation
            {
                u32 _red = 0u, _green = 0u, _nonfinite = 0u, _disjoint_expected = 0u, _disjoint_green = 0u;
            };
            PixelObservation observations[2];
            const Ref<const ImageCaptureCpuImage> images[] = {first_image, second_image};
            const Camera *cameras[] = {first.Context()._view._camera, second.Context()._view._camera};
            for (u32 view = 0u; view < 2u; ++view)
            {
                auto &observation = observations[view];
                const auto &bounds = footprints[view];
                for (u32 y = 0u; y < images[view]->_height; ++y)
                    for (u32 x = 0u; x < images[view]->_width; ++x)
                    {
                        const auto pixel = ReadPixel(*images[view], x, y);
                        observation._nonfinite += std::isfinite(pixel._r) && std::isfinite(pixel._g) && std::isfinite(pixel._b) &&
                                                          std::isfinite(pixel._a) ? 0u : 1u;
                        const bool red = Near(pixel._r, 1.0f) && Near(pixel._g, 0.0f) && Near(pixel._b, 0.0f);
                        const bool green = Near(pixel._r, 0.0f) && Near(pixel._g, 1.0f) && Near(pixel._b, 0.0f);
                        observation._red += red ? 1u : 0u;
                        observation._green += green ? 1u : 0u;
                        const f32 px = static_cast<f32>(x) + 0.5f, py = static_cast<f32>(y) + 0.5f;
                        // Interior child pixels outside the entire Trail X footprint, with a one-pixel margin on both boundaries.
                        const bool disjoint = px > bounds._child_min.x + 1.0f && px < bounds._child_max.x - 1.0f &&
                                              py > bounds._child_min.y + 1.0f && py < bounds._child_max.y - 1.0f &&
                                              (px < bounds._trail_min.x - 1.0f || px > bounds._trail_max.x + 1.0f);
                        observation._disjoint_expected += disjoint ? 1u : 0u;
                        observation._disjoint_green += disjoint && green ? 1u : 0u;
                    }
            }
            // Always retain both actual pixel summaries before a pixel assertion can fail.
            std::ofstream pixels(s_output_root / "composition-pixel-footprints.json", std::ios::binary);
            pixels << std::format("{{\"tick\":{},\"child_serial\":{},\"child_world\":[{},{},{}],\"child_size\":[{},{}],"
                                  "\"effective_trail_width\":{},\"opaque_eye_depth\":20,\"views\":[",
                                  before._composition_tick, child_serial, child_particle._position.x, child_particle._position.y,
                                  child_particle._position.z, child_particle._size.x, child_particle._size.y, effective_trail_width);
            for (u32 view = 0u; view < 2u; ++view)
            {
                if (view != 0u)
                    pixels << ',';
                const auto *camera = cameras[view];
                const auto &bounds = footprints[view];
                const auto &observation = observations[view];
                pixels << std::format("{{\"view\":{},\"width\":{},\"height\":{},\"vertical_fov_degrees\":{},"
                                      "\"camera_world\":[{},{},{}],\"camera_forward\":[{},{},{}],"
                                      "\"child_pixel_min\":[{},{}],\"child_pixel_max\":[{},{}],"
                                      "\"trail_pixel_min\":[{},{}],\"trail_pixel_max\":[{},{}],"
                                      "\"red\":{},\"green\":{},\"nonfinite\":{},\"disjoint_expected\":{},\"disjoint_green\":{}}}",
                                      view == 0u ? 0x701u : 0x702u, images[view]->_width, images[view]->_height, camera->VerticalFov(),
                                      camera->Position().x, camera->Position().y, camera->Position().z,
                                      camera->Forward().x, camera->Forward().y, camera->Forward().z,
                                      bounds._child_min.x, bounds._child_min.y, bounds._child_max.x, bounds._child_max.y,
                                      bounds._trail_min.x, bounds._trail_min.y, bounds._trail_max.x, bounds._trail_max.y,
                                      observation._red, observation._green, observation._nonfinite,
                                      observation._disjoint_expected, observation._disjoint_green);
            }
            pixels << "]}";
            pixels.close();
            Require(pixels.good(), "save actual camera, child projection and both raw pixel counts before validation");
            RequireTrailPixel(ReadPixel(*first_image, 32u, 32u), Pixel{1.0f, 0.0f, 0.0f, 1.0f}, "first View center contains only the red root Trail");
            RequireTrailPixel(ReadPixel(*second_image, 32u, 32u), Pixel{0.2f, 0.4f, 0.6f, 1.0f},
                              "shifted second View center retains the independent background");
            for (const auto &observation: observations)
            {
                Require(observation._nonfinite == 0u && observation._red > 32u && observation._green > 24u,
                        "both actual View images contain a substantial finite root Trail and child marker");
                Require(observation._disjoint_expected >= 24u && observation._disjoint_green * 4u >= observation._disjoint_expected * 3u,
                        "at least three quarters of the projected child interior outside Trail coverage must be actually green");
            }
        }
        Require(weak_first_target.expired() && weak_second_target.expired(), "View output wrappers release after graph destruction and completed fence");
        graphics.EndFrame();
        graphics.WaitForGpu();
        Require(s_capture_count == 2u && !native_messages.HasErrors(), "focused composition suite has two raw captures and no native validation errors");
    }

    void RunTrailGpuCases(NativeMessageState &native_messages, std::unique_ptr<D3DMessageProbe> &native_probe, const fs::path &native_report)
    {
        NativeMessageState startup_messages;
        auto &context = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        auto startup_probe = std::make_unique<D3DMessageProbe>(context, startup_messages, s_output_root / "D3D12StartupFlush.json",
                                                             "trail_fixture_startup_upload_flush");
        const auto mesh = MakeMeshFixture();
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        startup_probe->Finish();
        startup_probe.reset();
        Require(startup_messages._native_errors == 0u, "Trail fixture startup has no native errors");
        native_probe = std::make_unique<D3DMessageProbe>(context, native_messages, native_report);
        VfxRenderPass pass;
        const auto shader = AssetSystem::Get().Load<Shader>("Shaders/hlsl/vfx_particle.alasset").Get();
        u32 trail_passes = 0u;
        for (i16 index = 0; shader != nullptr && index < shader->PassCount(); ++index)
        {
            if (!shader->GetPassInfo(static_cast<u16>(index))._name.starts_with("vfx_trail_"))
                continue;
            ++trail_passes;
            const auto &resources = shader->GetBindResInfo(static_cast<u16>(index), 0u);
            Require(resources.find("g_vfx_instances") == resources.end(), "Trail shader pass does not consume a dummy particle instance buffer");
        }
        Require(trail_passes == 3u, "three executable Trail blend passes exist");
        CheckTrailBlendAndHdr(pass);
        CheckTrailSoftDepth(pass);
        CheckTrailAxesAndTeleport(pass);
        CheckTrailMixedOutputs(pass, mesh);
        CheckTrailTwoViewsOwnership(pass);
        CheckTrailBudgetAndInvalidUv(pass);
        Require(s_capture_count == 16u, "Trail directed suite must preserve all sixteen independent raw RGBA captures");
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Require(!native_messages.HasErrors(), "Trail execution has no native errors or unclassified warnings");
    }

    void RunMeshGpuCases(NativeMessageState &native_messages, std::unique_ptr<D3DMessageProbe> &native_probe, const fs::path &native_report,
                         bool lifetime_only = false)
    {
        NativeMessageState startup_messages;
        auto &context = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        auto startup_probe =
                std::make_unique<D3DMessageProbe>(context, startup_messages, s_output_root / "D3D12StartupFlush.json", "mesh_fixture_startup_upload_flush");
        Ref<Mesh> mesh = MakeMeshFixture();
        Ref<Mesh> no_uv_mesh;
        if (!lifetime_only)
        {
            no_uv_mesh = MakeMeshFixture(false);
        }
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
        startup_probe->Finish();
        startup_probe.reset();
        Require(startup_messages._native_errors == 0u, "owned mesh startup upload contains a native error");
        native_probe = std::make_unique<D3DMessageProbe>(context, native_messages, native_report);
        VfxRenderPass pass;
        if (!lifetime_only)
        {
            CheckMeshBlendAndHdr(pass, mesh);
            CheckMeshTransforms(pass, mesh);
            CheckMeshRejections(pass, mesh, no_uv_mesh);
            CheckMeshInstancing(pass, mesh);
            CheckMeshOutputComposition(pass, mesh);
        }
        CheckMeshTwoViews(pass, std::move(mesh));
        if (lifetime_only)
        {
            Require(s_capture_count == 2u, "mesh lifetime-only mode must run exactly the two view captures");
        }
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Require(!fs::exists(s_output_root / "memory-only-captures"), "mesh memory-sink readback must not create a disk capture directory");
    }

    void RunGpuCases(NativeMessageState &native_messages, std::unique_ptr<D3DMessageProbe> &native_probe, const fs::path &native_report)
    {
        NativeMessageState startup_messages;
        auto &context = static_cast<RHI::DX12::D3DContext &>(GraphicsContext::Get());
        auto startup_probe =
                std::make_unique<D3DMessageProbe>(context, startup_messages, s_output_root / "D3D12StartupFlush.json", "fixture_startup_upload_flush");
        Ref<Texture2D> atlas = MakeAtlasTexture();
        GraphicsContext::Get().CreateResourceSync(atlas.get());
        const auto atlas_asset = AssetSystem::Get().Authoring().Create("project://Textures/VfxAtlas.altex", std::static_pointer_cast<Object>(atlas), false);
        Require(atlas_asset._success, "could not register owned flipbook atlas fixture");
        const Guid atlas_guid = atlas_asset._guid;
        GraphicsContext::Get().EndFrame();
        GraphicsContext::Get().WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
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
        Require(argc == 3 || argc == 4, "usage: VfxRenderSmoke <fresh-output-directory> <engine-res-root> "
                                       "[--mesh-only|--mesh-lifetime-only|--trail-only|--composition-only]");
        const String option = argc == 4 ? std::filesystem::path(argv[3]).string() : String{};
        const bool mesh_only = option == "--mesh-only";
        const bool mesh_lifetime_only = option == "--mesh-lifetime-only";
        const bool trail_only = option == "--trail-only";
        const bool composition_only = option == "--composition-only";
        Require(argc == 3 || mesh_only || mesh_lifetime_only || trail_only || composition_only, "unknown VfxRenderSmoke option");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxRenderSmoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_particle.alasset"),
                "VfxRenderSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxRenderSmoke requires a fresh artifact directory");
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
        if (composition_only)
        {
            RunCompositionGpuCases(native_messages, native_probe, native_report);
        }
        else if (trail_only)
        {
            RunTrailGpuCases(native_messages, native_probe, native_report);
        }
        else if (mesh_only || mesh_lifetime_only)
        {
            RunMeshGpuCases(native_messages, native_probe, native_report, mesh_lifetime_only);
        }
        else
        {
            RunGpuCases(native_messages, native_probe, native_report);
        }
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
        if (composition_only)
        {
            result << std::format(
                    R"json({{"status":"PASS","suite":"composition-only","backend":"DX12 GPU offscreen","debug_layer":true,)json"
                    R"json("native_capture_transport":"{}","native_messages":{},"native_errors":0,"captures":{},)json"
                    R"json("production_scene_composition":true,"two_views_same_publication":true,"distinct_trail_facing":true,)json"
                    R"json("producer_release_before_execute":true,"view_wrapper_release_after_fence":true,)json"
                    R"json("timing":"NOT_MEASURED","physical_gpu_allocation_leak_proof":false,)json"
                    R"json("scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                    native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        }
        else if (trail_only)
        {
            result << std::format(
                    R"json({{"status":"PASS","suite":"trail-only","backend":"DX12 GPU offscreen","debug_layer":true,)json"
                    R"json("native_capture_transport":"{}","native_messages":{},"native_errors":0,"captures":{},)json"
                    R"json("raw_target":"RGBA32F linear","blend_modes":["alpha","additive","premultiplied"],"hdr":true,)json"
                    R"json("soft_depth":"far+intersection+front+unavailable","zero_particle_geometry":true,"no_dummy_instance_buffer":true,)json"
                    R"json("world_axes_and_teleport_gap":true,"three_outputs_one_packet":true,"two_views_after_producer_release":true,)json"
                    R"json("view_budget_and_invalid_uv_rejection":true,"scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                    native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        }
        else if (mesh_lifetime_only)
        {
            result << std::format(
                    R"json({{"status":"PASS","suite":"mesh-lifetime-only","backend":"DX12 GPU offscreen","debug_layer":true,)json"
                    R"json("native_capture_transport":"{}","native_messages":{},"native_errors":0,"captures":{},)json"
                    R"json("raw_target":"RGBA32F linear","resource_provenance":"engine-resource-root.txt",)json"
                    R"json("two_distinct_camera_views":true,"geometry_pinned_after_producer_release":true,)json"
                    R"json("mesh_object_released_after_graph_destruction":true,"readback_waited_for_gpu":true,)json"
                    R"json("other_mesh_cases":"NOT_RUN","scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                    native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        }
        else if (mesh_only)
        {
            result << std::format(
                    R"json({{"status":"PASS","suite":"mesh-only","backend":"DX12 GPU offscreen","debug_layer":true,)json"
                    R"json("native_capture_transport":"{}","native_messages":{},"native_errors":0,"captures":{},)json"
                    R"json("raw_target":"RGBA32F linear","resource_provenance":"engine-resource-root.txt",)json"
                    R"json("blend_modes":["alpha","additive","premultiplied"],"hdr":true,"mesh_size_mapping":"x,y,x",)json"
                    R"json("rotation":"particle-spin+fixed-euler","velocity_alignment":"x+zero+parallel-positive-and-negative-z",)json"
                    R"json("missing_resource_submesh_and_uv_rejected":true,"three_instances_and_nonzero_base":true,)json"
                    R"json("two_outputs_one_particle":true,"two_views_pinned_geometry":true,)json"
                    R"json("scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                    native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        }
        else
        {
            result << std::format(
                R"json({{"status":"PASS","backend":"DX12 GPU offscreen","debug_layer":true,"pso_compilation":"synchronous","native_capture_transport":"{}",)json"
                R"json("native_messages":{},"cache_miss_warnings":{},"fixture_clear_warnings":{},"scope":"vfx_execution_after_startup_before_device_teardown","native_errors":0,"captures":17,"render_modes":["alpha","additive","premultiplied"],)json"
                R"json("hdr":true,"soft_particle":"far+intersection+front+unavailable-depth","flipbook":"2x2 four-frame atlas",)json"
                R"json("raw_target":"RGBA32F linear","png_preview":"tone-mapped","two_view_upload_isolation":true,)json"
                R"json("two_distinct_camera_views":true,"zero_velocity_orthographic":true,"nonsquare_rotation_extent_swap":true,)json"
                R"json("scene_taa_bloom_pipeline":"NOT_COVERED_BY_THIS_TEST"}})json",
                native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, cache_miss_warnings,
                native_messages._fixture_clear_warnings);
        }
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
