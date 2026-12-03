#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"
#include "Render/Buffer.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "pch.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include <unordered_set>
#include <utility>

namespace Ailu::Render
{
    namespace
    {
#if defined(_DEBUG)
        std::atomic<u64> s_gpu_resolve_count{0u};
        std::atomic<u64> s_gpu_resolve_invalid_handle_count{0u};
#endif
        // 最近一次帧边界快照，供自动化/UI 读取（与 RenderingStates::DisplayData 同语义）。
        GpuResourceResolveStats s_resolve_snapshot;
    }

    GpuResourceRegistry &GpuResourceRegistry::Get()
    {
        static GpuResourceRegistry s_registry;
        return s_registry;
    }

    GpuResourceResolveStats GpuResourceRegistry::TakeResolveStats()
    {
        GpuResourceResolveStats stats;
#if defined(_DEBUG)
        stats._total_resolve_count = s_gpu_resolve_count.exchange(0u, std::memory_order_acq_rel);
        stats._invalid_handle_resolve_count = s_gpu_resolve_invalid_handle_count.exchange(0u, std::memory_order_acq_rel);
#endif
        s_resolve_snapshot = stats;
        return stats;
    }

    GpuResourceResolveStats GpuResourceRegistry::GetResolveStats()
    {
        return s_resolve_snapshot;
    }

    void GpuResourceRegistry::ResetResolveStats()
    {
#if defined(_DEBUG)
        s_gpu_resolve_count.store(0u, std::memory_order_relaxed);
        s_gpu_resolve_invalid_handle_count.store(0u, std::memory_order_relaxed);
#endif
    }

    GpuResourceHandle GpuResourceRegistry::Add(std::unique_ptr<GpuResource> resource)
    {
        if (resource == nullptr)
            return {};

        std::lock_guard lock(_pending_mutation_mutex);
        GpuResourceHandle handle;
        if (!_available_handles.empty())
        {
            handle = _available_handles.back();
            _available_handles.pop_back();
        }
        else
        {
            handle = {_next_slot_index++, 1u};
        }
        resource->SetHandle(handle);
        _pending_adds.emplace_back(PendingGpuResourceAdd{handle, std::move(resource)});
        return handle;
    }

    GpuResource *GpuResourceRegistry::Resolve(GpuResourceHandle handle)
    {
#if defined(_DEBUG)
        AL_ASSERT(!_is_syncing.load(std::memory_order_acquire));
        s_gpu_resolve_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        if (handle._index >= _published_slot_count)
        {
#if defined(_DEBUG)
            s_gpu_resolve_invalid_handle_count.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        auto &slot = _published_slots[handle._index];
        if (slot._state != EGpuResourceSlotState::kAlive || slot._generation != handle._generation)
            return nullptr;
        return slot._resource.get();
    }

    const GpuResource *GpuResourceRegistry::Resolve(GpuResourceHandle handle) const
    {
#if defined(_DEBUG)
        AL_ASSERT(!_is_syncing.load(std::memory_order_acquire));
        s_gpu_resolve_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        if (handle._index >= _published_slot_count)
        {
#if defined(_DEBUG)
            s_gpu_resolve_invalid_handle_count.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        const auto &slot = _published_slots[handle._index];
        if (slot._state != EGpuResourceSlotState::kAlive || slot._generation != handle._generation)
            return nullptr;
        return slot._resource.get();
    }

    void GpuResourceRegistry::Retire(GpuResourceHandle handle, u64 fence)
    {
        if (!handle.IsValid())
            return;
        std::lock_guard lock(_pending_mutation_mutex);
        _pending_retires.emplace_back(PendingGpuResourceRetire{handle, fence});
    }

    void GpuResourceRegistry::Release(GpuResourceHandle handle)
    {
        if (!handle.IsValid())
            return;
        std::lock_guard lock(_pending_release_mutex);
        _pending_releases.emplace_back(handle);
    }

    Vector<GpuResourceHandle> GpuResourceRegistry::TakePendingReleases()
    {
        std::lock_guard lock(_pending_release_mutex);
        Vector<GpuResourceHandle> pending = std::move(_pending_releases);
        _pending_releases.clear();
        return pending;
    }

    GpuResourcePendingStats GpuResourceRegistry::GetPendingStats() const
    {
        GpuResourcePendingStats stats;
#if defined(_DEBUG)
        std::lock_guard lock(_pending_mutation_mutex);
        stats._pending_add_count = static_cast<u32>(_pending_adds.size());
        stats._pending_retire_count = static_cast<u32>(_pending_retires.size());
#endif
        return stats;
    }

    GpuResourceSyncStats GpuResourceRegistry::GetSyncStats() const
    {
        GpuResourceSyncStats stats;
#if defined(_DEBUG)
        stats._sync_count = _sync_count.load(std::memory_order_relaxed);
        stats._applied_add_count = _applied_add_count.load(std::memory_order_relaxed);
        stats._applied_retire_count = _applied_retire_count.load(std::memory_order_relaxed);
        stats._collected_resource_count = _collected_resource_count.load(std::memory_order_relaxed);
        stats._max_pending_add_count = _max_pending_add_count.load(std::memory_order_relaxed);
        stats._max_pending_retire_count = _max_pending_retire_count.load(std::memory_order_relaxed);
#endif
        return stats;
    }

    namespace
    {
        const char *TextureDimensionToTelemetryString(ETextureDimension dim)
        {
            switch (dim)
            {
            case ETextureDimension::kTex2D: return "tex2d";
            case ETextureDimension::kTex3D: return "tex3d";
            case ETextureDimension::kCube: return "cube";
            case ETextureDimension::kTex2DArray: return "tex2d_array";
            case ETextureDimension::kCubeArray: return "cube_array";
            default: return "unknown";
            }
        }

        String DescribeBufferUsageFlags(RHI::EBufferUsage usage)
        {
            String out;
            auto add = [&](RHI::EBufferUsage bit, const char *name)
            {
                if (!RHI::HasAnyFlags(usage, bit))
                    return;
                if (!out.empty())
                    out += "|";
                out += name;
            };
            add(RHI::EBufferUsage::kVertex, "vertex");
            add(RHI::EBufferUsage::kIndex, "index");
            add(RHI::EBufferUsage::kUniform, "uniform");
            add(RHI::EBufferUsage::kShaderResource, "srv");
            add(RHI::EBufferUsage::kStorage, "uav");
            add(RHI::EBufferUsage::kIndirect, "indirect");
            add(RHI::EBufferUsage::kCopySource, "copy_src");
            add(RHI::EBufferUsage::kCopyDestination, "copy_dst");
            add(RHI::EBufferUsage::kAccelerationStructure, "accel_struct");
            return out.empty() ? String("none") : out;
        }

        String DescribeTextureUsageFlags(RHI::ETextureUsage usage)
        {
            String out;
            auto add = [&](RHI::ETextureUsage bit, const char *name)
            {
                if (!RHI::HasAnyFlags(usage, bit))
                    return;
                if (!out.empty())
                    out += "|";
                out += name;
            };
            add(RHI::ETextureUsage::kSampled, "sampled");
            add(RHI::ETextureUsage::kStorage, "uav");
            add(RHI::ETextureUsage::kColorAttachment, "rtv");
            add(RHI::ETextureUsage::kDepthStencilAttachment, "dsv");
            add(RHI::ETextureUsage::kCopySource, "copy_src");
            add(RHI::ETextureUsage::kCopyDestination, "copy_dst");
            return out.empty() ? String("none") : out;
        }

        u64 ComputeTextureLogicalBytes(const RHI::TextureDesc &phys)
        {
            if (phys._extent._width == 0u || phys._extent._height == 0u)
                return 0u;
            u64 per_layer_bytes = 0u;
            const u32 mip_levels = std::max<u32>(1u, phys._mip_levels);
            for (u32 mip = 0u; mip < mip_levels; ++mip)
            {
                const u32 mw = std::max<u32>(1u, phys._extent._width >> mip);
                const u32 mh = std::max<u32>(1u, phys._extent._height >> mip);
                const u32 md = phys._dimension == RHI::ETextureDimension::k3D ? std::max<u32>(1u, phys._extent._depth >> mip) : 1u;
                RHI::FormatFootprint footprint{};
                if (RHI::CalculateFormatFootprint(phys._format, mw, mh, md, footprint) != RHI::EFormatStatus::kSuccess)
                    return 0u;
                per_layer_bytes += footprint._total_bytes;
            }
            return per_layer_bytes * std::max<u64>(1u, phys._array_layers) * std::max<u64>(1u, phys._sample_count);
        }

        void PopulateInventoryEntry(const GpuResource *res, u32 handle_index, u32 handle_generation,
                                  EGpuResourceLifecycleState state, u64 retire_fence, GpuResourceInventoryEntry &entry)
        {
            entry = GpuResourceInventoryEntry{};
            entry._handle_index = handle_index;
            entry._handle_generation = handle_generation;
            entry._state = state;
            entry._retire_fence = retire_fence;
            if (res == nullptr)
                return;

            entry._object_id = res->ID();
            entry._allocation_owner_id = res->AllocationOwnerId();
            entry._name = res->Name();
            entry._native_version = res->UploadRevision();
            entry._create_frame = res->CreateFrame();
            entry._last_used_frame = res->LastUsedFrame();
            entry._used_bytes = res->GetSize();

            const bool is_pso = (res->GetResourceType() == EGpuResType::kGraphicsPSO);
            const NativeHandle native = is_pso ? NativeHandle{} : const_cast<GpuResource *>(res)->NativeResource();
            entry._native_resource_id = reinterpret_cast<u64>(native._res);
            if (!is_pso && native._res != nullptr && g_pGfxContext != nullptr)
            {
                bool is_dedicated = true;
                g_pGfxContext->QueryNativeResourceBackingInfo(native._res, entry._native_allocation_bytes,
                                                              entry._shared_backing_id, is_dedicated, &entry._allocation);
                if (!entry._native_allocation_bytes.has_value())
                    entry._native_allocation_unavailable_reason = "Backend allocation size unavailable";
                entry._ownership = entry._allocation._placed ? EGpuBackingOwnership::kPlaced :
                    (is_dedicated ? EGpuBackingOwnership::kDedicated : EGpuBackingOwnership::kShared);
            }
            else
            {
                entry._ownership = EGpuBackingOwnership::kNone;
                entry._native_allocation_unavailable_reason = is_pso ? "Pipeline state object has no ID3D12Resource backing"
                    : (native._res == nullptr ? "Native GPU resource not materialized" : "GraphicsContext unavailable");
            }

            if (const auto *tex = dynamic_cast<const Texture *>(res))
            {
                entry._kind = EGpuInventoryKind::kTexture;
                const auto *rt = dynamic_cast<const RenderTexture *>(res);
                if (rt != nullptr && rt->IsSwapChain())
                {
                    entry._ownership = EGpuBackingOwnership::kSwapChain;
                    if (entry._shared_backing_id == 0u)
                        entry._shared_backing_id = entry._native_resource_id;
                }
                entry._owner_tag = rt != nullptr ? (rt->IsSwapChain() ? "SwapChain" : "RenderTexture") : "Texture";
                const RHI::TextureDesc phys = tex->GetPhysicalTextureDesc();
                entry._width = phys._extent._width != 0u ? phys._extent._width : tex->Width();
                entry._height = phys._extent._height != 0u ? phys._extent._height : tex->Height();
                entry._depth = phys._extent._depth;
                entry._mip_levels = phys._mip_levels != 0u ? static_cast<u16>(phys._mip_levels) : tex->MipmapLevel();
                entry._array_size = static_cast<u16>(std::max<u32>(1u, phys._array_layers));
                entry._sample_count = static_cast<u16>(std::max<u32>(1u, phys._sample_count));
                entry._dimension = TextureDimensionToTelemetryString(tex->Dimension());
                entry._format = RHI::GetFormatInfo(phys._format)._name;
                entry._usage_flags = DescribeTextureUsageFlags(phys._usage);
                const u64 computed_logical = ComputeTextureLogicalBytes(phys);
                entry._logical_bytes = computed_logical > 0u ? computed_logical : res->GetSize();
            }
            else if (const auto *buf = dynamic_cast<const GPUBuffer *>(res))
            {
                const auto &rhi_desc = buf->GetResourceDesc();
                entry._kind = RHI::HasAnyFlags(rhi_desc._usage, RHI::EBufferUsage::kAccelerationStructure)
                                      ? EGpuInventoryKind::kAccelerationStructure
                                      : EGpuInventoryKind::kBuffer;
                entry._owner_tag = "GPUBuffer";
                entry._buffer_size = rhi_desc._size;
                // Element geometry belongs to a view, never to the physical allocation. No default view means unknown geometry.
                const auto *view = buf->GetDefaultBufferViewDesc();
                if (view == nullptr) view = buf->GetDefaultBufferViewDesc(true);
                if (view != nullptr && view->_mode != RHI::EBufferViewMode::kAccelerationStructure)
                {
                    const u32 stride = view->_mode == RHI::EBufferViewMode::kStructured ? view->_stride :
                        (view->_mode == RHI::EBufferViewMode::kTyped ? RHI::GetFormatInfo(view->_format)._bytes_per_block : sizeof(u32));
                    if (stride != 0u)
                    {
                        entry._buffer_element_stride = stride;
                        entry._buffer_element_count = static_cast<u32>(view->_size / stride);
                    }
                }
                entry._logical_bytes = rhi_desc._size;
                entry._native_version = std::max<u64>(entry._native_version, buf->DataGeneration());
                entry._usage_flags = DescribeBufferUsageFlags(rhi_desc._usage);
            }
            else if (const auto *cb = dynamic_cast<const ConstantBuffer *>(res))
            {
                entry._kind = EGpuInventoryKind::kBuffer;
                entry._owner_tag = "ConstantBuffer";
                entry._buffer_size = cb->GetRequestedSize();
                entry._logical_bytes = cb->GetRequestedSize();
                entry._usage_flags = "uniform";
                // ConstantBuffer instances sub-allocate from GpuResourceManager pages.
                if (entry._ownership == EGpuBackingOwnership::kDedicated)
                    entry._ownership = EGpuBackingOwnership::kShared;
            }
            else if (const auto *vb = dynamic_cast<const VertexBuffer *>(res))
            {
                entry._kind = EGpuInventoryKind::kBuffer;
                entry._owner_tag = "VertexBuffer";
                entry._buffer_element_count = vb->GetVertexCount();
                entry._buffer_size = res->GetSize();
                entry._logical_bytes = res->GetSize();
                entry._native_version = std::max<u64>(entry._native_version, vb->ContentRevision());
                entry._usage_flags = "vertex";
            }
            else if (const auto *ib = dynamic_cast<const IndexBuffer *>(res))
            {
                entry._kind = EGpuInventoryKind::kBuffer;
                entry._owner_tag = "IndexBuffer";
                entry._buffer_element_count = ib->GetCount();
                entry._buffer_element_stride = sizeof(u32);
                entry._logical_bytes = static_cast<u64>(ib->GetCount()) * sizeof(u32);
                entry._buffer_size = entry._logical_bytes;
                entry._native_version = std::max<u64>(entry._native_version, ib->ContentRevision());
                entry._usage_flags = "index";
            }
            else if (res->GetResourceType() == EGpuResType::kBottomAS || res->GetResourceType() == EGpuResType::kTopAS)
            {
                entry._kind = EGpuInventoryKind::kAccelerationStructure;
                entry._owner_tag = "AccelerationStructure";
                entry._buffer_size = res->GetSize();
                entry._logical_bytes = res->GetSize();
            }
            else if (res->Name().find("UploadBuffer") != String::npos)
            {
                entry._kind = EGpuInventoryKind::kUploadBuffer;
                entry._owner_tag = "UploadBuffer";
                entry._buffer_size = res->GetSize();
                entry._logical_bytes = res->GetSize();
                entry._usage_flags = "upload";
            }
            else
            {
                entry._kind = EGpuInventoryKind::kUnknown;
                entry._owner_tag = "GpuResource";
                entry._logical_bytes = res->GetSize();
            }
        }
    }// namespace

    void GpuResourceRegistry::CaptureQuickSummary(GpuResourceInventorySummary &out_summary) const
    {
        out_summary = GpuResourceInventorySummary{};
        out_summary._available = true;
        out_summary._alive_count = _alive_slot_count.load(std::memory_order_acquire);
        out_summary._retiring_count = _retiring_slot_count.load(std::memory_order_acquire);
        {
            std::lock_guard pending_lock(_pending_mutation_mutex);
            out_summary._pending_add_count = static_cast<u64>(_pending_adds.size());
        }
        out_summary._total_count = out_summary._alive_count + out_summary._retiring_count + out_summary._pending_add_count;
    }

    void GpuResourceRegistry::CaptureInventory(GpuResourceInventorySummary &out_summary, Vector<GpuResourceInventoryEntry> &out_entries,
                                               u32 max_entries, u32 offset, bool include_retiring) const
    {
        out_summary = GpuResourceInventorySummary{};
        out_summary._available = true;
        out_entries.clear();

        struct BorrowedEntry
        {
            u32 _index = 0u;
            u32 _generation = 0u;
            EGpuResourceLifecycleState _state = EGpuResourceLifecycleState::kAlive;
            u64 _retire_fence = 0u;
            const GpuResource *_res = nullptr;
        };

        std::lock_guard state_lock(_slot_snapshot_mutex);
        u64 alive_count = 0u;
        u64 retiring_count = 0u;
        u64 pending_add_count = 0u;
        {
            std::lock_guard pending_lock(_pending_mutation_mutex);
            pending_add_count = static_cast<u64>(_pending_adds.size());
        }

        // Logical inventory cannot discover all native versions/counters. Managed bytes come from the complete ledger once.
        if (g_pGfxContext)
        {
            const auto ledger = g_pGfxContext->QueryGpuMemorySnapshot(false);
            for (const auto &c : ledger._classes)
            {
                out_summary._unique_native_backing_bytes += c._reserved_bytes + c._dedicated_bytes;
                out_summary._placed_allocation_bytes += c._live_bytes + c._retiring_bytes;
            }
        }
        std::unordered_set<u64> seen_backing_ids;
        seen_backing_ids.reserve(_slots.size() + _retired_resources.size());

        u64 total_matching = 0u;
        const u64 cap = max_entries == 0u ? std::numeric_limits<u64>::max() : static_cast<u64>(max_entries);

        auto visit_resource = [&](const GpuResource *res, u32 handle_idx, u32 handle_gen,
                                  EGpuResourceLifecycleState state, u64 retire_fence)
        {
            GpuResourceInventoryEntry entry;
            PopulateInventoryEntry(res, handle_idx, handle_gen, state, retire_fence, entry);
            out_summary._total_logical_bytes += entry._logical_bytes;
            const u64 dedup_id = entry._shared_backing_id != 0u ? entry._shared_backing_id : entry._native_resource_id;
            if (!entry._allocation._managed && entry._native_allocation_bytes.has_value())
            {
                if (dedup_id == 0u || seen_backing_ids.insert(dedup_id).second)
                    out_summary._unique_native_backing_bytes += *entry._native_allocation_bytes;
            }
            if (total_matching >= offset && out_entries.size() < cap)
                out_entries.push_back(std::move(entry));
            else if (total_matching >= offset)
                out_summary._truncated = true;
            ++total_matching;
        };

        for (u32 i = 0u; i < static_cast<u32>(_slots.size()); ++i)
        {
            const auto &slot = _slots[i];
            if (slot._state != EGpuResourceSlotState::kAlive || slot._resource == nullptr)
                continue;
            ++alive_count;
            visit_resource(slot._resource.get(), i, slot._generation, EGpuResourceLifecycleState::kAlive, 0u);
        }
        for (const auto &retired : _retired_resources)
        {
            if (retired._resource == nullptr)
                continue;
            ++retiring_count;
            if (!include_retiring)
                continue;
            const auto h = retired._resource->Handle();
            visit_resource(retired._resource.get(), h._index, h._generation, EGpuResourceLifecycleState::kRetiring, retired._fence);
        }

        out_summary._alive_count = alive_count;
        out_summary._retiring_count = retiring_count;
        out_summary._pending_add_count = pending_add_count;
        out_summary._total_count = alive_count + retiring_count + pending_add_count;
        out_summary._returned_count = static_cast<u64>(out_entries.size());
    }

    void GpuResourceRegistry::Sync(u64 completed_fence)
    {
        PROFILE_BLOCK_CPU("GpuResourceRegistry::Sync")
#if defined(_DEBUG)
        const bool was_syncing = _is_syncing.exchange(true, std::memory_order_acq_rel);
        AL_ASSERT(!was_syncing);
#endif
        Vector<PendingGpuResourceAdd> pending_adds;
        Vector<PendingGpuResourceRetire> pending_retires;
        {
            std::lock_guard pending_lock(_pending_mutation_mutex);
            pending_adds.swap(_pending_adds);
            pending_retires.swap(_pending_retires);
        }

        Vector<GpuResourceHandle> available_handles;
        Vector<std::unique_ptr<GpuResource>> resources_to_destroy;
        {
            std::lock_guard state_lock(_slot_snapshot_mutex);
            // 先 publish，确保同一批 Add -> Retire（发布前就释放的资源）不会丢失 retire 请求。
            for (auto &pending : pending_adds)
            {
                const auto handle = pending._handle;
                if (handle._index >= _slots.size())
                    _slots.resize(static_cast<size_t>(handle._index) + 1u);
                auto &slot = _slots[handle._index];
                AL_ASSERT(slot._state == EGpuResourceSlotState::kFree && slot._generation == handle._generation);
                slot._resource = std::move(pending._resource);
                slot._state = EGpuResourceSlotState::kAlive;
            }

            for (const auto &pending : pending_retires)
            {
                const auto handle = pending._handle;
                if (handle._index >= _slots.size())
                    continue;
                auto &slot = _slots[handle._index];
                if (slot._state != EGpuResourceSlotState::kAlive || slot._generation != handle._generation)
                    continue;
                _retired_resources.emplace_back(RetiredGpuResource{pending._fence, std::move(slot._resource)});
                slot._state = EGpuResourceSlotState::kFree;
                if (++slot._generation == 0u)
                    slot._generation = 1u;
                available_handles.emplace_back(GpuResourceHandle{handle._index, slot._generation});
            }
            // 包括 fence 0 在内，收集待销毁对象并在锁外析构，不持有 pending/state mutex。
            while (!_retired_resources.empty() && _retired_resources.front()._fence <= completed_fence)
            {
                resources_to_destroy.emplace_back(std::move(_retired_resources.front()._resource));
                _retired_resources.pop_front();
#if defined(_DEBUG)
                _collected_resource_count.fetch_add(1u, std::memory_order_relaxed);
#endif
            }
            u64 alive_count = 0u;
            for (const auto &slot : _slots)
            {
                if (slot._state == EGpuResourceSlotState::kAlive && slot._resource != nullptr)
                    ++alive_count;
            }
            _alive_slot_count.store(alive_count, std::memory_order_release);
            _retiring_slot_count.store(static_cast<u64>(_retired_resources.size()), std::memory_order_release);
            _published_slots = _slots.data();
            _published_slot_count = static_cast<u32>(_slots.size());
        }
        resources_to_destroy.clear();
#if defined(_DEBUG)
        _sync_count.fetch_add(1u, std::memory_order_relaxed);
        _applied_add_count.fetch_add(pending_adds.size(), std::memory_order_relaxed);
        _applied_retire_count.fetch_add(available_handles.size(), std::memory_order_relaxed);
        if (pending_adds.size() > _max_pending_add_count.load(std::memory_order_relaxed))
            _max_pending_add_count.store(pending_adds.size(), std::memory_order_relaxed);
        if (pending_retires.size() > _max_pending_retire_count.load(std::memory_order_relaxed))
            _max_pending_retire_count.store(pending_retires.size(), std::memory_order_relaxed);
#endif
        if (!available_handles.empty())
        {
            std::lock_guard pending_lock(_pending_mutation_mutex);
            for (const auto handle : available_handles)
                _available_handles.emplace_back(handle);
        }
#if defined(_DEBUG)
        _is_syncing.store(false, std::memory_order_release);
#endif
    }

    void GpuResourceRegistry::Clear()
    {
        // 仅用于 worker 停止后的 shutdown；pending 资源析构不能持有 pending/state mutex。
#if defined(_DEBUG)
        const bool was_syncing = _is_syncing.exchange(true, std::memory_order_acq_rel);
        AL_ASSERT(!was_syncing);
#endif
        Vector<PendingGpuResourceAdd> pending_adds;
        {
            std::lock_guard lock(_pending_mutation_mutex);
            pending_adds.swap(_pending_adds);
            _pending_retires.clear();
            _available_handles.clear();
            _next_slot_index = 0u;
        }
        pending_adds.clear();
        {
            std::lock_guard lock(_pending_release_mutex);
            _pending_releases.clear();
        }

        Vector<GpuResourceSlot> slots_to_destroy;
        std::deque<RetiredGpuResource> retired_to_destroy;
        {
            std::lock_guard state_lock(_slot_snapshot_mutex);
            slots_to_destroy.swap(_slots);
            retired_to_destroy.swap(_retired_resources);
            _published_slots = nullptr;
            _published_slot_count = 0u;
            _alive_slot_count.store(0u, std::memory_order_release);
            _retiring_slot_count.store(0u, std::memory_order_release);
        }
        // Resource destructors may release nested Ref objects, which re-enter Release().
        // Do not hold _pending_release_mutex or _slot_snapshot_mutex while destructors are running.
        retired_to_destroy.clear();
        slots_to_destroy.clear();

        {
            std::lock_guard lock(_pending_release_mutex);
            _pending_releases.clear();
        }
#if defined(_DEBUG)
        _is_syncing.store(false, std::memory_order_release);
#endif
    }

    #pragma region GpuResource
    GpuResource::GpuResource()
    {
        _create_frame = g_pGfxContext != nullptr ? g_pGfxContext->GetFrameCount() : 0u;
        _last_used_frame.store(_create_frame, std::memory_order_relaxed);
    }

    ObjectId GpuResource::AllocationOwnerId() const noexcept
    {
        std::lock_guard lock(_allocation_owner_mutex);
        return _allocation_owner_override != kInvalidObjectId ? _allocation_owner_override : ID();
    }

    bool GpuResource::SetAllocationOwnerId(ObjectId owner_id) noexcept
    {
        if (owner_id == kInvalidObjectId)
            return false;
        std::lock_guard lock(_allocation_owner_mutex);
        if (_allocation_owner_frozen)
            return false;
        _allocation_owner_override = owner_id;
        return true;
    }

    void GpuResource::FreezeAllocationOwner() const noexcept
    {
        std::lock_guard lock(_allocation_owner_mutex);
        _allocation_owner_frozen = true;
    }

    GpuResource::~GpuResource()
    {
        s_total_mem_size -= _mem_size;
        //LOG_INFO("GpuResource::~GpuResource: {} released,mem size {}", _name, _mem_size);
    }
    void GpuResource::Apply()
    {
        // Async resource creation may be checked by UI/render code before the upload command runs.
        // Keep readiness independent from the per-queue resource state tracker.
        SetCreatedFence(0xFFFFFFFFFFFFFFFFu);
        GraphicsContext::Get().CreateResource(this);
    }
    void GpuResource::ApplySync()
    {
        GraphicsContext::Get().CreateResourceSync(this);
    }
    void GpuResource::UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params)
    {
        s_total_mem_size += _mem_size;
    }
    void GpuResource::Bind(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        if (IsReady())
        {
            if (g_pGfxContext != nullptr)
                TouchUsageFrame(g_pGfxContext->GetFrameCount());
            BindImpl(rhi_cmd, params);
        }
        else
        {
            LOG_WARNING("GpuResource::Bind: {} not ready yet,forget call `GraphicsContext::CreateResource`?", _name);
        }
    }
    void GpuResource::Upload(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params)
    {
        FreezeAllocationOwner();
        UploadImpl(ctx,rhi_cmd,params);
        _upload_revision.fetch_add(1u, std::memory_order_release);
    }

    bool GpuResource::IsReady()
    {
        if (!_is_ready_for_rendering)
        {
            const u64 gpu_fence_value = GraphicsContext::Get().GetFenceValueGPU();
            _is_ready_for_rendering = gpu_fence_value >= _created_fence;
        }
        return _is_ready_for_rendering;
    }
}// namespace Ailu
