#include <thread>
#include "pch.h"
#include "Render/GpuResource.h"
#include "Render/GpuResourceRegistry.h"
#include "Render/GraphicsContext.h"
#include "Render/Texture.h"
#include "Render/Buffer.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include <unordered_set>
#include <utility>
#include <stdexcept>
#include <limits>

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
        std::mutex s_resolve_snapshot_mutex;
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
        std::lock_guard snapshot_lock(s_resolve_snapshot_mutex);
        s_resolve_snapshot = stats;
        return stats;
    }

    GpuResourceResolveStats GpuResourceRegistry::GetResolveStats()
    {
        std::lock_guard snapshot_lock(s_resolve_snapshot_mutex);
        return s_resolve_snapshot;
    }

    void GpuResourceRegistry::ResetResolveStats()
    {
#if defined(_DEBUG)
        s_gpu_resolve_count.store(0u, std::memory_order_relaxed);
        s_gpu_resolve_invalid_handle_count.store(0u, std::memory_order_relaxed);
#endif
    }

    GpuResourceRegistry::GpuResourceRegistry(u32 capacity) : _capacity(capacity)
    {
        if (capacity == 0u || capacity > kMaxSlots)
            throw std::invalid_argument("GpuResourceRegistry capacity exceeds its fixed page directory");
    }

    GpuResourceRegistry::~GpuResourceRegistry()
    {
        Clear();
    }

    GpuResourceRegistry::ReadScope::ReadScope(const GpuResourceRegistry &registry) : _registry(&registry)
    {
        u32 observed = registry._reader_state.load(std::memory_order_acquire);
        for (;;)
        {
            if ((observed & kQuiescentBit) != 0u || observed == kReaderCountMask)
                throw std::logic_error("GPU resource borrow entered a strict mutation or exhausted reader admission");
            if ((observed & kNormalCollectionBit) != 0u)
            {
                registry._reader_wait_count.fetch_add(1u, std::memory_order_relaxed);
                registry._reader_state.wait(observed, std::memory_order_acquire);
                observed = registry._reader_state.load(std::memory_order_acquire);
                continue;
            }
            if (registry._reader_state.compare_exchange_weak(observed, observed + 1u, std::memory_order_acq_rel, std::memory_order_acquire))
                break;
        }
    }

    GpuResourceRegistry::ReadScope::~ReadScope()
    {
        _registry->_reader_state.fetch_sub(1u, std::memory_order_release);
    }

    GpuResourceRegistry::QuiescentMutation::QuiescentMutation(GpuResourceRegistry &registry, bool try_normal_collection) : _registry(registry)
    {
        u32 expected = 0u;
        const u32 gate = try_normal_collection ? kNormalCollectionBit : kQuiescentBit;
        _acquired = registry._reader_state.compare_exchange_strong(expected, gate, std::memory_order_acq_rel, std::memory_order_acquire);
        if (!_acquired && !try_normal_collection)
            throw std::logic_error("GPU resource retirement/Clear requires CPU reader quiescence");
    }

    GpuResourceRegistry::QuiescentMutation::~QuiescentMutation()
    {
        if (_acquired)
        {
            _registry._reader_state.store(0u, std::memory_order_release);
            _registry._reader_state.notify_all();
        }
    }

    GpuResourceSlot *GpuResourceRegistry::FindSlot(u32 index) const
    {
        if (index >= _capacity)
            return nullptr;
        auto *page = _published_pages[index / kSlotsPerPage].load(std::memory_order_acquire);
        return page != nullptr ? &page->_slots[index % kSlotsPerPage] : nullptr;
    }

    GpuResourceHandle GpuResourceRegistry::Add(std::unique_ptr<GpuResource> resource)
    {
        if (resource == nullptr)
            return {};

        std::lock_guard lock(_pending_mutation_mutex);
        GpuResourceHandle handle;
        const bool is_reused = !_available_handles.empty();
        if (is_reused)
        {
            handle = _available_handles.back();
        }
        else
        {
            if (_next_slot_index >= _capacity)
                throw std::length_error("GpuResourceRegistry fixed slot capacity exhausted");
            handle = {_next_slot_index, 1u};
            const u32 page_index = handle._index / kSlotsPerPage;
            if (_pages[page_index] == nullptr)
            {
                auto page = std::make_unique<SlotPage>();
                auto *published_page = page.get();
                _pages[page_index] = std::move(page);
                _published_pages[page_index].store(published_page, std::memory_order_release);
            }
        }
        auto &slot = *FindSlot(handle._index);
        AL_ASSERT(slot._state.load(std::memory_order_relaxed) == EGpuResourceSlotState::kFree && slot._resource == nullptr);
        AL_ASSERT(slot._generation == handle._generation);
        const u32 pending_index = static_cast<u32>(_pending_adds.size());
        _pending_adds.emplace_back(handle);
        resource->SetHandle(handle);
        slot._pending_add_index = pending_index;
        slot._resource = std::move(resource);
        slot._state.store(EGpuResourceSlotState::kStaged, std::memory_order_release);
        if (is_reused)
            _available_handles.pop_back();
        else
        {
            ++_next_slot_index;
            _allocated_slot_count.store(_next_slot_index, std::memory_order_release);
        }
#if defined(_DEBUG)
        const u64 pending_count = _pending_adds.size();
        if (pending_count > _max_pending_add_count.load(std::memory_order_relaxed))
            _max_pending_add_count.store(pending_count, std::memory_order_relaxed);
#endif
        return handle;
    }

    void GpuResourceRegistry::RemovePendingAddLocked(GpuResourceSlot &slot)
    {
        const u32 pending_index = slot._pending_add_index;
        if (pending_index == kInvalidGpuHandleIndex)
            return;
        AL_ASSERT(pending_index < _pending_adds.size());
        const auto replacement = _pending_adds.back();
        _pending_adds[pending_index] = replacement;
        FindSlot(replacement._index)->_pending_add_index = pending_index;
        _pending_adds.pop_back();
        slot._pending_add_index = kInvalidGpuHandleIndex;
    }

    bool GpuResourceRegistry::PublishLocked(GpuResourceHandle handle)
    {
        auto *slot = FindSlot(handle._index);
        if (slot == nullptr || slot->_generation != handle._generation)
            return false;
        const auto state = slot->_state.load(std::memory_order_relaxed);
        if (state == EGpuResourceSlotState::kAlive)
            return true;
        if (state != EGpuResourceSlotState::kStaged || slot->_resource == nullptr)
            return false;
        RemovePendingAddLocked(*slot);
        slot->_state.store(EGpuResourceSlotState::kAlive, std::memory_order_release);
        _alive_slot_count.fetch_add(1u, std::memory_order_release);
#if defined(_DEBUG)
        _applied_add_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        return true;
    }

    bool GpuResourceRegistry::Publish(GpuResourceHandle handle)
    {
        std::lock_guard state_lock(_slot_snapshot_mutex);
        std::lock_guard pending_lock(_pending_mutation_mutex);
        return PublishLocked(handle);
    }

    GpuResource *GpuResourceRegistry::Resolve(GpuResourceHandle handle)
    {
#if defined(_DEBUG)
        AL_ASSERT((_reader_state.load(std::memory_order_acquire) & kMutationBits) == 0u);
        s_gpu_resolve_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        auto *slot = FindSlot(handle._index);
        if (slot == nullptr)
        {
#if defined(_DEBUG)
            s_gpu_resolve_invalid_handle_count.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        if (slot->_state.load(std::memory_order_acquire) != EGpuResourceSlotState::kAlive || slot->_generation != handle._generation)
            return nullptr;
        return slot->_resource.get();
    }

    const GpuResource *GpuResourceRegistry::Resolve(GpuResourceHandle handle) const
    {
#if defined(_DEBUG)
        AL_ASSERT((_reader_state.load(std::memory_order_acquire) & kMutationBits) == 0u);
        s_gpu_resolve_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        auto *slot = FindSlot(handle._index);
        if (slot == nullptr)
        {
#if defined(_DEBUG)
            s_gpu_resolve_invalid_handle_count.fetch_add(1u, std::memory_order_relaxed);
#endif
            return nullptr;
        }
        if (slot->_state.load(std::memory_order_acquire) != EGpuResourceSlotState::kAlive || slot->_generation != handle._generation)
            return nullptr;
        return slot->_resource.get();
    }

    void GpuResourceRegistry::Retire(GpuResourceHandle handle, u64 fence)
    {
        if (!handle.IsValid())
            return;
        if (fence == std::numeric_limits<u64>::max())
            throw std::invalid_argument("Device removal/unsubmitted fence is not a retirement fence");
        std::lock_guard lock(_pending_mutation_mutex);
        auto *slot = FindSlot(handle._index);
        if (slot == nullptr || slot->_generation != handle._generation || slot->_state.load(std::memory_order_relaxed) == EGpuResourceSlotState::kFree)
            return;
        if (!slot->_has_pending_retire)
        {
            const u64 logical_bytes = slot->_resource != nullptr ? slot->_resource->GetSize() : 0u;
            _pending_retires.emplace_back(PendingGpuResourceRetire{handle, fence,
                _try_collect_attempt_count.load(std::memory_order_relaxed), logical_bytes});
            _pending_retire_bytes += logical_bytes;
            slot->_has_pending_retire = true;
        }
        slot->_pending_retire_fence = std::max(slot->_pending_retire_fence, fence);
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

            auto metadata_lock = res->LockMetadata();
            entry._object_id = res->ID();
            entry._allocation_owner_id = res->AllocationOwnerId();
            entry._name = res->NameSnapshot();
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
            else if (entry._name.find("UploadBuffer") != String::npos)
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

        ReadScope borrow(*this);
        Vector<BorrowedEntry> borrowed_entries;
        u64 alive_count = 0u;
        u64 retiring_count = 0u;
        u64 pending_add_count = 0u;
        {
            std::lock_guard state_lock(_slot_snapshot_mutex);
            {
                std::lock_guard pending_lock(_pending_mutation_mutex);
                pending_add_count = static_cast<u64>(_pending_adds.size());
            }
            borrowed_entries.reserve(_alive_slot_count.load(std::memory_order_acquire) +
                                     (include_retiring ? _retired_resources.size() : 0u));
            const u32 allocated_slots = _allocated_slot_count.load(std::memory_order_acquire);
            for (u32 index = 0u; index < allocated_slots; ++index)
            {
                const auto &slot = *FindSlot(index);
                if (slot._state.load(std::memory_order_acquire) != EGpuResourceSlotState::kAlive || slot._resource == nullptr)
                    continue;
                ++alive_count;
                borrowed_entries.emplace_back(BorrowedEntry{index, slot._generation, EGpuResourceLifecycleState::kAlive, 0u, slot._resource.get()});
            }
            for (const auto &retired : _retired_resources)
            {
                if (retired._resource == nullptr)
                    continue;
                ++retiring_count;
                if (!include_retiring)
                    continue;
                const auto handle = retired._resource->Handle();
                borrowed_entries.emplace_back(BorrowedEntry{handle._index, handle._generation, EGpuResourceLifecycleState::kRetiring,
                                                            retired._fence, retired._resource.get()});
            }
        }

        // The borrow keeps owners alive while resource metadata locks are acquired without the registry lock.
        // Upload may publish another wrapper while holding its resource lock; never invert that order here.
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
        seen_backing_ids.reserve(borrowed_entries.size());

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

        for (const auto &borrowed : borrowed_entries)
        {
            visit_resource(borrowed._res, borrowed._index, borrowed._generation, borrowed._state, borrowed._retire_fence);
        }

        out_summary._alive_count = alive_count;
        out_summary._retiring_count = retiring_count;
        out_summary._pending_add_count = pending_add_count;
        out_summary._total_count = alive_count + retiring_count + pending_add_count;
        out_summary._returned_count = static_cast<u64>(out_entries.size());
    }

    void GpuResourceRegistry::PublishPendingAdds()
    {
        QuiescentMutation mutation(*this);
        std::lock_guard state_lock(_slot_snapshot_mutex);
        std::lock_guard pending_lock(_pending_mutation_mutex);
        // Compatibility only: every producer must already have finished initializing its staged wrappers.
        while (!_pending_adds.empty())
        {
            const bool published = PublishLocked(_pending_adds.back());
            AL_ASSERT(published);
            if (!published)
                throw std::logic_error("GPU registry contains an invalid staged publication");
        }
    }

    void GpuResourceRegistry::RetireAndCollectImpl(u64 completed_fence, Vector<std::unique_ptr<GpuResource>> &resources_to_destroy)
    {
        std::lock_guard state_lock(_slot_snapshot_mutex);
        std::lock_guard pending_lock(_pending_mutation_mutex);
        _available_handles.reserve(_available_handles.size() + _pending_retires.size());
#if defined(_DEBUG)
        const u64 pending_count = _pending_retires.size();
        if (pending_count > _max_pending_retire_count.load(std::memory_order_relaxed))
            _max_pending_retire_count.store(pending_count, std::memory_order_relaxed);
#endif
        for (const auto &pending : _pending_retires)
        {
            auto *slot = FindSlot(pending._handle._index);
            if (slot == nullptr || slot->_generation != pending._handle._generation)
                continue;
            const auto state = slot->_state.load(std::memory_order_relaxed);
            if (state == EGpuResourceSlotState::kFree || slot->_resource == nullptr)
                continue;
            // Allocate the retirement record before moving ownership, keeping exception destruction outside the lock.
            _retired_resources.emplace_back();
            auto &retired = _retired_resources.back();
            retired._fence = slot->_pending_retire_fence;
            retired._queued_collect_attempt = pending._queued_collect_attempt;
            retired._logical_bytes = slot->_resource->GetSize();
            _retired_resource_bytes += retired._logical_bytes;
            retired._resource = std::move(slot->_resource);
            slot->_has_pending_retire = false;
            slot->_pending_retire_fence = 0u;
            _retiring_slot_count.fetch_add(1u, std::memory_order_release);
            if (state == EGpuResourceSlotState::kStaged)
                RemovePendingAddLocked(*slot);
            else
                _alive_slot_count.fetch_sub(1u, std::memory_order_release);
            if (++slot->_generation == 0u)
                slot->_generation = 1u;
            slot->_state.store(EGpuResourceSlotState::kFree, std::memory_order_release);
            _available_handles.emplace_back(GpuResourceHandle{pending._handle._index, slot->_generation});
#if defined(_DEBUG)
            _applied_retire_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        }
        _pending_retires.clear();
        _pending_retire_bytes = 0u;
        // Requests can arrive with nonmonotonic fences; an incomplete front entry must not retain completed owners behind it.
        for (auto it = _retired_resources.begin(); it != _retired_resources.end();)
        {
            if (it->_fence > completed_fence)
            {
                ++it;
                continue;
            }
            resources_to_destroy.emplace_back(std::move(it->_resource));
            _retired_resource_bytes -= it->_logical_bytes;
            it = _retired_resources.erase(it);
            _retiring_slot_count.fetch_sub(1u, std::memory_order_release);
#if defined(_DEBUG)
            _collected_resource_count.fetch_add(1u, std::memory_order_relaxed);
#endif
        }
#if defined(_DEBUG)
        _sync_count.fetch_add(1u, std::memory_order_relaxed);
#endif
    }

    void GpuResourceRegistry::RetireAndCollect(u64 completed_fence)
    {
        if (completed_fence == std::numeric_limits<u64>::max())
            throw std::invalid_argument("Device removal/unsubmitted fence is not GPU completion");
        Vector<std::unique_ptr<GpuResource>> resources_to_destroy;
        {
            QuiescentMutation mutation(*this);
            RetireAndCollectImpl(completed_fence, resources_to_destroy);
        }
        _consecutive_collect_skip_count.store(0u, std::memory_order_relaxed);
        // Gate release and notification precede nested destructors and their possible new ReadScopes.
        resources_to_destroy.clear();
    }

    bool GpuResourceRegistry::TryRetireAndCollect(u64 completed_fence)
    {
        if (completed_fence == std::numeric_limits<u64>::max())
            throw std::invalid_argument("Device removal/unsubmitted fence is not GPU completion");
        if (std::this_thread::get_id() != _collection_owner)
            throw std::logic_error("Normal GPU resource collection requires its constructing owner");
        _try_collect_attempt_count.fetch_add(1u, std::memory_order_relaxed);
        Vector<std::unique_ptr<GpuResource>> resources_to_destroy;
        {
            QuiescentMutation mutation(*this, true);
            if (!mutation.IsAcquired())
            {
                _try_collect_skip_count.fetch_add(1u, std::memory_order_relaxed);
                const u64 skipped = _consecutive_collect_skip_count.fetch_add(1u, std::memory_order_relaxed) + 1u;
                u64 maximum = _max_consecutive_collect_skip_count.load(std::memory_order_relaxed);
                while (maximum < skipped && !_max_consecutive_collect_skip_count.compare_exchange_weak(maximum, skipped, std::memory_order_relaxed))
                {
                }
                return false;
            }
            RetireAndCollectImpl(completed_fence, resources_to_destroy);
        }
        _try_collect_success_count.fetch_add(1u, std::memory_order_relaxed);
        _consecutive_collect_skip_count.store(0u, std::memory_order_relaxed);
        resources_to_destroy.clear();
        return true;
    }

    GpuResourceCollectionStats GpuResourceRegistry::GetCollectionStats() const
    {
        GpuResourceCollectionStats stats;
        stats._try_attempt_count = _try_collect_attempt_count.load(std::memory_order_relaxed);
        stats._try_success_count = _try_collect_success_count.load(std::memory_order_relaxed);
        stats._try_skip_count = _try_collect_skip_count.load(std::memory_order_relaxed);
        stats._consecutive_skip_count = _consecutive_collect_skip_count.load(std::memory_order_relaxed);
        stats._max_consecutive_skip_count = _max_consecutive_collect_skip_count.load(std::memory_order_relaxed);
        stats._reader_wait_count = _reader_wait_count.load(std::memory_order_relaxed);
        {
            std::lock_guard lock(_pending_mutation_mutex);
            stats._pending_retire_count = _pending_retires.size();
            stats._pending_retire_bytes = _pending_retire_bytes;
            stats._retired_resource_count = _retired_resources.size();
            stats._retired_resource_bytes = _retired_resource_bytes;
            stats._available_slot_count = _available_handles.size() + (_capacity - _next_slot_index);
            u64 oldest_attempt = stats._try_attempt_count;
            if (!_pending_retires.empty())
                oldest_attempt = std::min(oldest_attempt, _pending_retires.front()._queued_collect_attempt);
            if (!_retired_resources.empty())
                oldest_attempt = std::min(oldest_attempt, _retired_resources.front()._queued_collect_attempt);
            stats._oldest_pending_collect_age = stats._try_attempt_count >= oldest_attempt ? stats._try_attempt_count - oldest_attempt : 0u;
        }
        {
            std::lock_guard lock(_pending_release_mutex);
            stats._pending_release_count = _pending_releases.size();
        }
        return stats;
    }

    void GpuResourceRegistry::Sync(u64 completed_fence)
    {
        PROFILE_BLOCK_CPU("GpuResourceRegistry::Sync")
        PublishPendingAdds();
        RetireAndCollect(completed_fence);
    }

    void GpuResourceRegistry::Clear()
    {
        // Shutdown requires stopped producers, no borrowed readers and retired native/GPU users.
        std::array<std::unique_ptr<SlotPage>, kMaxPages> pages_to_destroy;
        std::deque<RetiredGpuResource> retired_to_destroy;
        {
            QuiescentMutation mutation(*this);
            std::lock_guard state_lock(_slot_snapshot_mutex);
            std::lock_guard pending_lock(_pending_mutation_mutex);
            for (u32 page_index = 0u; page_index < kMaxPages; ++page_index)
                _published_pages[page_index].store(nullptr, std::memory_order_release);
            pages_to_destroy.swap(_pages);
            retired_to_destroy.swap(_retired_resources);
            _pending_adds.clear();
            _pending_retires.clear();
            _pending_retire_bytes = 0u;
            _retired_resource_bytes = 0u;
            _available_handles.clear();
            _next_slot_index = 0u;
            _allocated_slot_count.store(0u, std::memory_order_release);
            _alive_slot_count.store(0u, std::memory_order_release);
            _retiring_slot_count.store(0u, std::memory_order_release);
        }
        _consecutive_collect_skip_count.store(0u, std::memory_order_relaxed);
        // Do not hold snapshot/pending/release locks while resource destructors release nested resources.
        retired_to_destroy.clear();
        for (auto &page : pages_to_destroy)
            page.reset();
        {
            std::lock_guard release_lock(_pending_release_mutex);
            _pending_releases.clear();
        }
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
        s_total_mem_size.fetch_sub(_accounted_mem_size.load(std::memory_order_relaxed), std::memory_order_relaxed);
        //LOG_INFO("GpuResource::~GpuResource: {} released,mem size {}", _name, _mem_size);
    }
    void GpuResource::Apply()
    {
        // Async resource creation may be checked by UI/render code before the upload command runs.
        // Keep readiness independent from the per-queue resource state tracker.
        GraphicsContext::Get().CreateResource(this);
    }
    void GpuResource::ApplySync()
    {
        GraphicsContext::Get().CreateResourceSync(this);
    }
    void GpuResource::UploadImpl(GraphicsContext* ctx,RHICommandBuffer* rhi_cmd,UploadParams* params)
    {
        // Upload() accounts the completed physical/logical size once, including subsequent recreation changes.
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
        auto metadata_lock = LockMetadata();
        FreezeAllocationOwner();
        UploadImpl(ctx,rhi_cmd,params);
        const u64 size = GetSize();
        const u64 previous = _accounted_mem_size.exchange(size, std::memory_order_relaxed);
        if (size >= previous)
            s_total_mem_size.fetch_add(size - previous, std::memory_order_relaxed);
        else
            s_total_mem_size.fetch_sub(previous - size, std::memory_order_relaxed);
        _upload_revision.fetch_add(1u, std::memory_order_release);
    }

    bool GpuResource::IsReady()
    {
        u64 fence = _created_fence.load(std::memory_order_acquire);
        if (fence == 0u)
            return true;
        if (fence == ~u64(0) || g_pGfxContext == nullptr)
            return false;
        const u64 completed = g_pGfxContext->GetFenceValueGPU();
        if (completed == ~u64(0) || completed < fence)
            return false;
        // Cache ready in the same atomic: an older check cannot overwrite a newer pending/submit state.
        if (_created_fence.compare_exchange_strong(fence, 0u, std::memory_order_acq_rel, std::memory_order_acquire))
            return true;
        return fence == 0u;
    }

    void GpuResource::SetCreatedFence(u64 fence)
    {
        std::lock_guard lock(_creation_mutex);
        ++_creation_revision;
        _created_fence.store(fence, std::memory_order_release);
    }

    u64 GpuResource::BeginCreation()
    {
        std::lock_guard lock(_creation_mutex);
        ++_creation_revision;
        _created_fence.store(~u64(0), std::memory_order_release);
        return _creation_revision;
    }

    void GpuResource::CompleteCreation(u64 revision, u64 fence)
    {
        std::lock_guard lock(_creation_mutex);
        if (revision == _creation_revision)
            _created_fence.store(fence, std::memory_order_release);
    }

    void GpuResource::Name(const String &value)
    {
        auto metadata_lock = LockMetadata();
        Object::Name(value);
    }

    String GpuResource::NameSnapshot() const
    {
        auto metadata_lock = LockMetadata();
        return _name;
    }
}// namespace Ailu

namespace Ailu::Render::Detail
{
    GpuResourceHandle AddGpuResource(std::unique_ptr<GpuResource> resource)
    {
        return GpuResourceRegistry::Get().Add(std::move(resource));
    }

    void ReleaseGpuResource(GpuResourceHandle handle)
    {
        GpuResourceRegistry::Get().Release(handle);
    }

    bool PublishGpuResourceHandle(GpuResourceHandle handle)
    {
        return GpuResourceRegistry::Get().Publish(handle);
    }
}
