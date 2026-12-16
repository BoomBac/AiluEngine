#pragma once

#include "RhiFramePoolValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "Render/Mesh.h"
#include "Render/Buffer.h"
#include "Render/RayTracing/RayTracingGeometry.h"
#include "Render/RayTracing/RayTracingScene.h"
#include "Render/RayTracing/RayTracingShader.h"
#include <array>

namespace Ailu::Tests
{
    inline void RunDxrSyncValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        namespace dx = RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<dx::D3DContext &>(context);
        std::ofstream checks(directory / "dxr-sync-checks.csv");
        checks << "check,result\n";
        u32 check_count = 0;
        const auto check = [&](bool passed, const char *name)
        {
            checks << ++check_count << ": " << name << ',' << (passed ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(passed, name);
        };
        const auto shader_path = directory / "DxrSync.hlsl";
        std::ofstream(shader_path) << R"(RaytracingAccelerationStructure Scene : register(t0);
RWStructuredBuffer<uint> _SyncOutput : register(u0);
struct Payload { uint _value; };
[shader("raygeneration")] void MyRaygenShader() {
    RayDesc ray; ray.Origin=float3(0,0,-2); ray.Direction=float3(0,0,1); ray.TMin=.001; ray.TMax=100;
    Payload payload; payload._value=0;
    TraceRay(Scene, RAY_FLAG_FORCE_OPAQUE, 255, 0, 1, 0, ray, payload);
    _SyncOutput[0]=payload._value;
}
[shader("closesthit")] void MyClosestHitShader0(inout Payload p, BuiltInTriangleIntersectionAttributes a) { p._value=17; }
[shader("closesthit")] void MyClosestHitShader1(inout Payload p, BuiltInTriangleIntersectionAttributes a) { p._value=19; }
[shader("miss")] void MyMissShader(inout Payload p) { p._value=37; }
[shader("miss")] void MyShadowMissShader(inout Payload p) { p._value=41; }
)";
        auto shader = RayTracingShader::Create(shader_path.wstring(), "M15 AS synchronization oracle");
        check(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "production DXR pipeline compiles");
        const std::array<float, 9> initial{-1, -1, 0, 1, -1, 0, 0, 1, 0};
        auto shifted = initial;
        for (u32 index = 0; index < 3; ++index) shifted[index * 3] += 5.f;
        auto positions = GPUBuffer::CreateSync(RHI::BufferDesc{sizeof(initial), RHI::EBufferUsage::kVertex | RHI::EBufferUsage::kCopySource,
            RHI::EMemoryUsage::kCpuUpload}, "M15 immutable Upload vertex versions");
        positions->SetData(reinterpret_cast<const u8 *>(initial.data()), sizeof(initial));
        const auto cube = Mesh::s_cube.lock();
        check(cube && cube->GetVertexBuffer(), "existing production position layout is available");
        auto vertices = VertexBuffer::Create(cube->GetVertexBuffer()->GetLayout(), "M15 AS vertices");
        vertices->EnableBindlessSRV(false);
        vertices->SetGpuStream(positions.get(), sizeof(initial), 0);
        std::array<u32, 3> triangle{0, 1, 2};
        auto indices = IndexBuffer::Create(triangle.data(), 3, "M15 AS indices");
        indices->EnableBindlessSRV(false);
        context.CreateResourceSync(vertices.get());
        context.CreateResourceSync(indices.get());
        context.WaitForGpu();
        RayTracingGeometryDesc geometry_desc;
        geometry_desc._vertex_buffer = vertices.get();
        geometry_desc._index_buffer = {indices.get()};
        geometry_desc._vertex_stride = 12;
        geometry_desc._vertex_count = 3;
        geometry_desc._opaque = true;
        geometry_desc._build_mode = ERayTracingGeometryBuildMode::kDynamic;
        auto geometry = RayTracingGeometry::Create(geometry_desc, "M15 dynamic BLAS");
        auto scene = RayTracingScene::Create();
        const auto instance = scene->AddInstance({geometry.get(), Matrix4x4f::Identity(), 0, 0, 255});
        context.CreateResourceSync(scene.get());
        BufferDesc output_desc;
        output_desc._size = 16;
        output_desc._element_size = 4;
        output_desc._element_num = 4;
        output_desc._target = EGPUBufferTarget::kStructured;
        auto output = GPUBuffer::CreateSync(output_desc, "M15 actual ray hit output");
        context.WaitForGpu();
        shader->SetBuffer("_SyncOutput", output.get());
        std::ofstream pixels(directory / "dxr-sync-pixels.csv");
        pixels << "phase,actual,expected,version,submitted,completed\n";
        const auto submit = [&](bool first, bool refit)
        {
            auto command = CommandBufferPool::Get("M15 BLAS TLAS DispatchRays ordering");
            if (first) geometry->Build(command.get());
            else if (!refit) geometry->Update(command.get());
            if (scene->NeedsUpdate()) scene->RecordBuild(command.get());
            else command->BuildAS(scene.get(), true);
            command->DispatchRays(shader.get(), scene.get(), 1, 1);
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            return context.GetFenceValueCPU();
        };
        const auto verify = [&](const char *phase, u32 expected, u64 submitted)
        {
            context.WaitForFence(submitted);
            std::array<u32, 4> actual{};
            context.ReadBack(output.get(), reinterpret_cast<u8 *>(actual.data()), sizeof(actual));
            pixels << phase << ',' << actual[0] << ',' << expected << ',' << positions->CurrentDataVersion()._generation << ','
                << submitted << ',' << context.GetFenceValueGPU() << '\n' << std::flush;
            check(actual[0] == expected, phase);
        };
        {
            QueueGate gate(native.GetDevice(), native.GetValidationQueue());
            const auto submitted = submit(true, false);
            check(context.GetFenceValueGPU() < submitted && !gate.Expired(), "initial build and trace have a real incomplete Fence");
            const auto old_version = positions->CurrentDataVersion();
            positions->SetData(reinterpret_cast<const u8 *>(shifted.data()), sizeof(shifted));
            check(old_version._generation != positions->CurrentDataVersion()._generation, "pending Upload vertices receive a distinct data version");
            gate.Release();
            verify("inflight-original-hit", 17, submitted);
            check(!gate.Expired(), "queue gate completed without watchdog");
        }
        verify("updated-upload-blas-tlas-miss", 37, submit(false, false));
        positions->SetData(reinterpret_cast<const u8 *>(initial.data()), sizeof(initial));
        verify("updated-upload-return-hit", 17, submit(false, false));
        auto transform = Matrix4x4f::Identity();
        transform[3][0] = 5.f;
        scene->UpdateInstance(instance, transform);
        verify("tlas-transform-refit-miss", 37, submit(false, true));

        // Keep both builds/traces unsubmitted while growth replaces the scene's native TLAS and SRV.
        auto original_output = GPUBuffer::CreateSync(output_desc, "M2 captured original TLAS output");
        auto grown_output = GPUBuffer::CreateSync(output_desc, "M2 captured grown TLAS output");
        auto unsubmitted = CommandBufferPool::Get("M2 unsubmitted TLAS growth and immutable scene bindings");
        scene->UpdateInstance(instance, Matrix4x4f::Identity());
        scene->RecordBuild(unsubmitted.get());
        shader->SetBuffer("_SyncOutput", original_output.get());
        unsubmitted->DispatchRays(shader.get(), scene.get(), 1, 1);
        const auto original_tlas = scene->NativeResource()._res;
        scene->UpdateInstance(instance, transform);
        for (u32 index = 0u; index < 8u; ++index)
            scene->AddInstance({geometry.get(), transform, index + 1u, 0u, 255u});
        scene->RecordBuild(unsubmitted.get());
        check(scene->NativeResource()._res != original_tlas, "unsubmitted growth actually replaces the native TLAS");
        shader->SetBuffer("_SyncOutput", grown_output.get());
        unsubmitted->DispatchRays(shader.get(), scene.get(), 1, 1);
        context.ExecuteCommandBufferSync(unsubmitted);
        CommandBufferPool::Release(unsubmitted);
        context.WaitForGpu();
        std::array<u32, 4> original_actual{}, grown_actual{};
        context.ReadBack(original_output.get(), reinterpret_cast<u8 *>(original_actual.data()), sizeof(original_actual));
        context.ReadBack(grown_output.get(), reinterpret_cast<u8 *>(grown_actual.data()), sizeof(grown_actual));
        check(original_actual[0] == 17u, "unsubmitted original TLAS build and binding preserve the origin hit");
        check(grown_actual[0] == 37u, "unsubmitted grown TLAS uses the shifted instance snapshot and misses");
        std::ofstream(directory / "dxr-sync.json") << "{\"status\":\"PASS\",\"checks\":" << check_count
            << ",\"dispatches\":6,\"blas_builds\":1,\"blas_updates\":2,\"tlas_builds\":2,\"tlas_updates\":4,\"gated_submissions\":1}\n";
    }
}
