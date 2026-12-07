#pragma once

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
        frames.NewFrame(frames.GetActiveFrameId() == ~u64(0) ? 0u : frames.GetActiveFrameId() + 1u);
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
        frames.NewFrame(frames.GetActiveFrameId() == ~u64(0) ? 0u : frames.GetActiveFrameId() + 1u);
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
            frames.NewFrame(frames.GetActiveFrameId() == ~u64(0) ? 0u : frames.GetActiveFrameId() + 1u);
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
        std::ofstream(directory / "geometry-binding-snapshot-validation.json")
            << "{\"passed\":true,\"cached_snapshot_reuse\":true,\"cpu_vertex_cow\":true,\"cpu_index_cow\":true,"
               "\"gpu_stream_owner_snapshot\":true,\"gpu_stream_data_versions\":true,\"persistent_owner\":true,"
               "\"unsubmitted_draw_native_snapshots\":true,\"first_use_materialization\":true,"
               "\"prelude_and_after_terminal_persistent\":true,\"recording_phase_uses_frame_slot\":true,"
               "\"persistent_bytes_survive_slot_reuse\":true,\"frontend_boundary_native_version\":true,"
               "\"native_raster_interleaved_vertex_versions\":true,\"native_raster_interleaved_index_versions\":true,"
               "\"worker_upload_prefill_before_draw\":true,\"pending_draw_set_data_cow\":true,"
               "\"submitted_inflight_worker_mutation_rejected\":true,\"completed_owner_worker_reuse\":true,"
               "\"cpu_only_geometry_ready_under_gpu_gate\":true,\"cpu_only_set_data_does_not_signal_fence\":true}\n";
    }
}
