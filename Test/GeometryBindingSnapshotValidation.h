#pragma once

#include "Render/Shader.h"
#include "FrameResourceValidation.h"
#include "RhiBindingRasterValidation.h"
#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
#include "Render/Mesh.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include <array>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <vector>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace Ailu::Tests
{
    inline void RunGeometryRasterVersionOracle(const std::filesystem::path &directory, const Render::VertexBufferLayout &layout)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &frames = FrameResourceManager::Get();
        Ailu::Tests::AdvanceStandaloneFrameForValidation(frames);
        const auto source = directory / "GeometryVersionsRaster.hlsl";
        std::ofstream(source) << R"(//info begin
//pass begin::
//name: GeometryVersionsRaster
//vert: VSMain
//pixel: PSMain
//Cull: Off
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
float4 VSMain(float3 position : POSITION) : SV_POSITION { return float4(position, 1); }
float4 PSMain() : SV_TARGET { return float4(1, 0, 0, 1); }
)";
        auto shader = Shader::Create(source.wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "Geometry raster oracle shader must compile");
        auto material = MakeRef<Material>(shader.get(), "Geometry version raster oracle");
        auto first_target = RenderTexture::Create(8, 8, "Geometry old version", ERenderTargetFormat::kRGBAFloat, false, true, false);
        auto second_target = RenderTexture::Create(8, 8, "Geometry new version", ERenderTargetFormat::kRGBAFloat, false, true, false);
        context.CreateResourceSync(first_target.get());
        context.CreateResourceSync(second_target.get());
        // The first triangle covers every pixel; the second triangle is wholly outside the clip volume.
        std::array<float, 18> positions{-1.f, -1.f, .5f, -1.f, 3.f, .5f, 3.f, -1.f, .5f,
                                       7.f, -1.f, .5f, 7.f, 3.f, .5f, 11.f, -1.f, .5f};
        auto displaced_positions = positions;
        for (u32 vertex_index = 0u; vertex_index < 3u; ++vertex_index)
            displaced_positions[vertex_index * 3u] += 8.f;
        std::array<u32, 3> centered_indices{0u, 1u, 2u}, outside_indices{3u, 4u, 5u};
        std::ofstream samples(directory / "geometry-raster-versions.csv");
        samples << "mutation,submitted_old_draw,native_draws,cpu_fence_before_set_data,cpu_fence_after_set_data,old_gpu_pixels,new_gpu_pixels,"
                   "worker_prefill_native_stable,worker_prefill_revision_stable,worker_prefill_fence_stable,"
                   "worker_conflict_attempted,worker_conflict_rejected,worker_conflict_native_stable,"
                   "worker_conflict_revision_stable,worker_conflict_fence_stable,retired_worker_reuse_native_stable,"
                   "retired_worker_reuse_revision_stable,retired_worker_reuse_fence_stable\n";
        for (u32 scenario_index = 0u; scenario_index < 4u; ++scenario_index)
        {
            const bool mutate_vertices = scenario_index < 2u;
            const bool submit_old_draw = (scenario_index % 2u) != 0u;
            auto vertices = VertexBuffer::Create(layout, "Geometry raster COW vertices");
            vertices->EnableBindlessSRV(false);
            vertices->SetStream(reinterpret_cast<const u8 *>(displaced_positions.data()), sizeof(displaced_positions), 0u, true);
            vertices->ApplySync();
            auto indices = IndexBuffer::Create(outside_indices.data(), 3u, "Geometry raster COW indices", true);
            indices->EnableBindlessSRV(false);
            indices->ApplySync();
            context.WaitForGpu();

            // This slot has passed its GPU fence, and no Draw snapshot references either buffer yet.
            // Fill both existing upload allocations from a real worker before the first draw captures them.
            auto *const vertex_native_before_worker = vertices->NativeResource()._res;
            auto *const index_native_before_worker = indices->NativeResource()._res;
            const u64 vertex_revision_before_worker = vertices->UploadRevision();
            const u64 index_revision_before_worker = indices->UploadRevision();
            const u64 cpu_fence_before_worker = context.GetFenceValueCPU();
            std::exception_ptr worker_exception;
            std::thread upload_worker([&]
            {
                try
                {
                    vertices->SetData(reinterpret_cast<const u8 *>(positions.data()), sizeof(positions), 0u, 0u);
                    indices->SetData(reinterpret_cast<const u8 *>(centered_indices.data()), sizeof(centered_indices));
                }
                catch (...)
                {
                    worker_exception = std::current_exception();
                }
            });
            upload_worker.join();
            if (worker_exception)
                std::rethrow_exception(worker_exception);
            const bool worker_prefill_native_stable = vertices->NativeResource()._res == vertex_native_before_worker &&
                indices->NativeResource()._res == index_native_before_worker;
            const bool worker_prefill_revision_stable = vertices->UploadRevision() == vertex_revision_before_worker &&
                indices->UploadRevision() == index_revision_before_worker;
            const bool worker_prefill_fence_stable = context.GetFenceValueCPU() == cpu_fence_before_worker;
            RequirePool(worker_prefill_native_stable, "Worker upload fill before first Draw must reuse native VB/IB allocations");
            RequirePool(worker_prefill_revision_stable, "Worker upload fill before first Draw must not recreate native VB/IB resources");
            RequirePool(worker_prefill_fence_stable, "Worker upload fill before first Draw must not submit or signal the GPU queue");

            auto command = CommandBufferPool::Get(submit_old_draw ? "Geometry submitted old native draw" :
                                                                           "Geometry unsubmitted old and new draws");
            try
            {
                command->SetRenderTarget(first_target.get());
                command->ClearRenderTarget(Color(0.f, 0.f, 0.f, 1.f));
                command->DrawIndexed(vertices.get(), indices.get(), nullptr, material.get(), 0u, 0u, 3u);
                auto native_draws = MakeRef<u32>(0u);
                auto &native_context = static_cast<D3DContext &>(context);
                QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
                bool worker_conflict_attempted = false;
                bool worker_conflict_rejected = false;
                bool worker_conflict_native_stable = false;
                bool worker_conflict_revision_stable = false;
                bool worker_conflict_fence_stable = false;
                if (submit_old_draw)
                {
                    command->RecordNativeCallback([native_draws](RHICommandBuffer *recording)
                    {
                        *native_draws += static_cast<D3DCommandBuffer *>(recording)->Statistics()._draw_call;
                    });
                    const u64 cpu_fence_before_old_submit = context.GetFenceValueCPU();
                    context.ExecuteCommandBufferSync(command);
                    RequirePool(*native_draws == 1u, "The original geometry draw must finish native recording before the update attempt");
                    // ExecuteCommandBufferSync borrows the frontend packets; clear them so only native/GPU owners remain.
                    command->Clear();
                    CommandBufferPool::Release(command);
                    command = nullptr;
                    RequirePool(context.GetFenceValueGPU() < context.GetFenceValueCPU(),
                                "The old native geometry draw must remain GPU-inflight behind the gate");
                    RequirePool(context.GetFenceValueCPU() > cpu_fence_before_old_submit,
                                "The old native geometry draw must be submitted before the update attempt");

                    auto *const old_vertex_native = vertices->NativeResource()._res;
                    auto *const old_index_native = indices->NativeResource()._res;
                    const u64 vertex_revision_before_conflict = vertices->UploadRevision();
                    const u64 index_revision_before_conflict = indices->UploadRevision();
                    const u64 cpu_fence_before_conflict = context.GetFenceValueCPU();
                    std::exception_ptr conflict_exception;
                    std::thread conflicting_worker([&]
                    {
                        try
                        {
                            if (mutate_vertices)
                                vertices->SetData(reinterpret_cast<const u8 *>(displaced_positions.data()), sizeof(displaced_positions), 0u, 0u);
                            else
                                indices->SetData(reinterpret_cast<const u8 *>(outside_indices.data()), sizeof(outside_indices));
                        }
                        catch (...)
                        {
                            conflict_exception = std::current_exception();
                        }
                    });
                    conflicting_worker.join();
                    worker_conflict_attempted = true;
                    worker_conflict_rejected = conflict_exception != nullptr;
                    worker_conflict_native_stable = vertices->NativeResource()._res == old_vertex_native &&
                        indices->NativeResource()._res == old_index_native;
                    worker_conflict_revision_stable = vertices->UploadRevision() == vertex_revision_before_conflict &&
                        indices->UploadRevision() == index_revision_before_conflict;
                    worker_conflict_fence_stable = context.GetFenceValueCPU() == cpu_fence_before_conflict;
                    RequirePool(worker_conflict_rejected, "A worker update must reject native geometry still referenced by an in-flight Draw");
                    RequirePool(worker_conflict_native_stable, "A rejected worker update must leave both native geometry allocations unchanged");
                    RequirePool(worker_conflict_revision_stable, "A rejected worker update must leave native geometry revisions unchanged");
                    RequirePool(worker_conflict_fence_stable, "A rejected worker update must not submit or signal a GPU command list");

                    command = CommandBufferPool::Get("Geometry new native draw after in-flight COW");
                }
                command->SetRenderTarget(second_target.get());
                command->ClearRenderTarget(Color(0.f, 0.f, 0.f, 1.f));
                const u64 cpu_fence_before = context.GetFenceValueCPU();
                if (mutate_vertices)
                    vertices->SetData(reinterpret_cast<u8 *>(displaced_positions.data()), sizeof(displaced_positions), 0u, 0u);
                else
                    indices->SetData(reinterpret_cast<u8 *>(outside_indices.data()), sizeof(outside_indices));
                const u64 cpu_fence_after = context.GetFenceValueCPU();
                RequirePool(cpu_fence_after == cpu_fence_before, "CPU-only geometry SetData must not submit or signal an empty GPU command list");
                RequirePool(vertices->IsReady() && indices->IsReady(), "CPU-only geometry must be ready while the GPU queue is gated");
                RequirePool(!gate.Expired(), "CPU-only geometry SetData must finish before the queue gate watchdog");
                // In the pending case Draw A remains in this same frontend CB across the SetData/COW boundary.
                command->DrawIndexed(vertices.get(), indices.get(), nullptr, material.get(), 0u, 0u, 3u);
                command->RecordNativeCallback([native_draws](RHICommandBuffer *recording)
                {
                    *native_draws += static_cast<D3DCommandBuffer *>(recording)->Statistics()._draw_call;
                });
                context.ExecuteCommandBufferSync(command);
                RequirePool(*native_draws == 2u, "Geometry raster oracle requires both native draws to execute");
                RequirePool(context.GetFenceValueGPU() < context.GetFenceValueCPU(), "The gated queue must keep the actual geometry draws in flight");
                gate.Release();
                RequirePool(!gate.Expired(), "The geometry raster queue gate must be released explicitly");
                const String mutation = mutate_vertices ? "vertex" : "index";
                const String submission = submit_old_draw ? "submitted" : "pending";
                const bool old_pixels = ReadBindingRaster(first_target.get(), {1.f, 0.f, 0.f, 1.f},
                                                          directory / (mutation + "-" + submission + "-old-raster.csv"));
                const bool new_pixels = ReadBindingRaster(second_target.get(), {0.f, 0.f, 0.f, 1.f},
                                                          directory / (mutation + "-" + submission + "-new-raster.csv"));
                RequirePool(context.GetFenceValueGPU() >= context.GetFenceValueCPU(),
                            "The pixel readbacks must prove all prior geometry submissions have completed");
                samples << mutation << ',' << submit_old_draw << ',' << *native_draws << ',' << cpu_fence_before << ',' << cpu_fence_after << ','
                        << old_pixels << ',' << new_pixels << ',' << worker_prefill_native_stable << ','
                        << worker_prefill_revision_stable << ',' << worker_prefill_fence_stable << ','
                        << worker_conflict_attempted << ',' << worker_conflict_rejected << ',' << worker_conflict_native_stable << ','
                        << worker_conflict_revision_stable << ',' << worker_conflict_fence_stable;
                RequirePool(old_pixels && new_pixels, "Interleaved geometry versions must render old red pixels and new clear pixels");

                // ReadBindingRaster waits for the GPU. Drop the last frontend packet owners, then retire completed native owners.
                command->Clear();
                CommandBufferPool::Release(command);
                command = nullptr;
                RHICommandBufferPool::ReleaseCompletedTrackedResources();
                auto *const retired_vertex_native = vertices->NativeResource()._res;
                auto *const retired_index_native = indices->NativeResource()._res;
                const u64 retired_vertex_revision = vertices->UploadRevision();
                const u64 retired_index_revision = indices->UploadRevision();
                const u64 retired_cpu_fence = context.GetFenceValueCPU();
                std::exception_ptr retired_reuse_exception;
                std::thread retired_reuse_worker([&]
                {
                    try
                    {
                        vertices->SetData(reinterpret_cast<const u8 *>(mutate_vertices ? displaced_positions.data() : positions.data()),
                                          sizeof(positions), 0u, 0u);
                        indices->SetData(reinterpret_cast<const u8 *>(mutate_vertices ? centered_indices.data() : outside_indices.data()),
                                         sizeof(centered_indices));
                    }
                    catch (...)
                    {
                        retired_reuse_exception = std::current_exception();
                    }
                });
                retired_reuse_worker.join();
                if (retired_reuse_exception)
                    std::rethrow_exception(retired_reuse_exception);
                const bool retired_worker_reuse_native_stable = vertices->NativeResource()._res == retired_vertex_native &&
                    indices->NativeResource()._res == retired_index_native;
                const bool retired_worker_reuse_revision_stable = vertices->UploadRevision() == retired_vertex_revision &&
                    indices->UploadRevision() == retired_index_revision;
                const bool retired_worker_reuse_fence_stable = context.GetFenceValueCPU() == retired_cpu_fence;
                RequirePool(retired_worker_reuse_native_stable, "A completed native owner release must reopen in-place worker uploads");
                RequirePool(retired_worker_reuse_revision_stable, "A completed in-place worker upload must preserve resource revisions");
                RequirePool(retired_worker_reuse_fence_stable, "A completed in-place worker upload must not submit or signal the GPU queue");
                samples << ',' << retired_worker_reuse_native_stable << ',' << retired_worker_reuse_revision_stable << ','
                        << retired_worker_reuse_fence_stable << '\n' << std::flush;
            }
            catch (...)
            {
                if (command != nullptr)
                    CommandBufferPool::Release(command);
                throw;
            }
            if (command != nullptr)
                CommandBufferPool::Release(command);
        }
        frames.CloseFrontendUploadPhase();
    }

    inline void RunGpuOnlyGeometryStreamVersionOracle(const std::filesystem::path &directory)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &context = GraphicsContext::Get();
        auto &frames = FrameResourceManager::Get();
        AdvanceStandaloneFrameForValidation(frames);
        const auto source = directory / "GpuOnlyGeometryStreams.hlsl";
        std::ofstream(source) << R"(//info begin
//pass begin::
//name: GpuOnlyGeometryStreams
//vert: VSMain
//pixel: PSMain
//Cull: Off
//ZTest: Always
//ZWrite: Off
//pass end::
//info end
struct Varyings { float4 position : SV_POSITION; float4 color : COLOR0; };
Varyings VSMain(float3 position : POSITION, float3 color : NORMAL)
{
    Varyings result;
    result.position = float4(position, 1);
    result.color = float4(color, 1);
    return result;
}
float4 PSMain(Varyings input) : SV_TARGET { return input.color; }
)";
        auto shader = Shader::Create(source.wstring());
        RequirePool(shader && shader->Compile(EShaderCompilePolicy::kForceCompile), "GPUOnly geometry stream shader must compile");
        auto material = MakeRef<Material>(shader.get(), "GPUOnly two-stream versions");
        // Reuse a production layout: its out-of-line constructors are not exported across the Engine DLL boundary.
        const auto layout_owner = Mesh::s_cube.lock();
        RequirePool(layout_owner && layout_owner->GetVertexBuffer(), "Production geometry layout must exist");
        const auto layout = layout_owner->GetVertexBuffer()->GetLayout();
        RequirePool(layout.GetStride(0u) == 3u * sizeof(float) && layout.GetStride(1u) == 3u * sizeof(float),
                    "The two-stream oracle requires the production position/normal float3 layout");
        // Old six vertices: an outside triangle, then a fullscreen red triangle. New prefix: a fullscreen green triangle.
        // Replaying six instead of three new vertices would draw the retained old red tail over the expected green pixels.
        const std::array<float, 18> old_positions{7.f, -1.f, .5f, 7.f, 3.f, .5f, 11.f, -1.f, .5f,
                                                 -1.f, -1.f, .5f, -1.f, 3.f, .5f, 3.f, -1.f, .5f};
        const std::array<float, 9> new_positions{-1.f, -1.f, .5f, -1.f, 3.f, .5f, 3.f, -1.f, .5f};
        const std::array<float, 18> old_colors{1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f};
        const std::array<float, 9> new_colors{0.f, 1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 1.f, 0.f};
        std::ofstream samples(directory / "gpu-only-geometry-stream-versions.csv");
        samples << "old_submitted,old_vertices,new_vertices,old_position_generation,new_position_generation,old_color_generation,"
                   "new_color_generation,old_draw_list_count,new_draw_list_count,old_gpu_pixels,new_gpu_pixels,gpu_bytes_match,"
                   "native_resources_stable,set_data_fence_stable,old_submission_fence,final_submission_fence\n";
        for (const bool submit_old : {false, true})
        {
            const auto usage = RHI::EBufferUsage::kVertex | RHI::EBufferUsage::kCopyDestination;
            auto positions = GPUBuffer::CreateSync(RHI::BufferDesc{sizeof(old_positions), usage, RHI::EMemoryUsage::kGpuOnly}, "Two-stream positions");
            auto colors = GPUBuffer::CreateSync(RHI::BufferDesc{sizeof(old_colors), usage, RHI::EMemoryUsage::kGpuOnly}, "Two-stream colors");
            RequirePool(!positions->GetDefaultBufferViewDesc() && !positions->GetDefaultBufferViewDesc(true) &&
                        !colors->GetDefaultBufferViewDesc() && !colors->GetDefaultBufferViewDesc(true),
                        "GPUOnly vertex streams must not create default SRV/UAV views");
            auto vertices = VertexBuffer::Create(layout, "GPUOnly fixed-capacity two-stream vertices");
            vertices->EnableBindlessSRV(false);
            positions->SetData(reinterpret_cast<const u8 *>(old_positions.data()), sizeof(old_positions));
            colors->SetData(reinterpret_cast<const u8 *>(old_colors.data()), sizeof(old_colors));
            vertices->SetGpuStream(positions.get(), sizeof(old_positions), 0u);
            vertices->SetGpuStream(colors.get(), sizeof(old_colors), 1u);
            vertices->ApplySync();
            const auto old_snapshot = vertices->CaptureBindingSnapshot();
            auto first_target = RenderTexture::Create(8, 8, "GPUOnly old geometry", ERenderTargetFormat::kRGBAFloat, false, true, false);
            auto second_target = RenderTexture::Create(8, 8, "GPUOnly new geometry", ERenderTargetFormat::kRGBAFloat, false, true, false);
            context.CreateResourceSync(first_target.get());
            context.CreateResourceSync(second_target.get());
            auto &native_context = static_cast<D3DContext &>(context);
            auto readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
            auto second_readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
            context.WaitForGpu();
            auto *const position_native = positions->NativeResource()._res;
            auto *const color_native = colors->NativeResource()._res;
            auto recorded_draws = MakeRef<std::array<u32, 2>>();
            auto command = CommandBufferPool::Get("GPUOnly old/new stream versions");
            try
            {
                const auto record_bytes = [&](u32 version_index, u32 position_bytes, u32 color_bytes)
                {
                    const auto destination = version_index == 0u ? readback : second_readback;
                    command->RecordNativeCallback([positions, colors, destination, version_index, position_bytes, color_bytes, recorded_draws]
                                                  (RHICommandBuffer *recording)
                    {
                        auto *native = static_cast<D3DCommandBuffer *>(recording);
                        (*recorded_draws)[version_index] = native->Statistics()._draw_call;
                        // Observe what Draw actually consumed: do not EnsureBufferVersion here and hide a missing geometry upload.
                        const auto position_resource = static_cast<D3DGPUBuffer *>(positions.get())->Resource();
                        const auto color_resource = static_cast<D3DGPUBuffer *>(colors.get())->Resource();
                        native->RequireState(position_resource, EResourceState::kCopySource);
                        native->RequireState(color_resource, EResourceState::kCopySource);
                        native->RetainResource(destination.Get());
                        native->NativeCmdList()->CopyBufferRegion(destination.Get(), 0u, position_resource.Get(), 0u, position_bytes);
                        native->NativeCmdList()->CopyBufferRegion(destination.Get(), 128u, color_resource.Get(), 0u, color_bytes);
                    });
                };
                command->SetRenderTarget(first_target.get());
                command->ClearRenderTarget(Color(0.f, 0.f, 0.f, 1.f));
                command->DrawInstanced(vertices.get(), nullptr, material.get(), 0u, 1u);
                record_bytes(0u, sizeof(old_positions), sizeof(old_colors));
                QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
                u64 old_submission_fence = 0u;
                if (submit_old)
                {
                    context.ExecuteCommandBufferSync(command);
                    old_submission_fence = context.GetFenceValueCPU();
                    RequirePool(context.GetFenceValueGPU() < old_submission_fence && (*recorded_draws)[0] == 1u,
                                "GPUOnly old geometry must be recorded/submitted but still GPU-inflight");
                    command->Clear();
                }
                const u64 fence_before_update = context.GetFenceValueCPU();
                positions->SetData(reinterpret_cast<const u8 *>(new_positions.data()), sizeof(new_positions));
                colors->SetData(reinterpret_cast<const u8 *>(new_colors.data()), sizeof(new_colors));
                vertices->SetGpuStream(positions.get(), sizeof(new_positions), 0u);
                vertices->SetGpuStream(colors.get(), sizeof(new_colors), 1u);
                const auto new_snapshot = vertices->CaptureBindingSnapshot();
                const bool stable_resources = positions->NativeResource()._res == position_native && colors->NativeResource()._res == color_native;
                const bool stable_fence = context.GetFenceValueCPU() == fence_before_update;
                RequirePool(stable_resources && stable_fence && !gate.Expired(), "GPUOnly SetData/stream-size changes must not recreate, wait or submit");
                RequirePool(old_snapshot->_vertex_count == 6u && new_snapshot->_vertex_count == 3u && old_snapshot != new_snapshot,
                            "GPUOnly geometry snapshots must retain their distinct active vertex counts");
                for (u32 stream = 0u; stream < 2u; ++stream)
                {
                    const auto &old_stream = old_snapshot->_streams[stream];
                    const auto &new_stream = new_snapshot->_streams[stream];
                    RequirePool(old_stream._gpu_buffer == new_stream._gpu_buffer &&
                                old_stream._data_version._generation != new_stream._data_version._generation &&
                                old_stream._size == new_stream._size * 2u && old_stream._stride == new_stream._stride &&
                                old_stream._data_version._size == old_stream._size && new_stream._data_version._size == new_stream._size,
                                "Two GPUOnly streams must pin distinct upload generations and actual-prefix sizes on the same owners");
                }
                RequirePool(std::memcmp(old_snapshot->_streams[0]._data_version._upload._cpu_ptr, old_positions.data(), sizeof(old_positions)) == 0 &&
                            std::memcmp(old_snapshot->_streams[1]._data_version._upload._cpu_ptr, old_colors.data(), sizeof(old_colors)) == 0,
                            "Later prefix updates must preserve both earlier snapshot upload payloads");
                command->SetRenderTarget(second_target.get());
                command->ClearRenderTarget(Color(0.f, 0.f, 0.f, 1.f));
                command->DrawInstanced(vertices.get(), nullptr, material.get(), 0u, 1u);
                record_bytes(1u, sizeof(new_positions), sizeof(new_colors));
                context.ExecuteCommandBufferSync(command);
                const u64 final_submission_fence = context.GetFenceValueCPU();
                RequirePool((*recorded_draws)[0] == 1u && (*recorded_draws)[1] == (submit_old ? 1u : 2u),
                            "Both captured GPUOnly geometry draws must execute in their expected native command lists");
                RequirePool(context.GetFenceValueGPU() < final_submission_fence && !gate.Expired(),
                            "GPUOnly geometry versions must remain queue-gated until the explicit release");
                gate.Release();
                const String scenario = submit_old ? "submitted" : "pending";
                const bool old_pixels = ReadBindingRaster(first_target.get(), {1.f, 0.f, 0.f, 1.f}, directory / ("gpu-only-" + scenario + "-old.csv"));
                const bool new_pixels = ReadBindingRaster(second_target.get(), {0.f, 1.f, 0.f, 1.f}, directory / ("gpu-only-" + scenario + "-new.csv"));
                const auto verify_bytes = [&](ID3D12Resource *buffer, const auto &expected_positions, const auto &expected_colors)
                {
                    const D3D12_RANGE range{0u, 256u}, no_write{0u, 0u};
                    void *mapped = nullptr;
                    RequirePool(SUCCEEDED(buffer->Map(0u, &range, &mapped)), "GPUOnly geometry byte oracle map failed");
                    const bool matches = std::memcmp(mapped, expected_positions.data(), sizeof(expected_positions)) == 0 &&
                        std::memcmp(static_cast<const u8 *>(mapped) + 128u, expected_colors.data(), sizeof(expected_colors)) == 0;
                    buffer->Unmap(0u, &no_write);
                    return matches;
                };
                const bool bytes_match = verify_bytes(readback.Get(), old_positions, old_colors) &&
                    verify_bytes(second_readback.Get(), new_positions, new_colors);
                samples << submit_old << ',' << old_snapshot->_vertex_count << ',' << new_snapshot->_vertex_count << ','
                        << old_snapshot->_streams[0]._data_version._generation << ',' << new_snapshot->_streams[0]._data_version._generation << ','
                        << old_snapshot->_streams[1]._data_version._generation << ',' << new_snapshot->_streams[1]._data_version._generation << ','
                        << (*recorded_draws)[0] << ',' << (*recorded_draws)[1] << ',' << old_pixels << ',' << new_pixels << ',' << bytes_match << ','
                        << stable_resources << ',' << stable_fence << ',' << old_submission_fence << ',' << final_submission_fence << '\n' << std::flush;
                RequirePool(old_pixels && new_pixels && bytes_match, "GPUOnly two-stream versions require old red/new green pixels and exact GPU bytes");
            }
            catch (...)
            {
                CommandBufferPool::Release(command);
                throw;
            }
            command->Clear();
            CommandBufferPool::Release(command);
        }
        frames.CloseFrontendUploadPhase();
    }

    inline void RunCommandPoolCleanupConcurrencyOracle(const std::filesystem::path &directory)
    {
        using namespace Render;
        using namespace RHI::DX12;
        constexpr u32 kPoolCapacity = 128u;
        struct CleanupGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false;
            bool _release = false;
            bool _watchdog_expired = false;
            bool _get_done = false;
        };
        auto gate = MakeRef<CleanupGate>();
        Ref<void> cleanup_owner;
        Ref<RHICommandBuffer> retired, borrowed;
        std::vector<Ref<RHICommandBuffer>> held;
        std::thread cleaner, getter;
        std::exception_ptr cleaner_failure, get_failure;
        struct LeaseCleanup
        {
            Ref<CleanupGate> _gate;
            std::thread &_cleaner;
            std::thread &_getter;
            std::vector<Ref<RHICommandBuffer>> &_held;
            Ref<RHICommandBuffer> &_retired;
            Ref<RHICommandBuffer> &_borrowed;
            ~LeaseCleanup()
            {
                {
                    std::lock_guard lock(_gate->_mutex);
                    _gate->_release = true;
                }
                _gate->_condition.notify_all();
                if (_cleaner.joinable())
                    _cleaner.join();
                if (_getter.joinable())
                    _getter.join();
                for (auto &command : _held)
                {
                    try { RHICommandBufferPool::Release(command); }
                    catch (...) {}
                }
                try { RHICommandBufferPool::Release(_borrowed); }
                catch (...) {}
                try { RHICommandBufferPool::Release(_retired); }
                catch (...) {}
            }
        } cleanup{gate, cleaner, getter, held, retired, borrowed};
        auto &context = GraphicsContext::Get();
        context.WaitForGpu();
        retired = RHICommandBufferPool::Get("Completed list with gated owner cleanup");
        // Submit before filling the pool: queue prologue recording needs its own lease.
        const u64 retired_fence = context.ExecuteRHICommandBuffers({retired.get()});
        context.WaitForFence(retired_fence);
        RequirePool(retired->IsReady(), "Cleanup race fixture requires a completed submitted command list");
        held.reserve(kPoolCapacity - 1u);
        for (u32 index = 0u; index < kPoolCapacity - 1u; ++index)
            held.emplace_back(RHICommandBufferPool::Get("Cleanup race checked-out capacity"));
        bool real_capacity_rejected = false;
        try
        {
            auto overflow = RHICommandBufferPool::Get("Cleanup race genuine overflow");
            RHICommandBufferPool::Release(overflow);
        }
        catch (const std::runtime_error &)
        {
            real_capacity_rejected = true;
        }
        RequirePool(real_capacity_rejected, "All checked-out lists must still reject genuine pool exhaustion");
        cleanup_owner = Ref<void>(new u8(0u), [gate](void *value)
        {
            delete static_cast<u8 *>(value);
            std::unique_lock lock(gate->_mutex);
            gate->_entered = true;
            gate->_condition.notify_all();
            if (!gate->_condition.wait_for(lock, std::chrono::seconds(8), [&] { return gate->_release; }))
                gate->_watchdog_expired = true;
        });
        // Attach after submission and GPU completion while the list is checked out, so submission-side collection cannot destroy it early.
        static_cast<D3DCommandBuffer *>(retired.get())->RetainSubmissionOwner(cleanup_owner);
        const auto *const retired_identity = retired.get();
        RHICommandBufferPool::Release(retired);
        retired.reset();
        cleanup_owner.reset();
        for (auto &command : held)
            RHICommandBufferPool::Release(command);
        held.clear();
        cleaner = std::thread([&]
        {
            try { RHICommandBufferPool::ReleaseCompletedTrackedResources(); }
            catch (...) { cleaner_failure = std::current_exception(); }
        });
        bool cleanup_entered = false;
        {
            std::unique_lock lock(gate->_mutex);
            cleanup_entered = gate->_condition.wait_for(lock, std::chrono::seconds(2), [&] { return gate->_entered; });
        }
        RequirePool(cleanup_entered, "Completed submission owner did not enter the cleanup gate");
        const u64 fence_before_get = context.GetFenceValueCPU();
        getter = std::thread([&]
        {
            try { borrowed = RHICommandBufferPool::Get("Ready list borrowed during another list cleanup"); }
            catch (...) { get_failure = std::current_exception(); }
            {
                std::lock_guard lock(gate->_mutex);
                gate->_get_done = true;
            }
            gate->_condition.notify_all();
        });
        bool returned_during_cleanup = false;
        {
            std::unique_lock lock(gate->_mutex);
            returned_during_cleanup = gate->_condition.wait_for(lock, std::chrono::seconds(2), [&] { return gate->_get_done; });
            gate->_release = true;
        }
        gate->_condition.notify_all();
        cleaner.join();
        getter.join();
        if (cleaner_failure)
            std::rethrow_exception(cleaner_failure);
        if (get_failure)
            std::rethrow_exception(get_failure);
        RequirePool(returned_during_cleanup && borrowed && borrowed.get() != retired_identity && !gate->_watchdog_expired,
                    "Cleaning one completed list must leave other ready lists borrowable without waiting for cleanup");
        RequirePool(context.GetFenceValueCPU() == fence_before_get && context.GetFenceValueGPU() >= retired_fence,
                    "Cleanup concurrency must reuse a ready list without submitting work or requiring a new GPU fence");
        std::ofstream(directory / "command-pool-cleanup-concurrency.csv")
            << "pool_capacity,checked_out_capacity_rejected,cleanup_gate_entered,get_returned_before_cleanup_release,"
               "watchdog_expired,retired_fence,cpu_fence_before_get,cpu_fence_after_get\n"
            << kPoolCapacity << ',' << real_capacity_rejected << ',' << cleanup_entered << ',' << returned_during_cleanup << ','
            << gate->_watchdog_expired << ',' << retired_fence << ',' << fence_before_get << ',' << context.GetFenceValueCPU() << '\n';
    }

    // Run on Main after graphics initialization. Oracles compare owned input bytes and old native allocations independently of replay.
    inline void RunGeometryBindingSnapshotValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        using namespace RHI::DX12;
        const auto check = [](bool valid, const char *message)
        {
            if (!valid)
                throw std::runtime_error(message);
        };
        const auto layout_owner = Mesh::s_cube.lock();
        check(layout_owner && layout_owner->GetVertexBuffer(), "The production vertex layout fixture must exist");
        const auto layout = layout_owner->GetVertexBuffer()->GetLayout();
        auto vertex = VertexBuffer::Create(layout, "geometry_snapshot_validation");
        vertex->EnableBindlessSRV(false);
        std::array<float, 9> first_vertices{1.f, 2.f, 3.f, 4.f, 5.f, 6.f, 7.f, 8.f, 9.f};
        std::array<float, 9> second_vertices{9.f, 8.f, 7.f, 6.f, 5.f, 4.f, 3.f, 2.f, 1.f};
        vertex->SetStream(reinterpret_cast<u8 *>(first_vertices.data()), sizeof(first_vertices), 0u, true);
        vertex->ApplySync();
        auto first_snapshot = vertex->CaptureBindingSnapshot();
        check(first_snapshot == vertex->CaptureBindingSnapshot(), "Unchanged geometry must reuse the cached snapshot");
        Microsoft::WRL::ComPtr<ID3D12Resource> first_native = static_cast<ID3D12Resource *>(vertex->NativeResource()._res);
        check(first_native != nullptr, "Initial vertex allocation must exist");
        vertex->SetData(reinterpret_cast<u8 *>(second_vertices.data()), sizeof(second_vertices), 0u, 0u);
        check(vertex->NativeResource()._res != first_native.Get(), "CPU vertex updates must replace native backing");
        void *old_vertex_data = nullptr;
        const D3D12_RANGE read_vertices{0u, sizeof(first_vertices)};
        if (FAILED(first_native->Map(0u, &read_vertices, &old_vertex_data)))
            throw std::runtime_error("Cannot map retained CPU-upload vertex allocation");
        const bool old_vertices_unchanged = std::memcmp(old_vertex_data, first_vertices.data(), sizeof(first_vertices)) == 0;
        const D3D12_RANGE no_write{0u, 0u};
        first_native->Unmap(0u, &no_write);
        check(old_vertices_unchanged, "Retained vertex allocation must preserve the earlier draw bytes");

        std::array<u32, 3> first_indices{0u, 1u, 2u};
        std::array<u32, 3> second_indices{2u, 1u, 0u};
        auto index = IndexBuffer::Create(first_indices.data(), first_indices.size(), "geometry_index_validation", true);
        index->EnableBindlessSRV(false);
        index->ApplySync();
        auto first_index_snapshot = index->CaptureBindingSnapshot();
        check(first_index_snapshot == index->CaptureBindingSnapshot(), "Unchanged index geometry must reuse the cached snapshot");
        Microsoft::WRL::ComPtr<ID3D12Resource> first_index_native = static_cast<ID3D12Resource *>(index->NativeResource()._res);
        index->SetData(reinterpret_cast<u8 *>(second_indices.data()), sizeof(second_indices));
        check(index->NativeResource()._res != first_index_native.Get(), "CPU index updates must replace native backing");
        void *old_index_data = nullptr;
        const D3D12_RANGE read_indices{0u, sizeof(first_indices)};
        if (FAILED(first_index_native->Map(0u, &read_indices, &old_index_data)))
            throw std::runtime_error("Cannot map retained CPU-upload index allocation");
        const bool old_indices_unchanged = std::memcmp(old_index_data, first_indices.data(), sizeof(first_indices)) == 0;
        first_index_native->Unmap(0u, &no_write);
        check(old_indices_unchanged, "Retained index allocation must preserve the earlier draw bytes");
        const u32 old_count = index->GetCount();
        index->Resize(6u);
        check(index->GetCount() == old_count, "Index resize preserves the active count independently of capacity");

        const RHI::BufferDesc stream_desc{sizeof(first_vertices), RHI::EBufferUsage::kVertex, RHI::EMemoryUsage::kCpuUpload};
        auto stream_a = GPUBuffer::CreateSync(stream_desc, "geometry_stream_a");
        auto stream_b = GPUBuffer::CreateSync(stream_desc, "geometry_stream_b");
        stream_a->SetPersistentData(reinterpret_cast<const u8 *>(first_vertices.data()), sizeof(first_vertices));
        vertex->SetGpuStream(stream_a.get(), sizeof(first_vertices), 0u);
        auto captured_a = vertex->CaptureBindingSnapshot();
        stream_a->SetPersistentData(reinterpret_cast<const u8 *>(second_vertices.data()), sizeof(second_vertices));
        auto captured_a_second_version = vertex->CaptureBindingSnapshot();
        vertex->SetGpuStream(stream_b.get(), sizeof(second_vertices), 0u);
        auto captured_b = vertex->CaptureBindingSnapshot();
        check(captured_a->_streams[0]._gpu_buffer == stream_a && captured_b->_streams[0]._gpu_buffer == stream_b,
              "GPU stream replacement must preserve the recorded stream owner");
        check(captured_a != captured_a_second_version && captured_a_second_version != captured_b,
              "GPU data generations and stream replacement must invalidate the binding cache");
        check(captured_a->_streams[0]._data_version._generation != captured_a_second_version->_streams[0]._data_version._generation,
              "Successive GPU stream uploads must capture distinct generations");
        check(std::memcmp(captured_a->_streams[0]._data_version._upload._cpu_ptr, first_vertices.data(), sizeof(first_vertices)) == 0,
              "Replacing persistent upload storage must preserve the old version bytes");
        check(captured_a->_vertex_count == 3u && captured_b->_streams[0]._stride == sizeof(float) * 3u,
              "Snapshot vertex count and stride must come from the recorded geometry");

        auto unsubmitted_vertex = VertexBuffer::Create(layout, "unsubmitted_vertex_validation");
        unsubmitted_vertex->EnableBindlessSRV(false);
        unsubmitted_vertex->SetStream(reinterpret_cast<const u8 *>(first_vertices.data()), sizeof(first_vertices), 0u, true);
        auto unsubmitted_index = IndexBuffer::Create(first_indices.data(), first_indices.size(), "unsubmitted_index_validation", true);
        unsubmitted_index->EnableBindlessSRV(false);
        CommandBuffer unsubmitted("Geometry snapshots before enqueue");
        // No ExecuteCommandBuffer occurs between either draw and the mutation. Prefix draining cannot consume these packets.
        unsubmitted.DrawIndexed(unsubmitted_vertex.get(), unsubmitted_index.get(), nullptr, nullptr);
        check(unsubmitted_vertex->UploadRevision() != 0u && unsubmitted_index->UploadRevision() != 0u,
              "First recorded use must materialize native geometry without a GPU-completion wait");
        unsubmitted_vertex->SetData(reinterpret_cast<u8 *>(second_vertices.data()), sizeof(second_vertices), 0u, 0u);
        unsubmitted_index->SetData(reinterpret_cast<u8 *>(second_indices.data()), sizeof(second_indices));
        unsubmitted.DrawIndexed(unsubmitted_vertex.get(), unsubmitted_index.get(), nullptr, nullptr);
        const auto &packets = unsubmitted.GetCommands();
        check(packets.size() == 2u, "Geometry mutation must preserve the two unsubmitted draw packets");
        const auto *old_draw = static_cast<const CommandDraw *>(packets[0]);
        const auto *new_draw = static_cast<const CommandDraw *>(packets[1]);
        auto *old_vb = static_cast<ID3D12Resource *>(old_draw->_vertex_bindings->_native_bindings->NativeResource()._res);
        auto *new_vb = static_cast<ID3D12Resource *>(new_draw->_vertex_bindings->_native_bindings->NativeResource()._res);
        auto *old_ib = static_cast<ID3D12Resource *>(old_draw->_index_bindings->_native_bindings->NativeResource()._res);
        auto *new_ib = static_cast<ID3D12Resource *>(new_draw->_index_bindings->_native_bindings->NativeResource()._res);
        check(old_vb != new_vb && old_ib != new_ib, "Unsubmitted draws must pin distinct old/new native geometry");
        void *old_packet_data = nullptr;
        if (FAILED(old_vb->Map(0u, &read_vertices, &old_packet_data)))
            throw std::runtime_error("Cannot map old unsubmitted vertex allocation");
        const bool old_packet_vertices = std::memcmp(old_packet_data, first_vertices.data(), sizeof(first_vertices)) == 0;
        old_vb->Unmap(0u, &no_write);
        check(old_packet_vertices, "Old unsubmitted draw snapshot must retain the original vertex bytes");
        if (FAILED(old_ib->Map(0u, &read_indices, &old_packet_data)))
            throw std::runtime_error("Cannot map old unsubmitted index allocation");
        const bool old_packet_indices = std::memcmp(old_packet_data, first_indices.data(), sizeof(first_indices)) == 0;
        old_ib->Unmap(0u, &no_write);
        check(old_packet_indices, "Old unsubmitted draw snapshot must retain the original index bytes");

        // A prelude upload is consumed after the next NewFrame, rather than by the preceding slot's submissions.
        auto phase_buffer = GPUBuffer::CreateSync(stream_desc, "frontend_upload_phase_validation");
        auto &frames = FrameResourceManager::Get();
        GraphicsContext::Get().FlushPendingCommands();
        frames.CloseFrontendUploadPhase();
        phase_buffer->SetData(reinterpret_cast<const u8 *>(first_vertices.data()), sizeof(first_vertices));
        const auto prelude_version = phase_buffer->CurrentDataVersion();
        const auto prelude_owner = prelude_version.PinUploadOwner();
        check(prelude_version._persistent_upload && prelude_owner != nullptr,
              "A prelude update must own upload storage independently of the previous frame slot");
        Ailu::Tests::AdvanceStandaloneFrameForValidation(frames);
        phase_buffer->SetData(reinterpret_cast<const u8 *>(second_vertices.data()), sizeof(second_vertices));
        const auto recording_version = phase_buffer->CurrentDataVersion();
        check(!recording_version._persistent_upload && recording_version._upload._frame_slot == frames.GetActiveFrameSlot(),
              "An open frontend recording phase must retain the pooled frame-upload path");
        frames.CloseFrontendUploadPhase();
        const std::array<float, 9> after_terminal_vertices{41.f, 42.f, 43.f, 44.f, 45.f, 46.f, 47.f, 48.f, 49.f};
        phase_buffer->SetData(reinterpret_cast<const u8 *>(after_terminal_vertices.data()), sizeof(after_terminal_vertices));
        const auto after_terminal_version = phase_buffer->CurrentDataVersion();
        const auto after_terminal_owner = after_terminal_version.PinUploadOwner();
        check(after_terminal_version._persistent_upload && after_terminal_owner != nullptr,
              "An update after frontend terminal close must use persistent upload storage");
        // No consumer is enqueued before rotating and overwriting every frame slot, including the original recording slot.
        for (u32 slot = 0u; slot < FrameResourceManager::kFrameResourceSlotCount; ++slot)
        {
            Ailu::Tests::AdvanceStandaloneFrameForValidation(frames);
            auto poison = frames.AllocFrameUpload(4096u, 16u);
            std::memset(poison._cpu_ptr, 0xcd, poison._size);
        }
        frames.CloseFrontendUploadPhase();
        check(std::memcmp(prelude_version._upload._cpu_ptr, first_vertices.data(), sizeof(first_vertices)) == 0,
              "Slot reuse must preserve upload bytes authored before frontend recording opened");
        check(std::memcmp(after_terminal_version._upload._cpu_ptr, after_terminal_vertices.data(), sizeof(after_terminal_vertices)) == 0,
              "Slot reuse must preserve upload bytes authored after frontend recording closed");
        auto phase_command = RHICommandBufferPool::Get("Frontend upload phase native oracle");
        try
        {
            auto *native_command = static_cast<D3DCommandBuffer *>(phase_command.get());
            auto *native_buffer = static_cast<D3DGPUBuffer *>(phase_buffer.get());
            native_command->EnsureBufferVersion(native_buffer, after_terminal_version);
            const D3DResource selected_native = native_command->ResolveBufferResource(native_buffer);
            native_command->EnsureBufferVersion(native_buffer, prelude_version);
            void *native_bytes = nullptr;
            if (FAILED(selected_native->Map(0u, &read_vertices, &native_bytes)))
                throw std::runtime_error("Cannot map the retained frontend-boundary native upload version");
            const bool native_version_unchanged = std::memcmp(native_bytes, after_terminal_vertices.data(), sizeof(after_terminal_vertices)) == 0;
            selected_native->Unmap(0u, &no_write);
            check(native_version_unchanged, "Native version materialization must preserve out-of-phase bytes across slot reuse and version switches");
        }
        catch (...)
        {
            RHICommandBufferPool::Release(phase_command);
            throw;
        }
        RHICommandBufferPool::Release(phase_command);
        RunGeometryRasterVersionOracle(directory, layout);
        RunGpuOnlyGeometryStreamVersionOracle(directory);
        RunCommandPoolCleanupConcurrencyOracle(directory);
        std::ofstream(directory / "geometry-binding-snapshot-validation.json")
            << "{\"passed\":true,\"cached_snapshot_reuse\":true,\"cpu_vertex_cow\":true,\"cpu_index_cow\":true,"
               "\"gpu_stream_owner_snapshot\":true,\"gpu_stream_data_versions\":true,\"persistent_owner\":true,"
               "\"unsubmitted_draw_native_snapshots\":true,\"first_use_materialization\":true,"
               "\"prelude_and_after_terminal_persistent\":true,\"recording_phase_uses_frame_slot\":true,"
               "\"persistent_bytes_survive_slot_reuse\":true,\"frontend_boundary_native_version\":true,"
               "\"native_raster_interleaved_vertex_versions\":true,\"native_raster_interleaved_index_versions\":true,"
               "\"worker_upload_prefill_before_draw\":true,\"pending_draw_set_data_cow\":true,"
               "\"submitted_inflight_worker_mutation_rejected\":true,\"completed_owner_worker_reuse\":true,"
               "\"cpu_only_geometry_ready_under_gpu_gate\":true,\"cpu_only_set_data_does_not_signal_fence\":true,"
               "\"gpu_only_two_stream_pending_and_inflight\":true,\"gpu_only_actual_prefix_vertex_counts\":true,"
               "\"gpu_only_two_stream_raster_and_gpu_bytes\":true,"
               "\"command_pool_cleanup_keeps_other_ready_lists_available\":true,\"command_pool_checked_out_capacity_still_rejected\":true}\n";
    }
}
