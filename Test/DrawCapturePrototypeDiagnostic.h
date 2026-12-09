#pragma once

#include "Render/Buffer.h"
#include "Render/GfxCommand.h"
#include "Render/GraphicsContext.h"
#include "Render/Mesh.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <numeric>
#include <thread>
#include <vector>
#include <d3d12.h>

namespace Ailu::Tests::DrawCapturePrototype
{
    // Test-only packet: no backend decoder ever consumes it. Indirect-only members live in the derived prototype.
    struct DirectDraw : Render::TypedGfxCommand<Render::EGpuCommandType::kDraw>
    {
        Render::MaterialDrawState _material_draw_state;
        Render::BufferHandle _vb;
        Render::BufferHandle _ib;
        Ref<const Render::VertexBufferBindingSnapshot> _vertex_bindings;
        Ref<const Render::IndexBufferBindingSnapshot> _index_bindings;
        ObjectId _material_id = kInvalidObjectId;
        u16 _pass_index;
        u32 _variant_override_hash = UINT32_MAX;
        Render::BufferHandle _per_obj_cb;
        Render::CBufferPrimitiveDrawData _primitive_draw_data{};
        bool _is_scene_primitive_draw = false;
        u32 _instance_count;
        u32 _start_instance;
        u16 _sub_mesh;
        u32 _vertex_count;
        u32 _index_start;
        u32 _index_num;
        Render::BufferHandle _arg_buffer;
        u32 _arg_offset;
        bool _is_indirect = false;
    };

    struct IndirectDraw : DirectDraw
    {
        Ref<Render::GPUBuffer> _argument_owner;
        Ref<Render::GpuResource> _argument_upload_owner;
        Render::BufferDataVersion _argument_version;
        IndirectDraw() : DirectDraw{} { _is_indirect = true; }
    };

    static_assert(sizeof(DirectDraw) < sizeof(Render::CommandDraw));
    static_assert(sizeof(IndirectDraw) <= sizeof(Render::CommandPayload::_storage));

    inline void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    struct Geometry
    {
        Ref<Render::VertexBuffer> _vertices;
        Ref<Render::IndexBuffer> _indices;
        // Explicit test mutation token. Production invalidation wiring is deliberately NOT supplied by this prototype.
        u64 _revision = 1u;
        bool _cacheable = true;
    };

    inline Geometry MakeGeometry(const Render::VertexBufferLayout &layout, u32 index)
    {
        Geometry geometry;
        geometry._vertices = Render::VertexBuffer::Create(layout, std::format("Prototype vertices {}", index));
        geometry._vertices->EnableBindlessSRV(false);
        for (u8 stream = 0u; stream < layout.GetStreamCount(); ++stream)
        {
            geometry._vertices->SetStream(nullptr, 3u * layout.GetStride(stream), stream, true);
        }
        u32 indices[]{0u, 1u, 2u};
        geometry._indices = Render::IndexBuffer::Create(indices, 3u, std::format("Prototype indices {}", index), true);
        geometry._indices->EnableBindlessSRV(false);
        Render::GraphicsContext::Get().CreateResourceSync(geometry._vertices.get());
        Render::GraphicsContext::Get().CreateResourceSync(geometry._indices.get());
        static_cast<void>(geometry._vertices->CaptureBindingSnapshot());
        static_cast<void>(geometry._indices->CaptureBindingSnapshot());
        return geometry;
    }

    struct CacheStatistics
    {
        u32 _full_captures = 0u;
        u32 _cache_hits = 0u;
    };

    class CaptureCache
    {
        template<typename snapshot_t>
        struct Entry
        {
            Render::BufferHandle _handle{};
            u64 _revision = 0u;
            u64 _epoch = 0u;
            // Borrow a Ref inside an already committed packet. Do not add a cache-owned reader to the backing.
            const Ref<const snapshot_t> *_owner = nullptr;
        };

        static constexpr u32 kEntryCount = 1024u;
        std::array<Entry<Render::VertexBufferBindingSnapshot>, kEntryCount> _vertices{};
        std::array<Entry<Render::IndexBufferBindingSnapshot>, kEntryCount> _indices{};
        u64 _epoch = 1u;

        static u32 Slot(Render::BufferHandle handle) { return (handle._index * 0x9e3779b9u) >> 22u; }

        template<typename snapshot_t, typename capture_t>
        Ref<const snapshot_t> Get(const Entry<snapshot_t> &entry, Render::BufferHandle handle, const Geometry &geometry,
                                 CacheStatistics &statistics, capture_t &&capture)
        {
            if (geometry._cacheable && entry._epoch == _epoch && entry._handle == handle && entry._revision == geometry._revision)
            {
                ++statistics._cache_hits;
                return *entry._owner;
            }
            ++statistics._full_captures;
            return capture();
        }

    public:
        void Invalidate()
        {
            ++_epoch;
            if (_epoch == 0u)
            {
                _vertices = {};
                _indices = {};
                _epoch = 1u;
            }
        }

        template<typename packet_t>
        void Capture(packet_t &packet, const Geometry &geometry, CacheStatistics &statistics)
        {
            packet._vertex_bindings = Get(_vertices[Slot(packet._vb)], packet._vb, geometry, statistics,
                                           [&geometry] { return geometry._vertices->CaptureBindingSnapshot(); });
            Require(geometry._indices != nullptr, "Injected missing index source");
            packet._index_bindings = Get(_indices[Slot(packet._ib)], packet._ib, geometry, statistics,
                                          [&geometry] { return geometry._indices->CaptureBindingSnapshot(); });
        }

        template<typename packet_t>
        void Commit(const packet_t &packet, const Geometry &geometry) noexcept
        {
            if (!geometry._cacheable)
                return;
            _vertices[Slot(packet._vb)] = {packet._vb, geometry._revision, _epoch, &packet._vertex_bindings};
            _indices[Slot(packet._ib)] = {packet._ib, geometry._revision, _epoch, &packet._index_bindings};
        }
    };

    template<typename packet_t, bool cached>
    class Recorder
    {
        struct PacketDestructor
        {
            void operator()(packet_t *packet) const noexcept { packet->~packet_t(); }
        };

        Render::CommandPayload *_slots;
        u32 _capacity;
        std::vector<packet_t *> _packets;
        CaptureCache _cache;

    public:
        CacheStatistics _statistics;
        Recorder(Render::CommandPayload *slots, u32 capacity) : _slots(slots), _capacity(capacity) { _packets.reserve(capacity); }
        ~Recorder() { Clear(); }

        void Append(const Geometry &geometry, u32 primitive)
        {
            Require(_packets.size() < _capacity && geometry._vertices != nullptr, "Invalid prototype recording input");
            auto *packet = Render::ConstructCommand<packet_t>(&_slots[_packets.size()]);
            std::unique_ptr<packet_t, PacketDestructor> pending(packet);
            packet->_vb = geometry._vertices->TypedHandle<Render::BufferTag>();
            packet->_ib = geometry._indices ? geometry._indices->TypedHandle<Render::BufferTag>() : Render::BufferHandle{};
            if constexpr (cached)
                _cache.Capture(*packet, geometry, _statistics);
            else
            {
                ++_statistics._full_captures;
                packet->_vertex_bindings = geometry._vertices->CaptureBindingSnapshot();
                Require(geometry._indices != nullptr, "Missing prototype index source");
                ++_statistics._full_captures;
                packet->_index_bindings = geometry._indices->CaptureBindingSnapshot();
            }
            packet->_sub_mesh = 0u;
            packet->_pass_index = 0u;
            packet->_primitive_draw_data = Render::CBufferPrimitiveDrawData{primitive};
            packet->_is_scene_primitive_draw = true;
            packet->_instance_count = 1u;
            _packets.push_back(packet);
            if constexpr (cached)
                _cache.Commit(*packet, geometry);
            pending.release();
        }

        void Clear() noexcept
        {
            _cache.Invalidate(); // Borrowed owners must be invalidated before destruction or slot reuse.
            for (auto *packet : _packets)
            {
                packet->~packet_t();
            }
            _packets.clear();
        }

        const packet_t &At(u32 index) const { return *_packets.at(index); }
        size_t Size() const { return _packets.size(); }

        u64 RecordAndClear(const std::vector<Geometry> &geometries, u32 count)
        {
            _statistics = {};
            for (u32 draw = 0u; draw < count; ++draw)
            {
                Append(geometries[draw % geometries.size()], draw);
            }
            const auto &last = At(count - 1u);
            Require(last._primitive_draw_data._primitive_base == count - 1u && last._instance_count == 1u, "Draw identity changed");
            const u64 checksum = Size() + last._vertex_bindings->_vertex_count + last._index_bindings->_index_count;
            Clear();
            return checksum;
        }
    };

    inline u8 ReadNativeByte(const Ref<const Render::GeometryNativeBindings> &bindings)
    {
        auto *resource = static_cast<ID3D12Resource *>(bindings->NativeResource()._res);
        Require(resource != nullptr, "Missing prototype native backing");
        void *mapped = nullptr;
        const D3D12_RANGE read_range{0u, 1u};
        Require(SUCCEEDED(resource->Map(0u, &read_range, &mapped)), "Cannot inspect prototype upload backing");
        const u8 value = *static_cast<const u8 *>(mapped);
        const D3D12_RANGE no_write{0u, 0u};
        resource->Unmap(0u, &no_write);
        return value;
    }

    template<typename packet_t>
    void CheckOwnership(const Render::VertexBufferLayout &layout, u32 fixture_index)
    {
        auto geometry = MakeGeometry(layout, fixture_index);
        auto slots = std::make_unique<Render::CommandPayload[]>(4u);
        Recorder<packet_t, true> recorder(slots.get(), 4u);
        recorder.Append(geometry, 7u);
        const auto old_vertex_native = recorder.At(0u)._vertex_bindings->_native_bindings->NativeResource()._res;
        const auto old_index_native = recorder.At(0u)._index_bindings->_native_bindings->NativeResource()._res;
        std::weak_ptr<const Render::VertexBufferBindingSnapshot> old_vertex = recorder.At(0u)._vertex_bindings;
        std::weak_ptr<const Render::IndexBufferBindingSnapshot> old_index = recorder.At(0u)._index_bindings;
        auto invalid = geometry;
        invalid._indices.reset();
        bool failed = false;
        try
        {
            recorder.Append(invalid, 8u);
        }
        catch (const std::runtime_error &)
        {
            failed = true;
        }
        Require(failed && recorder.Size() == 1u, "Failed packet was committed");
        recorder.Append(geometry, 8u);
        Require(recorder.At(1u)._vertex_bindings == recorder.At(0u)._vertex_bindings, "Failure poisoned borrowed cache owner");

        std::vector<u8> new_vertices(3u * layout.GetStride(0u), 0x5au);
        bool rejected = false;
        std::exception_ptr pending_error;
        std::thread pending_writer([&]
        {
            try
            {
                geometry._vertices->SetData(new_vertices.data(), static_cast<u32>(new_vertices.size()), 0u, 0u);
            }
            catch (const std::logic_error &)
            {
                rejected = true;
            }
            catch (...)
            {
                pending_error = std::current_exception();
            }
        });
        pending_writer.join();
        if (pending_error)
            std::rethrow_exception(pending_error);
        Require(rejected, "Pending packet did not protect its old backing against worker mutation");
        geometry._vertices->SetData(new_vertices.data(), static_cast<u32>(new_vertices.size()), 0u, 0u);
        ++geometry._revision;
        recorder.Append(geometry, 9u);
        Require(recorder.At(2u)._vertex_bindings->_native_bindings->NativeResource()._res != old_vertex_native, "VB COW was lost");
        Require(ReadNativeByte(recorder.At(0u)._vertex_bindings->_native_bindings) == 0u, "Old VB bytes were overwritten");
        Require(ReadNativeByte(recorder.At(2u)._vertex_bindings->_native_bindings) == 0x5au, "New VB bytes were not captured");
        u32 new_indices[]{2u, 1u, 0u};
        geometry._indices->SetData(reinterpret_cast<u8 *>(new_indices), sizeof(new_indices));
        ++geometry._revision;
        recorder.Append(geometry, 10u);
        Require(recorder.At(3u)._index_bindings->_native_bindings->NativeResource()._res != old_index_native, "IB COW was lost");
        Require(ReadNativeByte(recorder.At(0u)._index_bindings->_native_bindings) == 0u, "Old IB bytes were overwritten");
        Require(ReadNativeByte(recorder.At(3u)._index_bindings->_native_bindings) == 2u, "New IB bytes were not captured");
        const auto vertex_native = recorder.At(3u)._vertex_bindings->_native_bindings->NativeResource()._res;
        const auto vertex_upload_revision = geometry._vertices->UploadRevision();
        const auto index_upload_revision = geometry._indices->UploadRevision();
        recorder.Clear();
        Require(old_vertex.expired() && old_index.expired(), "Borrowed cache retained cancelled packet owners");
        std::exception_ptr error;
        std::thread exclusive_writer([&]
        {
            try
            {
                geometry._vertices->SetData(new_vertices.data(), static_cast<u32>(new_vertices.size()), 0u, 0u);
                geometry._indices->SetData(reinterpret_cast<u8 *>(new_indices), sizeof(new_indices));
            }
            catch (...)
            {
                error = std::current_exception();
            }
        });
        exclusive_writer.join();
        if (error)
            std::rethrow_exception(error);
        Require(geometry._vertices->UploadRevision() == vertex_upload_revision && geometry._indices->UploadRevision() == index_upload_revision,
                "Cache changed exclusive in-place mutation semantics");
        recorder.Append(geometry, 11u); // Keep the token unchanged: Clear must prevent dereferencing a reused slot's old owner.
        Require(recorder.At(0u)._vertex_bindings->_native_bindings->NativeResource()._res == vertex_native, "Exclusive VB was recreated");
        recorder.Clear();
        geometry._cacheable = false;
        recorder._statistics = {};
        recorder.Append(geometry, 12u);
        recorder.Append(geometry, 13u);
        Require(recorder._statistics._full_captures == 4u && recorder._statistics._cache_hits == 0u, "Uncacheable fallback was skipped");
    }

    template<typename packet_t>
    u64 ConstructAndDestroy(Render::CommandPayload *slots, u32 count)
    {
        for (u32 index = 0u; index < count; ++index)
        {
            Render::ConstructCommand<packet_t>(&slots[index]);
        }
        u64 checksum = 0u;
        for (u32 index = 0u; index < count; ++index)
        {
            auto *packet = reinterpret_cast<packet_t *>(slots[index].Data());
            checksum += packet->GetCmdType() == Render::EGpuCommandType::kDraw;
            packet->~packet_t();
        }
        return checksum;
    }

    inline void Run(const std::filesystem::path &directory)
    {
        constexpr u32 kDrawCount = 4000u;
        constexpr u32 kRepeats = 31u;
        const auto mesh = Render::Mesh::s_cube.lock();
        Require(mesh && mesh->GetVertexBuffer(), "Production cube layout is unavailable");
        const auto layout = mesh->GetVertexBuffer()->GetLayout();
        Require(layout.GetStreamCount() == 4u, "Prototype requires four-stream geometry");
        CheckOwnership<Render::CommandDraw>(layout, 1000u);
        CheckOwnership<DirectDraw>(layout, 1001u);
        auto slots = std::make_unique<Render::CommandPayload[]>(kDrawCount);
        Recorder<Render::CommandDraw, false> baseline(slots.get(), kDrawCount);
        Recorder<Render::CommandDraw, true> cache_only(slots.get(), kDrawCount);
        Recorder<DirectDraw, false> light_only(slots.get(), kDrawCount);
        Recorder<DirectDraw, true> combined(slots.get(), kDrawCount);
        std::ofstream csv(directory / "draw-capture-prototype.csv");
        Require(csv.good(), "Cannot open prototype CSV");
        csv << "geometry_count,repeat,order,variant,recorded_draw_count,record_clear_ms,full_captures,cache_hits,checksum\n";
        csv << std::setprecision(10);
        u64 checksum = 0u;
        const auto measure = [&](auto &&operation)
        {
            const auto begin = std::chrono::steady_clock::now();
            checksum += operation();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        };
        for (const u32 geometry_count : {1u, 8u, 64u})
        {
            std::vector<Geometry> geometries;
            geometries.reserve(geometry_count);
            for (u32 index = 0u; index < geometry_count; ++index)
            {
                geometries.push_back(MakeGeometry(layout, index));
            }
            Render::GraphicsContext::Get().WaitForGpu();
            checksum += baseline.RecordAndClear(geometries, kDrawCount);
            checksum += cache_only.RecordAndClear(geometries, kDrawCount);
            checksum += light_only.RecordAndClear(geometries, kDrawCount);
            checksum += combined.RecordAndClear(geometries, kDrawCount);
            for (u32 repeat = 0u; repeat < kRepeats; ++repeat)
            {
                for (u32 order = 0u; order < 4u; ++order)
                {
                    const u32 variant = ((repeat & 1u) != 0u ? 3u - order : order) + repeat / 2u;
                    const u32 selected = variant % 4u;
                    CacheStatistics statistics;
                    double elapsed = 0.0;
                    if (selected == 0u)
                    {
                        elapsed = measure([&] { return baseline.RecordAndClear(geometries, kDrawCount); });
                        statistics = baseline._statistics;
                    }
                    else if (selected == 1u)
                    {
                        elapsed = measure([&] { return cache_only.RecordAndClear(geometries, kDrawCount); });
                        statistics = cache_only._statistics;
                    }
                    else if (selected == 2u)
                    {
                        elapsed = measure([&] { return light_only.RecordAndClear(geometries, kDrawCount); });
                        statistics = light_only._statistics;
                    }
                    else
                    {
                        elapsed = measure([&] { return combined.RecordAndClear(geometries, kDrawCount); });
                        statistics = combined._statistics;
                    }
                    Require(statistics._full_captures + statistics._cache_hits == 2u * kDrawCount, "Geometry capture count changed");
                    if (selected == 0u || selected == 2u)
                        Require(statistics._full_captures == 2u * kDrawCount, "Baseline did not exercise full captures");
                    csv << geometry_count << ',' << repeat << ',' << order << ',' << selected << ',' << kDrawCount << ',' << elapsed << ','
                        << statistics._full_captures << ',' << statistics._cache_hits << ',' << checksum << '\n';
                }
            }
        }
        std::ofstream ctor_csv(directory / "draw-construction-prototype.csv");
        Require(ctor_csv.good(), "Cannot open constructor CSV");
        ctor_csv << "repeat,current_ms,direct_ms\n" << std::setprecision(10);
        for (u32 repeat = 0u; repeat < kRepeats; ++repeat)
        {
            double current = 0.0;
            double direct = 0.0;
            const auto measure_current = [&] { return measure([&] { return ConstructAndDestroy<Render::CommandDraw>(slots.get(), kDrawCount); }); };
            const auto measure_direct = [&] { return measure([&] { return ConstructAndDestroy<DirectDraw>(slots.get(), kDrawCount); }); };
            if ((repeat & 1u) == 0u)
            {
                current = measure_current();
                direct = measure_direct();
            }
            else
            {
                direct = measure_direct();
                current = measure_current();
            }
            ctor_csv << repeat << ',' << current << ',' << direct << '\n';
        }
        std::ofstream summary(directory / "draw-capture-prototype.json");
        Require(summary.good(), "Cannot open prototype summary");
        summary << "{\"completed\":true,\"recorded_draw_count\":" << kDrawCount << ",\"repeats\":" << kRepeats
                << ",\"current_packet_bytes\":" << sizeof(Render::CommandDraw) << ",\"direct_packet_bytes\":" << sizeof(DirectDraw)
                << ",\"indirect_packet_bytes\":" << sizeof(IndirectDraw) << ",\"slot_bytes\":" << sizeof(Render::CommandPayload)
                << ",\"cache_bytes_per_recorder\":" << sizeof(CaptureCache) << ",\"checksum\":" << checksum
                << ",\"ownership_checks\":true,\"scope\":\"Unsubmitted CPU-only prototype on identical preallocated slots; real VB/IB snapshots; "
                   "explicit test mutation tokens; no production invalidation wiring, pool acquisition, material capture, GPU draw, "
                   "or Editor throughput proof\"}\n";
    }
}
