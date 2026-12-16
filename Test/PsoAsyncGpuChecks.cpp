#include "Framework/Common/EngineConfig.h"
#include "Render/GraphicsPipelineStateObject.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "Render/PsoCompiler.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

using namespace Ailu;
using namespace Ailu::Render;
using namespace Ailu::RHI::DX12;

static void Require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }

void TestPsoAsyncGpuPaths(const std::filesystem::path &output)
{
    const bool previous_async = g_engine_config._enable_async_pso_compilation;
    struct Restore
    {
        bool _previous;
        std::promise<void> _release;
        bool _released = false;
        void Release() { if (!_released) { _released = true; _release.set_value(); } }
        ~Restore() { Release(); g_engine_config._enable_async_pso_compilation = _previous; }
    } restore{previous_async};
    g_engine_config._enable_async_pso_compilation = true;
    const auto graphics_path = output / "async_graphics.hlsl";
    std::ofstream(graphics_path) << "//info begin\n//pass begin::\n//name: Async\n//vert: VS\n//pixel: PS\n//pass end::\n//info end\n"
        "float4 VS(uint i:SV_VertexID):SV_POSITION{return float4(0,0,0,1);}\nfloat4 PS():SV_TARGET{return 1;}\n";
    const auto compute_path = output / "async_compute.hlsl";
    std::ofstream(compute_path) << "#pragma kernel CS\n[numthreads(1,1,1)] void CS(uint3 id:SV_DispatchThreadID){}\n";
    auto graphics_shader = Shader::Create(graphics_path.wstring());
    auto compute = ComputeShader::Create(compute_path.wstring(), true);
    Require(graphics_shader != nullptr && compute != nullptr, "Create async Shader fixtures");
    auto &context = static_cast<D3DContext &>(GraphicsContext::Get());
    auto started = std::make_shared<std::promise<void>>();
    const auto gate = restore._release.get_future().share();
    auto blocker = context.GetPsoCompiler().Submit(EPsoCompileType::kCompute, [started, gate]
    {
        started->set_value(); gate.wait();
    }, true);
    Require(started->get_future().wait_for(std::chrono::seconds(30)) == std::future_status::ready, "Background compiler worker started");
    GraphicsPipelineStateMgr manager;
    GraphicsPipelineStateInitializer state;
    state._p_vertex_shader = state._p_pixel_shader = graphics_shader.get();
    const auto request = GraphicsPipelineStateObject::BuildRequest(state);
    auto unuploaded = GraphicsPipelineStateObject::Create(request);
    Require(unuploaded->NativeResource().As<ID3D12PipelineState>() == nullptr, "Native handle inspection is safe before upload");
    GraphicsContext::Get().CreateResourceSync(unuploaded.get());
    Require(unuploaded->NativeResource().As<ID3D12PipelineState>() == nullptr, "Pending native handle inspection never waits for optional compilation");
    const auto handle = manager.GetOrRequest(request, EPsoRequestPolicy::kPrewarm);
    Require(manager.GetStatus(handle) == EPsoStatus::kPending && manager.TryAcquireReady(handle) == nullptr,
            "Graphics prewarm returns Pending without joining blocked native work");
    Require(compute->Compile(), "Compute metadata and native request prepared");
    const auto kernel = compute->FindKernel("CS");
    Require(compute->GetKernelVariantCompilationState(kernel, 0) == EShaderVariantState::kCompiling,
            "Compute prewarm reports native Pending without blocking caller");
    PsoKey fingerprint;
    Require(compute->GetKernelVariantArtifactFingerprint(kernel, 0, fingerprint), "Prepared compute artifact remains queryable while native PSO is pending");
    restore.Release();
    Require(manager.EnsureReady(handle) != nullptr && manager.GetStatus(handle) == EPsoStatus::kReady,
            "Required graphics consumption waits and publishes native Ready");
    ComputeDispatchSnapshot snapshot;
    compute->CaptureDispatchState(kernel, snapshot);
    Require(snapshot._is_ready, "Compute dispatch metadata is ready");
    CommandCustom dispatch;
    dispatch._func = [&](RHICommandBuffer *cmd)
    {
        compute->Bind(cmd, kernel, snapshot);
        static_cast<D3DCommandBuffer *>(cmd)->NativeCmdList()->Dispatch(1, 1, 1);
    };
    GraphicsContext::Get().SubmitGpuCommandSync(&dispatch);
    GraphicsContext::Get().WaitForGpu();
    Require(compute->GetKernelVariantCompilationState(kernel, 0) == EShaderVariantState::kReady, "Async compute native state reached Ready and dispatched");
    g_engine_config._enable_async_pso_compilation = false;
    const auto sync_path = output / "sync_compute.hlsl";
    std::ofstream(sync_path) << "#pragma kernel CS\n[numthreads(1,1,1)] void CS(uint3 id:SV_DispatchThreadID){}\n";
    auto sync_compute = ComputeShader::Create(sync_path.wstring());
    Require(sync_compute != nullptr && sync_compute->GetKernelVariantCompilationState(sync_compute->FindKernel("CS"), 0) == EShaderVariantState::kReady,
            "Disabled async switch returns a native Ready compute variant");
    state._raster_state._cull_mode = ECullMode::kFront;
    const auto sync_handle = manager.GetOrRequest(GraphicsPipelineStateObject::BuildRequest(state), EPsoRequestPolicy::kPrewarm);
    Require(manager.GetStatus(sync_handle) == EPsoStatus::kReady, "Disabled async switch returns a native Ready graphics PSO");
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
    context.GetDevice()->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options));
    if (options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED)
    {
        g_engine_config._enable_async_pso_compilation = true;
        const auto ray_path = output / "async_raytracing.hlsl";
        std::ofstream(ray_path) << "struct Payload{float4 value;};\n"
            "[shader(\"raygeneration\")] void MyRaygenShader(){}\n"
            "[shader(\"miss\")] void MyMissShader(inout Payload p){p.value=0;}\n"
            "[shader(\"miss\")] void MyShadowMissShader(inout Payload p){p.value=1;}\n"
            "[shader(\"closesthit\")] void MyClosestHitShader0(inout Payload p,BuiltInTriangleIntersectionAttributes a){p.value=0;}\n"
            "[shader(\"closesthit\")] void MyClosestHitShader1(inout Payload p,BuiltInTriangleIntersectionAttributes a){p.value=1;}\n";
        const auto before = context.GetPsoCompiler().GetStats();
        auto ray = RayTracingShader::Create(ray_path.wstring(), "AsyncDxrAcceptance");
        Require(ray != nullptr, "DXR metadata and asynchronous native request prepared");
        // The fixture config uses one native compiler worker. This barrier follows state-object/table creation.
        auto barrier = context.GetPsoCompiler().Submit(EPsoCompileType::kRayTracing, [] {}, true);
        Require(barrier.WaitFor(std::chrono::seconds(120)) == std::future_status::ready, "DXR native compile completion timed out");
        barrier.Get();
        Require(context.GetPsoCompiler().GetStats()._failed == before._failed, "DXR native state object and shader tables compiled");
        std::cout << "Async DXR native state-object/shader-table creation PASS\n";
    }
    else std::cout << "DXR native test UNAVAILABLE: adapter reports D3D12_RAYTRACING_TIER_NOT_SUPPORTED\n";
    std::cout << "Async graphics/compute GPU paths PASS; DXR tier=" << static_cast<unsigned>(options.RaytracingTier) << '\n';
}
