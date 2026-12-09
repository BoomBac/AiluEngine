#pragma once

#include "DrawCapturePrototypeDiagnostic.h"
#include "Render/CommandBuffer.h"
#include <exception>

namespace Ailu::Tests
{
    inline void RunGeometrySnapshotCacheValidation(const std::filesystem::path &directory)
    {
        using namespace Render;
        using DrawCapturePrototype::Require;
        using DrawCapturePrototype::ReadNativeByte;
        const auto mesh = Mesh::s_cube.lock();
        Require(mesh && mesh->GetVertexBuffer(), "Cache validation requires the production cube layout");
        const auto layout = mesh->GetVertexBuffer()->GetLayout();
        auto geometry = DrawCapturePrototype::MakeGeometry(layout, 2000u);
        auto *vertices = geometry._vertices.get();
        auto *indices = geometry._indices.get();
        std::vector<u8> bytes(3u * layout.GetStride(0u), 0x5au);
        u32 index_bytes[]{2u, 1u, 0u};
        CommandBuffer command("Production geometry snapshot cache");
        const auto append = [&]
        {
            command.DrawSceneMesh(vertices, indices, nullptr, 0u, 0u, CBufferPrimitiveDrawData{17u}, 1u);
        };
        const auto draw = [&](u32 index) -> const CommandDraw & { return *static_cast<const CommandDraw *>(command.GetCommands().at(index)); };
        const auto worker = [](auto &&operation)
        {
            std::exception_ptr error;
            std::thread thread([&]
            {
                try { operation(); }
                catch (...) { error = std::current_exception(); }
            });
            thread.join();
            if (error)
                std::rethrow_exception(error);
        };
        append();
        append();
        Require(command.GetCommands().size() == 2u && draw(0u)._vertex_bindings == draw(1u)._vertex_bindings &&
                    draw(0u)._index_bindings == draw(1u)._index_bindings && draw(1u)._instance_count == 1u,
                "Cache changed draw count, instance count or unchanged snapshot identity");
        bool vertex_rejected = false, index_rejected = false;
        worker([&]
        {
            try { vertices->SetData(bytes.data(), static_cast<u32>(bytes.size()), 0u, 0u); }
            catch (const std::logic_error &) { vertex_rejected = true; }
            try { indices->SetData(reinterpret_cast<const u8 *>(index_bytes), sizeof(index_bytes)); }
            catch (const std::logic_error &) { index_rejected = true; }
        });
        Require(vertex_rejected && index_rejected, "Cached packets lost their pending-backing protection");
        vertices->SetData(bytes.data(), static_cast<u32>(bytes.size()), 0u, 0u);
        indices->SetData(reinterpret_cast<const u8 *>(index_bytes), sizeof(index_bytes));
        append();
        Require(draw(0u)._vertex_bindings != draw(2u)._vertex_bindings && draw(0u)._index_bindings != draw(2u)._index_bindings,
                "Production mutation tokens did not invalidate the cache");
        Require(ReadNativeByte(draw(0u)._vertex_bindings->_native_bindings) == 0u &&
                    ReadNativeByte(draw(2u)._vertex_bindings->_native_bindings) == 0x5au &&
                    ReadNativeByte(draw(0u)._index_bindings->_native_bindings) == 0u &&
                    ReadNativeByte(draw(2u)._index_bindings->_native_bindings) == 2u,
                "Cached old/new packets lost their native COW bytes");

        // Destroy transferred packets, then immediately reuse the frontend/pool slots: borrowed cache owners must be gone.
        auto transferred = command.TakeCommands();
        for (auto *packet : transferred)
        {
            CommandPool::Get().DeAlloc(packet);
        }
        transferred.clear();
        const auto vertex_native = vertices->NativeResource()._res;
        const auto index_native = indices->NativeResource()._res;
        const auto vertex_upload = vertices->UploadRevision(), index_upload = indices->UploadRevision();
        const auto vertex_revision = vertices->BindingSnapshotCacheRevision(), index_revision = indices->BindingSnapshotCacheRevision();
        worker([&]
        {
            vertices->SetData(bytes.data(), 2u * layout.GetStride(0u), 0u, 0u);
            indices->SetData(reinterpret_cast<const u8 *>(index_bytes), 2u * sizeof(u32));
        });
        Require(vertices->UploadRevision() == vertex_upload && indices->UploadRevision() == index_upload &&
                    vertices->NativeResource()._res == vertex_native && indices->NativeResource()._res == index_native &&
                    vertices->BindingSnapshotCacheRevision() != vertex_revision && indices->BindingSnapshotCacheRevision() != index_revision,
                "Transfer/cache owners changed exclusive worker updates or failed to publish new tokens");
        append();
        Require(draw(0u)._vertex_bindings->_vertex_count == 2u && draw(0u)._index_bindings->_index_count == 2u,
                "Reused frontend captured stale in-place counts");
        command.Clear();
        worker([&]
        {
            vertices->SetData(bytes.data(), static_cast<u32>(bytes.size()), 0u, 0u);
            indices->SetData(reinterpret_cast<const u8 *>(index_bytes), sizeof(index_bytes));
        });
        Require(vertices->UploadRevision() == vertex_upload && indices->UploadRevision() == index_upload,
                "Clear left an additional cache-owned reader");
        append();
        vertices->SetStream(nullptr, static_cast<u32>(bytes.size()), 0u, true);
        indices->Resize(6u);
        append();
        Require(ReadNativeByte(draw(0u)._vertex_bindings->_native_bindings) == 0x5au &&
                    ReadNativeByte(draw(1u)._vertex_bindings->_native_bindings) == 0u &&
                    draw(0u)._index_bindings != draw(1u)._index_bindings,
                "SetStream/Resize/native replacement reused a stale binding");
        command.Clear();

        const RHI::BufferDesc stream_desc{static_cast<u64>(bytes.size()), RHI::EBufferUsage::kVertex, RHI::EMemoryUsage::kCpuUpload};
        auto stream = GPUBuffer::CreateSync(stream_desc, "Production cache fallback stream");
        stream->SetPersistentData(bytes.data(), static_cast<u32>(bytes.size()));
        vertices->SetGpuStream(stream.get(), static_cast<u32>(bytes.size()), 0u);
        Require(vertices->BindingSnapshotCacheRevision() == 0u, "GPU streams must bypass the wrapper-only cache");
        append();
        const auto generation = draw(0u)._vertex_bindings->_streams[0]._data_version._generation;
        bytes[0] = 0x6bu;
        stream->SetPersistentData(bytes.data(), static_cast<u32>(bytes.size()));
        append();
        const auto *old_bytes = static_cast<const u8 *>(draw(0u)._vertex_bindings->_streams[0]._data_version._upload._cpu_ptr);
        const auto *new_bytes = static_cast<const u8 *>(draw(1u)._vertex_bindings->_streams[0]._data_version._upload._cpu_ptr);
        Require(draw(1u)._vertex_bindings->_streams[0]._data_version._generation != generation &&
                    old_bytes[0] == 0x5au && new_bytes[0] == 0x6bu,
                "GPU stream fallback missed a child data-generation change");
        command.Clear();
        vertices->SetStream(nullptr, static_cast<u32>(bytes.size()), 0u, true);
        Require(vertices->BindingSnapshotCacheRevision() != 0u, "Returning to CPU geometry did not restore cache eligibility");
        append();
        Require(!draw(0u)._vertex_bindings->_streams[0]._gpu_buffer, "CPU restoration retained the previous GPU stream");
        command.Clear();

        // First VB capture succeeds on a worker, first-use IB materialization throws before packet commit.
        auto unready_index = IndexBuffer::Create(index_bytes, 3u, "Cache exception index", true);
        bool failed = false;
        worker([&]
        {
            try { command.DrawSceneMesh(vertices, unready_index.get(), nullptr, 0u, 0u, CBufferPrimitiveDrawData{19u}, 1u); }
            catch (const std::logic_error &) { failed = true; }
        });
        Require(failed && command.GetCommands().empty(), "Failed draw was committed or escaped first-use owner checks");
        append();
        append();
        Require(command.GetCommands().size() == 2u && draw(0u)._vertex_bindings && draw(1u)._vertex_bindings == draw(0u)._vertex_bindings,
                "Failed packet poisoned the committed cache owner");
        command.Clear();
        std::ofstream(directory / "production-geometry-snapshot-cache.json")
            << "{\"passed\":true,\"draw_count_preserved\":true,\"pending_worker_rejected\":true,\"native_cow_bytes\":true,"
               "\"take_commands_invalidation\":true,\"clear_releases_readers\":true,\"inplace_counts\":true,\"stream_resize_invalidation\":true,"
               "\"gpu_child_generation_fallback\":true,\"cpu_eligibility_restored\":true,\"failed_packet_rollback\":true}\n";
    }
}
