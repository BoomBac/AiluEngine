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
#include "Render/Vfx/VfxWorldCellProducer.h"
#include "Weather/SnowfallLattice.h"
#include "Render/Vfx/SnowPrecipitationExposure.h"
#include "Render/Material.h"
#include "Scene/Components/MeshComponents.h"
#include <map>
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

    Ref<const ImageCaptureCpuImage> Readback(RenderTexture *texture, StringView label, bool height_map = false)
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
        source._restore_state = height_map ? EResourceState::kAllShaderResource : EResourceState::kRenderTarget;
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
        const fs::path capture_path = s_output_root / "captures" / (String(label) + (height_map ? ".r32f" : ".rgba32f"));
        fs::create_directories(capture_path.parent_path());
        std::ofstream capture(capture_path, std::ios::binary | std::ios::trunc);
        capture.write(reinterpret_cast<const char *>(subresource._data), static_cast<std::streamsize>(subresource._data_size));
        Require(capture.good(), "raw HDR capture file could not be saved");
        std::ofstream metadata(s_output_root / "captures" / (String(label) + ".json"), std::ios::binary | std::ios::trunc);
        metadata << std::format("{{\"selector\":\"{}\",\"width\":{},\"height\":{},\"format\":\"{}\",\"row_pitch\":{},\"bytes\":{}}}\n", label,
                                subresource._width, subresource._height, height_map ? "R32F-world-Y" : "RGBA32F-linear", subresource._row_pitch, subresource._data_size);
        Require(metadata.good(), "raw HDR capture metadata could not be saved");
        if (!height_map)
        {
            String png_error;
            PngCaptureEncoder png_encoder;
            Require(png_encoder.Encode(*image, (s_output_root / "captures" / (String(label) + ".png")).wstring(), png_error),
                    "VFX PNG preview encoding failed: " + png_error);
        }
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

    struct WorldCellReceipt
    {
        std::mutex _mutex;
        Vector<GpuParticleState> _state;
        Vector<u32> _visible;
        Vector<u32> _args;
    };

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

        Ref<WorldCellReceipt> Record(VfxWorldCellProducer &producer,VfxGpuRuntime &runtime,SceneManagement::Scene &scene,
            const VfxWorldCellDesc &desc,const VfxWorldCellClock &clock,const VfxWorldCellView &view,VfxWorldCellDrawable &drawable,bool draw,
            const SnowExposureMap *exposure = nullptr)
        {
            _context._scene_data._scene = &scene;
            Shader::SetGlobalBuffer(RenderConstants::kCBufNamePerCamera, _camera_buffer.get());
            String error;
            Require(producer.Record(_graph,desc,clock,view,drawable,error,exposure),"world cell generate graph recording failed: " + error);
            if (draw)
            {
                VfxRendererDesc renderer;
                renderer._type=EVfxRendererType::kBillboard;
                renderer._blend=EVfxBlendMode::kPremultiplied;
                renderer._sort=EVfxSortMode::kNone;
                renderer._soft_particle_distance=0.08f;
                Require(runtime.RecordWorldCellDrawable(_graph,_context,drawable,renderer),"shared world-cell indirect draw failed");
            }
            auto receipt=MakeRef<WorldCellReceipt>();
            auto state=drawable._state, visible=drawable._visible,args=drawable._args;
            const auto count=drawable._count;
            RDG::PassDesc pass;
            pass._type=RDG::EPassType::kCompute;
            _graph.AddPass("VFX/WorldCellTestReadback",pass,
                [&drawable](RDG::RenderGraphBuilder &b)
                {
                    b.Read(drawable._state_handle,EResourceUsage::kCopySrc);
                    b.Read(drawable._visible_handle,EResourceUsage::kCopySrc);
                    b.Read(drawable._args_handle,EResourceUsage::kCopySrc);
                },
                [state,visible,args,count,receipt](RDG::RenderGraph &,CommandBuffer *cmd,const RenderPassContext &)
                {
                    if (count)
                    {
                        cmd->ReadbackBuffer(state.get(),false,count*sizeof(GpuParticleState),[receipt,count](const u8 *bytes,u32 size)
                        {
                            if (size!=count*sizeof(GpuParticleState)) return;
                            std::lock_guard lock(receipt->_mutex);
                            receipt->_state.resize(count);
                            std::memcpy(receipt->_state.data(),bytes,size);
                        });
                        cmd->ReadbackBuffer(visible.get(),false,count*sizeof(u32),[receipt,count](const u8 *bytes,u32 size)
                        {
                            if (size!=count*sizeof(u32)) return;
                            std::lock_guard lock(receipt->_mutex);
                            receipt->_visible.resize(count);
                            std::memcpy(receipt->_visible.data(),bytes,size);
                        });
                    }
                    cmd->ReadbackBuffer(args.get(),false,5u*sizeof(u32),[receipt](const u8 *bytes,u32 size)
                    {
                        if (size!=5u*sizeof(u32)) return;
                        std::lock_guard lock(receipt->_mutex);
                        receipt->_args.resize(5);
                        std::memcpy(receipt->_args.data(),bytes,size);
                    });
                });
            return receipt;
        }
        bool RecordExposure(SnowPrecipitationExposure &exposure, const SceneManagement::Scene &scene,
                            const Vector3f &anchor, f32 extent, SnowExposureMap &map)
        {
            return exposure.Record(_graph, scene, anchor, extent, map);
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


    void FinishGpuFrame()
    {
        auto &graphics=GraphicsContext::Get();
        graphics.EndFrame();
        graphics.WaitForGpu();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(FrameResourceManager::Get());
    }
    void FlushReadbacks()
    {
        for (u32 i=0;i<4;++i)
            FinishGpuFrame();
    }

    struct WorldParticle
    {
        std::array<f64,3> _position{};
        GpuParticleState _state;
    };
    using ParticleMap=std::map<u64,WorldParticle>;

    ParticleMap ReadParticles(const VfxWorldCellDrawable &drawable,const Ref<WorldCellReceipt> &receipt)
    {
        std::lock_guard lock(receipt->_mutex);
        Require(receipt->_args==Vector<u32>{6u,drawable._count,0u,0u,0u},"world cell indexed indirect args are not a fixed direct slot count");
        Require(receipt->_state.size()==drawable._count && receipt->_visible.size()==drawable._count,
                "world cell native state/visible readback incomplete");
        ParticleMap result;
        for (u32 i=0;i<drawable._count;++i)
        {
            Require(receipt->_visible[i]==i,"world cell visible indices were not the direct slot identity");
            const auto &p=receipt->_state[i];
            WorldParticle value;
            value._state=p;
            for (u32 axis=0;axis<3;++axis)
            {
                Require(std::isfinite(p._position[axis]) && std::isfinite(p._velocity[axis]),"invalid GPU-generated snowflake");
                value._position[axis]=drawable._selection._anchor[axis]+static_cast<f64>(p._position[axis]);
            }
            Require(p._base_color[3]>=0.f && p._base_color[3]<=1.f && p._base_size[0]>0.f,
                    "GPU snow fade/color/size out of range");
            const u64 id=static_cast<u64>(p._serial_lo)|(static_cast<u64>(p._serial_hi)<<32u);
            Require(result.emplace(id,value).second,"duplicate stable 64-bit slot identity in selected lattice");
        }
        return result;
    }

    struct Comparison
    {
        u32 _overlap=0;
        f64 _position_error=0;
        f64 _velocity_error=0;
        bool _different_fade=false;
    };
    Comparison Compare(const ParticleMap &a,const ParticleMap &b,const std::array<f64,3> &position_delta,
        const std::array<f64,3> &velocity_delta)
    {
        Comparison result;
        for (const auto &[key,left]:a)
        {
            const auto it=b.find(key);
            if (it==b.end()) continue;
            ++result._overlap;
            const auto &right=it->second;
            f64 ep=0,ev=0;
            for (u32 axis=0;axis<3;++axis)
            {
                ep=std::max(ep,std::abs(right._position[axis]-left._position[axis]-position_delta[axis]));
                ev=std::max(ev,std::abs(right._state._velocity[axis]-left._state._velocity[axis]-velocity_delta[axis]));
            }
            result._position_error=std::max(result._position_error,ep);
            result._velocity_error=std::max(result._velocity_error,ev);
            result._different_fade |= std::abs(right._state._base_color[3]-left._state._base_color[3])>0.02f;
            Require(right._state._seed==left._state._seed && right._state._reserved==left._state._reserved,
                    "same source slot changed deterministic identity across view/time");
        }
        return result;
    }

    Ref<Mesh> CreateSnowExposureQuad(String name, f32 x0, f32 x1, f32 z0, f32 z1, f32 y)
    {
        auto mesh=MakeRef<Mesh>(std::move(name));
        const std::array<Vector3f,4> positions{{{x0,y,z0},{x1,y,z0},{x1,y,z1},{x0,y,z1}}};
        const std::array<Vector3f,4> normals{{{0,1,0},{0,1,0},{0,1,0},{0,1,0}}};
        const std::array<Vector4f,4> tangents{{{1,0,0,1},{1,0,0,1},{1,0,0,1},{1,0,0,1}}};
        const std::array<Vector2f,4> uvs{{{0,0},{1,0},{1,1},{0,1}}};
        const std::array<u32,6> indices{{0u,1u,2u,0u,2u,3u}};
        const std::array<AABB,1> bounds{AABB{{x0,y,z0},{x1,y,z1}}};
        mesh->SetVertices(std::span<const Vector3f>(positions));
        mesh->SetNormals(std::span<const Vector3f>(normals));
        mesh->SetTangents(std::span<const Vector4f>(tangents));
        mesh->SetUVs(std::span<const Vector2f>(uvs));
        mesh->AddSubmesh(std::span<const u32>(indices));
        mesh->SetBounds(std::span<const AABB>(bounds));
        mesh->BuildDerivedData();
        mesh->Apply();
        return mesh;
    }

    void RunSnowExposureCases()
    {
        auto owner=MakeRef<SceneManagement::Scene>("Snow exposure native roof fixture",false);
        auto &scene=*owner;
        auto &registry=scene.GetRegister();
        const auto add_quad=[&](const String &name,f32 x0,f32 x1,f32 z0,f32 z1,f32 y,bool transparent=false)
        {
            const auto entity=scene.AddObject(name);
            auto &component=registry.AddComponent<ECS::StaticMeshComponent>(entity);
            component._p_mesh=CreateSnowExposureQuad(name,x0,x1,z0,z1,y);
            if (transparent)
            {
                const auto standard_shader=Shader::s_p_defered_standart_lit.lock();
                Require(standard_shader!=nullptr,"snow exposure fixture standard-lit shader unavailable");
                auto material=MakeRef<Material>(standard_shader.get(),"SnowExposureTransparentFixture");
                material->SurfaceType(ESurfaceType::kTransparent);
                Require(material->SurfaceType()==ESurfaceType::kTransparent,"fixture transparency not applied");
                component._p_mats.push_back(material);
            }
            scene.MarkStructureChanged();
        };
        // Asymmetric real raster geometry catches flipped axes; overlap proves highest-surface selection.
        add_quad("Ground",-6.0f,1.0f,-6.0f,6.0f,-1.0f);
        add_quad("Roof",-4.0f,-1.0f,-3.0f,2.0f,2.0f);
        add_quad("TransparentNotBlocker",2.0f,5.0f,-2.0f,2.0f,3.0f,true);
        add_quad("OutsideDomain",8.5f,10.0f,-2.0f,2.0f,4.0f);
        registry.ExecutePhase(ECS::ESystemPhase::kTransform,0.0f);
        scene.UpdateRenderTransforms(1.0f);
        FinishGpuFrame();

        VfxGpuRuntime runtime;
        VfxWorldCellProducer producer;
        SnowPrecipitationExposure exposure;
        VfxWorldCellClock clock;
        VfxWorldCellDesc desc;
        desc._cell_size_m=2.0;
        desc._slots_per_cell=16;
        desc._flutter_amplitude_m=0.0f;
        desc._base_size_m=0.10f;
        desc._scene_domain=true;
        desc._density=1.0f;
        desc._color=Vector4f(1,1,1,0.8f);
        VfxWorldCellView view;
        view._world_position={0,0,0};
        view._inner_radius_m=8.0;
        view._outer_radius_m=10.0;

        runtime.BeginFrame();
        RenderFixture baseline(20.0f,0x310u);
        VfxWorldCellDrawable unmasked;
        const auto unmasked_receipt=baseline.Record(producer,runtime,scene,desc,clock,view,unmasked,false);
        Require(baseline.Compile() && baseline.Execute(),"snow exposure baseline compute failed");
        baseline.EndFrame();
        FlushReadbacks();
        const auto unmasked_particles=ReadParticles(unmasked,unmasked_receipt);

        runtime.BeginFrame();
        RenderFixture masked(20.0f,0x311u);
        SnowExposureMap map;
        Require(masked.RecordExposure(exposure,scene,Vector3f::kZero,16.0f,map) && map._rebuilt,
                "native snow exposure raster record failed");
        Require(map._bounds.x==-8.0f && map._bounds.y==-8.0f && map._bounds.z==16.0f && map._bounds.w==16.0f,
                "snow exposure world extent contract mismatch");
        VfxWorldCellDrawable masked_drawable;
        const auto masked_receipt=masked.Record(producer,runtime,scene,desc,clock,view,masked_drawable,false,&map);
        Require(masked.Compile() && masked.Execute(),"snow exposure raster plus world-cell mask graph failed");
        masked.EndFrame();
        FlushReadbacks();
        const auto masked_particles=ReadParticles(masked_drawable,masked_receipt);
        Require(masked_particles.size()==unmasked_particles.size(),"mask changed world-cell slot count");

        // Actual R32F GPU readback; not a screenshot derived from CPU bounds.
        const auto image=Readback(map._height.get(),"snow-exposure-native-height",true);
        Require(image->_format==EALGFormat::kALGFormatR32_FLOAT &&
                image->_width==SnowPrecipitationExposure::kResolution &&
                image->_height==SnowPrecipitationExposure::kResolution,"snow exposure raw atlas format mismatch");
        const auto &raw=image->_sub_resources.front();
        const auto sample=[&](f64 x,f64 z)
        {
            const auto ix=static_cast<u32>((x+8.0)*static_cast<f64>(raw._width)/16.0);
            const auto iy=static_cast<u32>((z+8.0)*static_cast<f64>(raw._height)/16.0);
            Require(ix<raw._width && iy<raw._height,"invalid CPU height probe");
            f32 height=0.0f;
            std::memcpy(&height,raw._data+iy*raw._row_pitch+ix*sizeof(f32),sizeof(f32));
            return height;
        };
        Require(std::abs(sample(-2.5,0.0)-2.0f)<1.0e-4f,"roof overlapping ground did not win highest-surface raster");
        Require(std::abs(sample(-2.5,-2.5)-2.0f)<1.0e-4f && std::abs(sample(-2.5,2.5)+1.0f)<1.0e-4f,
                "snow exposure XZ atlas axis flipped");
        Require(std::abs(sample(-5.0,0.0)+1.0f)<1.0e-4f,"ground height sample mismatch");
        Require(sample(3.0,0.0)<-1.0e10f && sample(7.5,0.0)<-1.0e10f,
                "transparent or empty area incorrectly blocked snow");

        u32 above=0u,below=0u,open=0u,outside=0u,contact=0u,ground_below=0u,visible_count=0u;
        f64 max_error=0.0;
        for (const auto &[key,before]:unmasked_particles)
        {
            const auto it=masked_particles.find(key);
            Require(it!=masked_particles.end(),"snow mask changed deterministic particle identity");
            const auto &after=it->second;
            Require(after._position==before._position,"atlas altered particle position rather than visibility");
            const auto &[x,y,z]=before._position;
            const f32 alpha=after._state._base_color[3];
            const f32 original=before._state._base_color[3];
            f32 expected=original;
            if (x>=-8.0 && x<8.0 && z>=-8.0 && z<8.0)
            {
                const f32 height=sample(x,z);
                if (height>-1.0e10f)
                    expected*=std::clamp(static_cast<f32>((y-height)/0.2),0.0f,1.0f);
                if (height>1.5f && y<1.99) ++below;
                else if (height>1.5f && y>2.21) ++above;
                else if (height<-1.0e10f) ++open;
                else if (height>-1.5f && height<-0.5f && y<-1.01) ++ground_below;
                if (height>-1.0e10f && y>height && y<height+0.2f) ++contact;
            }
            else ++outside;
            max_error=std::max(max_error,static_cast<f64>(std::abs(expected-alpha)));
            if (alpha>1.0e-4f) ++visible_count;
        }
        Require(above>0u && below>0u && open>0u && outside>0u && ground_below>0u && contact>0u,
                "native snow exposure sample distribution missed a required visibility population");
        Require(max_error<2.0e-4,"GPU snow exposure alpha disagrees with read-back native height and roof contact fade");
        Require(visible_count<unmasked_particles.size(),"exposure did not suppress any particle");

        // Simulate an unrelated edit revision (e.g. weather asset choice) with
        // no physical static mesh change; cached native height must stay valid.
        scene.SetEditRevision(scene.EditRevision()+1u);
        RenderFixture cached(20.0f,0x312u);
        SnowExposureMap cached_map;
        Require(cached.RecordExposure(exposure,scene,Vector3f(0.25f,0.0f,0.25f),16.0f,cached_map) &&
                !cached_map._rebuilt && cached_map._height==map._height && cached_map._height_handle.IsValid(),
                "same snapped anchor rebuilt or discarded cached atlas");
        VfxWorldCellDrawable cached_drawable;
        const auto cached_receipt=cached.Record(producer,runtime,scene,desc,clock,view,cached_drawable,false,&cached_map);
        Require(cached.Compile() && cached.Execute(),"cached snow exposure graph failed");
        cached.EndFrame();
        FlushReadbacks();
        const auto cached_particles=ReadParticles(cached_drawable,cached_receipt);
        Require(cached_particles.size()==masked_particles.size(),"cached exposure changed particle count");
        for (const auto &[key,value]:masked_particles)
            Require(cached_particles.contains(key) && cached_particles.at(key)._state._base_color[3]==value._state._base_color[3],
                    "cached atlas changed stationary visibility");

        WriteText(s_output_root/"snow-exposure-metrics.json",
            std::format(R"({{"slots":{},"visible_slots":{},"above_roof_slots":{},"below_roof_slots":{},"empty_inside_slots":{},"outside_slots":{},"ground_below_slots":{},"contact_fade_slots":{},"alpha_max_error":{},"height_format":"R32F-world-Y","roof_height_m":{},"ground_height_m":{},"empty_height":{},"cache_rebuilds":1,"cache_hit":true}})",
                unmasked_particles.size(),visible_count,above,below,open,outside,ground_below,contact,max_error,
                sample(-2.5,0),sample(-5,0),sample(3,0)));
    }

    void RunWorldCellCases(NativeMessageState &messages,std::unique_ptr<D3DMessageProbe> &probe,const fs::path &report)
    {
        auto &graphics=GraphicsContext::Get();
        FinishGpuFrame();
        probe=std::make_unique<D3DMessageProbe>(static_cast<RHI::DX12::D3DContext &>(graphics),messages,report);
        VfxGpuRuntime runtime;
        VfxWorldCellProducer producer;
        auto scene_owner=MakeRef<SceneManagement::Scene>("M3 world-cell isolated no-emitter scene",false);
        auto &scene=*scene_owner;

        VfxWorldCellDesc desc;
        desc._cell_size_m=2.0;
        desc._slots_per_cell=16;
        desc._fall_speed_mps=1.0f;
        desc._flutter_amplitude_m=0;
        desc._base_size_m=.14f;
        desc._color=Vector4f(1.f,1.f,1.f,.9f);
        VfxWorldCellClock clock;
        VfxWorldCellView view_a,view_b;
        view_a._world_position={-.25,0,0};
        view_b._world_position={2.25,0,0};
        view_a._inner_radius_m=view_b._inner_radius_m=3.0;
        view_a._outer_radius_m=view_b._outer_radius_m=4.5;
        // Restrict each view to the forward half-space conservatively, without discarding nearby
        // particles along the band. This is deliberately independent of any depth texture.
        view_a._frustum_planes.push_back({0,0,1,0});
        view_b._frustum_planes=view_a._frustum_planes;

        i64 cell=0;
        Require(VfxWorldCellFloor(-.001,2.0,cell) && cell==-1,"negative cell floor error");
        Require(VfxWorldCellFloor(-2.0,2.0,cell) && cell==-1,"exact negative boundary error");
        Require(VfxWorldCellFloor(-2.001,2.0,cell) && cell==-2,"negative crossed cell floor error");
        Require(VfxWorldCellFloor(8589934592.25,2.0,cell) && cell==4294967296ll,"64-bit cell floor truncated high bits");
        Require(!VfxWorldCellFloor(std::numeric_limits<f64>::infinity(),2.0,cell),"nonfinite cell coordinate allowed");
        String error;
        VfxWorldCellSelection selection;
        auto huge_radius=view_a;
        huge_radius._outer_radius_m=10000.0;
        Require(!BuildVfxWorldCellSelection(desc,clock,huge_radius,selection,error),"unbounded cell range accepted");
        auto unculled=view_a;
        unculled._frustum_planes.clear();
        Require(BuildVfxWorldCellSelection(desc,clock,unculled,selection,error),"unculled cell selection failed");
        const auto all_count=selection._particle_count;
        Require(BuildVfxWorldCellSelection(desc,clock,view_a,selection,error) && selection._particle_count<all_count,
                "conservative per-view frustum did not reject any full cells");

        // Weather has a specific quota; legacy generic scene-domain limit is unchanged.
        VfxWorldCellDesc snow_desc;
        snow_desc._scene_domain=true;
        snow_desc._cell_size_m=Snowfall::kCellSizeMeters;
        snow_desc._snow_density_layers=16.0f;
        snow_desc._slots_per_cell=Snowfall::SlotsForLayers(snow_desc._snow_density_layers);
        snow_desc._base_size_m=Snowfall::kMaxSizeMeters;
        snow_desc._flutter_amplitude_m=Snowfall::kMaxFlutterMeters;
        VfxWorldCellView snow_view;
        snow_view._outer_radius_m=Snowfall::DomainRadiusCap(snow_desc._slots_per_cell);
        snow_view._inner_radius_m=snow_view._outer_radius_m-1.0;
        VfxWorldCellClock snow_clock;
        snow_clock._tick=120;
        snow_clock._integrated_fall_displacement_m=1.25;
        VfxWorldCellSelection snow_a,snow_b;
        Require(BuildVfxWorldCellSelection(snow_desc,snow_clock,snow_view,snow_a,error) &&
                snow_a._particle_count>VfxWorldCellDesc::kMaxParticles &&
                snow_a._particle_count<=Snowfall::kSceneDomainParticleBudget,"layered snow bounded CPU selection");
        auto generic_desc=snow_desc;
        generic_desc._snow_density_layers=-1.0f;
        Require(!BuildVfxWorldCellSelection(generic_desc,snow_clock,snow_view,snow_b,error),"legacy scene-domain quota accidentally raised");
        snow_desc._fall_speed_mps=5.0f;
        Require(BuildVfxWorldCellSelection(snow_desc,snow_clock,snow_view,snow_b,error) &&
                snow_a._particle_count==snow_b._particle_count && snow_a._cells.size()==snow_b._cells.size(),"speed changed integrated selection");
        for(size_t i=0;i<snow_a._cells.size();++i)
            for(u32 axis=0;axis<3;++axis)
                Require(snow_a._cells[i]._origin[axis]==snow_b._cells[i]._origin[axis] &&
                        snow_a._cells[i]._id_lo[axis]==snow_b._cells[i]._id_lo[axis] &&
                        snow_a._cells[i]._id_hi[axis]==snow_b._cells[i]._id_hi[axis],"speed slider shifted existing particles");

        // Two actual views from a common immutable clock; independent drawable buffers.
        runtime.BeginFrame();
        RenderFixture first(20.0f,0x301u,true,ECameraType::kPerspective,Vector3f(-.25f,0,0));
        RenderFixture second(20.0f,0x302u,true,ECameraType::kPerspective,Vector3f(2.25f,0,0));
        VfxWorldCellDrawable a,b;
        const auto receipt_a=first.Record(producer,runtime,scene,desc,clock,view_a,a,true);
        const auto receipt_b=second.Record(producer,runtime,scene,desc,clock,view_b,b,true);
        Require(a._state!=b._state && a._visible!=b._visible && a._args!=b._args && a._selection._anchor!=b._selection._anchor,
                "views reused a mutable world-cell drawable");
        Require(first.Compile() && second.Compile() && first.Execute() && second.Execute(),"two-view stateless graph failed");
        first.EndFrame();
        second.EndFrame();
        FlushReadbacks();
        const auto particles_a=ReadParticles(a,receipt_a);
        const auto particles_b=ReadParticles(b,receipt_b);
        const auto same=Compare(particles_a,particles_b,{0,0,0},{0,0,0});
        Require(same._overlap>32 && same._position_error<2e-5 && same._velocity_error<1e-6 &&
                same._different_fade,"source cell identity/position changed across camera anchor or fade was not view-local");
        Require(runtime.GetDiagnostics()._pool_count==0 && runtime.GetDiagnostics()._logical_pool_bytes==0 &&
                runtime.GetDiagnostics()._submitted_indirect_commands==2u,"stateless prototype allocated a persistent emitter pool or missed shared draws");
        const auto image_a=first.Capture("m3-world-cell-view-a");
        const auto image_b=second.Capture("m3-world-cell-view-b");
        u32 covered_a=0,covered_b=0,different=0;
        for (u32 y=0;y<64;++y)
            for (u32 x=0;x<64;++x)
            {
                const auto pa=ReadPixel(*image_a,x,y);
                const auto pb=ReadPixel(*image_b,x,y);
                covered_a += pa._r>.25f;
                covered_b += pb._r>.25f;
                different += std::abs(pa._r-pb._r)>.05f;
            }
        Require(covered_a>4 && covered_b>4 && different>4,"native shared billboard render did not produce distinct snowflake footprints");

        // A genuine one-second accumulated world wind translation + terminal fall. No cloud-speed multiplier.
        Require(clock.AdvanceTicks(30,{1.0,0.0,-.5}) && clock.AdvanceTicks(30,{1.5,0.0,-.5}),"wind clock integration failed");
        Require(std::abs(clock._wind_translation[0]-1.25)<1e-12 && std::abs(clock._wind_translation[2]+.5)<1e-12,
                "varying wind speed was not accumulated at fixed tick boundaries");
        runtime.BeginFrame();
        auto moved_view=view_a;
        moved_view._world_position={.25,-.5,0};
        RenderFixture moved(20.0f,0x303u,true,ECameraType::kPerspective,Vector3f(.25f,-.5f,0));
        VfxWorldCellDrawable c;
        auto receipt_c=moved.Record(producer,runtime,scene,desc,clock,moved_view,c,true);
        Require(moved.Compile() && moved.Execute(),"advected world-cell graph failed");
        moved.EndFrame();
        FlushReadbacks();
        const auto particles_c=ReadParticles(c,receipt_c);
        const auto advected=Compare(particles_a,particles_c,{1.25,-1,-.5},{1.5,0,-.5});
        Require(advected._overlap>32 && advected._position_error<2e-5 && advected._velocity_error<1e-6,
                "wind or fall disagreed with accumulated translation across integer cell/anchor boundary");

        // High-bit identity and long-running phase use actual GPU state readback. Do not claim
        // large-world float-matrix rendering: these two cases run only the compute/readback graph.
        auto large_desc=desc;
        large_desc._fall_speed_mps=0;
        large_desc._flutter_amplitude_m=.15f;
        VfxWorldCellView high=view_a,low=view_a;
        high._world_position={8589934592.25,-.25,-8589934592.25};
        low._world_position={.25,-.25,-.25};
        high._frustum_planes.clear();
        low._frustum_planes.clear();
        VfxWorldCellClock short_clock,long_clock;
        short_clock._tick=13;
        long_clock._tick=(1ull<<40u)+13u;
        const auto compute_only=[&](const VfxWorldCellView &v,const VfxWorldCellClock &t,u64 view_id)
        {
            runtime.BeginFrame();
            RenderFixture fixture(20.0f,view_id);
            VfxWorldCellDrawable drawable;
            const auto receipt=fixture.Record(producer,runtime,scene,large_desc,t,v,drawable,false);
            Require(fixture.Compile() && fixture.Execute(),"large signed64 world-cell compute graph failed");
            fixture.EndFrame();
            FlushReadbacks();
            return ReadParticles(drawable,receipt);
        };
        const auto high_short=compute_only(high,short_clock,0x304u);
        const auto high_long=compute_only(high,long_clock,0x305u);
        const auto low_short=compute_only(low,short_clock,0x306u);
        const auto reduced_phase=Compare(high_short,high_long,{0,0,0},{0,0,0});
        Require(reduced_phase._overlap==high_short.size() && high_short.size()==high_long.size() &&
                reduced_phase._position_error<1e-6 && reduced_phase._velocity_error<1e-6,
                "large fixed tick overflowed or lost reduced periodic phase");
        Require(Compare(high_short,low_short,{0,0,0},{0,0,0})._overlap==0,
                "high and low 32-bit-equivalent cell coordinates collided in GPU slot identity");
        Require(runtime.GetDiagnostics()._pool_count==0 && runtime.GetDiagnostics()._logical_pool_bytes==0,
                "compute-only world-cell prototype allocated persistent VFX pool");
        WriteText(s_output_root/"world-cell-metrics.json",
            std::format(R"({{"view_a_slots":{},"view_b_slots":{},"shared_slots":{},"camera_anchor_position_max_error_m":{},"wind_shared_slots":{},"wind_position_max_error_m":{},"wind_velocity_max_error_mps":{},"view_a_covered_pixels":{},"view_b_covered_pixels":{},"views_different_pixels":{},"large_cell_slots":{},"long_tick_phase_max_error_m":{},"persistent_particle_pool_bytes":0}})",
                a._count,b._count,same._overlap,same._position_error,advected._overlap,advected._position_error,advected._velocity_error,
                covered_a,covered_b,different,high_short.size(),reduced_phase._position_error));
        RunSnowExposureCases();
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
        Require(argc == 3 || argc == 4, "usage: VfxGpuWorldCellSmoke <fresh-output-directory> <engine-res-root> [M1-cache-source]");
        const fs::path output = fs::absolute(argv[1]);
        const fs::path engine_res = fs::absolute(argv[2]);
        Require(output.root_name() == fs::path(L"F:"), "VfxGpuWorldCellSmoke artifacts must remain on the isolated F: test volume");
        Require(fs::is_directory(engine_res) && fs::exists(engine_res / "Shaders" / "hlsl" / "vfx_gpu_particle.alasset"),
                "VfxGpuWorldCellSmoke requires the explicit engine resource directory containing the VFX shader");
        Require(!fs::exists(output) || fs::is_empty(output), "VfxGpuWorldCellSmoke requires a fresh artifact directory");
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
            const fs::path snow_root = fs::weakly_canonical(L"F:/AiluEngine/TestArtifacts/SnowfallExposure_20261226");
            const auto within = [&](const fs::path &root)
            {
                const auto rel=seed.lexically_relative(root);
                return !rel.empty() && !rel.is_absolute() && *rel.begin()!=L"..";
            };
            Require((within(m1_root) || within(snow_root)) && fs::is_directory(seed / "shader_artifacts"),
                    "warm cache must be an existing isolated VFX or snowfall artifact source");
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
        RunWorldCellCases(native_messages, native_probe, native_report);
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
        const fs::path report_path = output / L"VfxGpuWorldCellSmoke-report.json";
        std::ofstream result(report_path, std::ios::binary | std::ios::trunc);
        result << std::format(
            R"json({{"status":"PASS","backend":"DX12 GPU offscreen","native_transport":"{}",)json"
            R"json("native_messages":{},"native_errors":0,"two_view_shared_indirect_draw":true,"actual_gpu_state_readback":true,)json"
            R"json("negative_signed64_cell_floor":true,"camera_independent_slot_hash":true,"bounded_view_band_fade":true,)json"
            R"json("cumulative_fixed_tick_world_wind_fall":true,"long_tick_reduced_phase":true,"persistent_particle_pool_bytes":0,)json"
            R"json("large_world_float_camera_render":"NOT_RUN","visual_acceptance":"NUMERICAL_ONLY","raw_captures":{}}})json",
            native_callback_transport ? "info_queue_callback" : "info_queue_poll", native_message_count, s_capture_count);
        Require(result.good(), "VFX GPU validation report could not be written");
        std::cout << "VfxGpuWorldCellSmoke PASS d3d_messages=" << native_message_count << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "VfxGpuWorldCellSmoke FAIL: " << error.what() << '\n';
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
