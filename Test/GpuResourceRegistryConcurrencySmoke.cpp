#include "Render/GpuResourceRegistry.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsPipelineStateObject.h"

#include <atomic>
#include <barrier>
#include <chrono>
#include <functional>
#include <iostream>
#include <latch>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

#if defined(_DEBUG)
namespace Ailu::Render
{
    // Test-only deterministic admission seam. The real Try/strict mutation paths are exercised separately below.
    struct GpuResourceRegistryTestAccess
    {
        static void HoldGate(GpuResourceRegistry &registry, bool normal, const std::function<void()> &callback)
        {
            u32 expected = 0u;
            const u32 gate = normal ? GpuResourceRegistry::kNormalCollectionBit : GpuResourceRegistry::kQuiescentBit;
            if (!registry._reader_state.compare_exchange_strong(expected, gate, std::memory_order_acq_rel))
                throw std::runtime_error("Test gate requires an idle registry");
            const auto release = [&]
            {
                registry._reader_state.store(0u, std::memory_order_release);
                registry._reader_state.notify_all();
            };
            try { callback(); }
            catch (...) { release(); throw; }
            release();
        }
    };
}
#endif

namespace
{
    using namespace Ailu;
    using namespace Ailu::Render;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class SentinelResource final : public GpuResource
    {
    public:
        SentinelResource(u64 token, std::atomic<u32> &destructions) : _token(token), _destructions(destructions) {}
        ~SentinelResource() override
        {
            if (_destruction_thread != nullptr)
                *_destruction_thread = std::this_thread::get_id();
            if (_reenter_registry != nullptr)
            {
                GpuResourceInventorySummary summary;
                Vector<GpuResourceInventoryEntry> entries;
                _reenter_registry->CaptureInventory(summary, entries);
                (void) _reenter_registry->GetPendingStats();
                _reenter_registry->Release(_release_on_destroy);
                _reentered->store(true, std::memory_order_release);
            }
            _destructions.fetch_add(1u, std::memory_order_relaxed);
        }
        void InitializeToken(u64 token) { _token = token; }
        void RecordDestructionThread(std::thread::id &thread) { _destruction_thread = &thread; }
        void SetLogicalSize(u64 size) { _mem_size.store(size, std::memory_order_relaxed); }
        u64 Token() const { return _token; }
        NativeHandle NativeResource() override
        {
            if (_native_query_entered != nullptr)
            {
                _native_query_entered->count_down();
                _native_query_finish->wait();
            }
            return {};
        }
        void BlockNativeQuery(std::latch &entered, std::latch &finish)
        {
            _native_query_entered = &entered;
            _native_query_finish = &finish;
        }
        void ReenterOnDestroy(GpuResourceRegistry &registry, GpuResourceHandle release, std::atomic<bool> &reentered)
        {
            _reenter_registry = &registry;
            _release_on_destroy = release;
            _reentered = &reentered;
        }
    private:
        std::thread::id *_destruction_thread = nullptr;
        u64 _token;
        std::atomic<u32> &_destructions;
        GpuResourceRegistry *_reenter_registry = nullptr;
        GpuResourceHandle _release_on_destroy;
        std::atomic<bool> *_reentered = nullptr;
        std::latch *_native_query_entered = nullptr;
        std::latch *_native_query_finish = nullptr;
    };

    void TestConcurrentPublicationAndReaderQuiescence()
    {
        constexpr u32 kReaderCount = 4u;
        constexpr u32 kOldCount = 31u;
        constexpr u32 kGrowthCount = GpuResourceRegistry::kSlotsPerPage * 7u + 19u;
        std::atomic<u32> destructions{0u};
        GpuResourceRegistry registry;
        std::vector<GpuResourceHandle> old_handles;
        std::vector<const SentinelResource *> old_addresses;
        for (u32 index = 0u; index < kOldCount; ++index)
        {
            auto resource = std::make_unique<SentinelResource>(index + 1u, destructions);
            old_addresses.push_back(resource.get());
            const auto handle = registry.Add(std::move(resource));
            Require(registry.Resolve(handle) == nullptr, "An uninitialized staged resource became visible");
            Require(registry.Publish(handle), "Initial publication failed");
            old_handles.push_back(handle);
        }
        std::vector<GpuResourceHandle> new_handles(kGrowthCount);
        std::atomic<u32> published_count{0u};
        std::atomic<u32> failures{0u};
        std::atomic<bool> producer_done{false};
        std::barrier start_gate(kReaderCount + 1u);
        std::barrier publication_gate(kReaderCount + 1u);
        std::barrier release_gate(kReaderCount + 1u);
        std::vector<std::thread> readers;
        for (u32 reader_index = 0u; reader_index < kReaderCount; ++reader_index)
        {
            readers.emplace_back([&]
            {
                GpuResourceRegistry::ReadScope borrow(registry);
                start_gate.arrive_and_wait();
                u32 observed_new = 0u;
                do
                {
                    for (u32 index = 0u; index < kOldCount; ++index)
                    {
                        const auto *resource = static_cast<const SentinelResource *>(registry.Resolve(old_handles[index]));
                        if (resource != old_addresses[index] || resource->Token() != index + 1u)
                            failures.fetch_add(1u, std::memory_order_relaxed);
                    }
                    const u32 available = published_count.load(std::memory_order_acquire);
                    for (; observed_new < available; ++observed_new)
                    {
                        const auto *resource = static_cast<const SentinelResource *>(registry.Resolve(new_handles[observed_new]));
                        if (resource == nullptr || resource->Token() != 10000u + observed_new)
                            failures.fetch_add(1u, std::memory_order_relaxed);
                    }
                } while (!producer_done.load(std::memory_order_acquire) || observed_new != kGrowthCount);
                publication_gate.arrive_and_wait();
                release_gate.arrive_and_wait();
            });
        }
        start_gate.arrive_and_wait();
        for (u32 index = 0u; index < kGrowthCount; ++index)
        {
            auto resource = std::make_unique<SentinelResource>(0u, destructions);
            auto *initializing = resource.get();
            const auto handle = registry.Add(std::move(resource));
            if (registry.Resolve(handle) != nullptr)
                failures.fetch_add(1u, std::memory_order_relaxed);
            initializing->InitializeToken(10000u + index);
            if (!registry.Publish(handle))
                failures.fetch_add(1u, std::memory_order_relaxed);
            new_handles[index] = handle;
            published_count.store(index + 1u, std::memory_order_release);
        }
        producer_done.store(true, std::memory_order_release);
        publication_gate.arrive_and_wait();
        registry.Retire(old_handles.front(), 42u);
        bool retirement_rejected = false;
        bool clear_rejected = false;
        try { registry.RetireAndCollect(41u); }
        catch (const std::logic_error &) { retirement_rejected = true; }
        try { registry.Clear(); }
        catch (const std::logic_error &) { clear_rejected = true; }
        const bool old_still_visible = registry.Resolve(old_handles.front()) == old_addresses.front();
        release_gate.arrive_and_wait();
        for (auto &reader : readers)
            reader.join();
        Require(retirement_rejected && clear_rejected && old_still_visible, "Reader gate did not protect the full raw borrow lifetime");
        Require(failures.load() == 0u, "Cross-page publication changed an old address or exposed incomplete initialized values");
        registry.RetireAndCollect(41u);
        Require(registry.Resolve(old_handles.front()) == nullptr && destructions.load() == 0u, "CPU retirement destroyed a GPU-pending owner");
        const auto replacement = registry.Add(std::make_unique<SentinelResource>(999u, destructions));
        Require(replacement._index == old_handles.front()._index && replacement._generation == old_handles.front()._generation + 1u,
                "Slot was not reused with a new generation before the old GPU fence completed");
        Require(registry.Publish(replacement), "Reused slot publication failed");
        Require(registry.Resolve(old_handles.front()) == nullptr && registry.Resolve(replacement) != nullptr, "Generation validation failed");
        registry.RetireAndCollect(42u);
        Require(destructions.load() == 1u, "Actual fence completion did not release the detached old owner");
        registry.Clear();
        Require(destructions.load() == kOldCount + kGrowthCount + 1u, "Concurrent publication/clear lost or duplicated ownership");
    }

    void TestStagedReleaseAndNonmonotonicFences()
    {
        std::atomic<u32> staged_destructions{0u};
        std::atomic<u32> slow_destructions{0u};
        std::atomic<u32> fast_destructions{0u};
        GpuResourceRegistry registry;
        const auto staged = registry.Add(std::make_unique<SentinelResource>(1u, staged_destructions));
        registry.Release(staged);
        registry.Release(staged);
        const auto releases = registry.TakePendingReleases();
        Require(releases.size() == 2u && registry.TakePendingReleases().empty(), "Pending release transfer was not exact");
        for (const auto handle : releases)
            registry.Retire(handle, 0u);
        registry.RetireAndCollect(0u);
        Require(staged_destructions.load() == 1u && registry.Resolve(staged) == nullptr, "Unpublished add/release did not retire once");
        const auto slow = registry.Add(std::make_unique<SentinelResource>(2u, slow_destructions));
        const auto fast = registry.Add(std::make_unique<SentinelResource>(3u, fast_destructions));
        Require(slow._index == staged._index && slow._generation == staged._generation + 1u, "Duplicate retirement advanced generation twice");
        registry.Sync(0u);
        Require(registry.Resolve(slow) != nullptr && registry.Resolve(fast) != nullptr, "Quiescent legacy Sync did not publish finished producers");
        registry.Retire(slow, 100u);
        registry.Retire(slow, 200u);
        registry.Retire(fast, 2u);
        registry.RetireAndCollect(2u);
        Require(fast_destructions.load() == 1u && slow_destructions.load() == 0u, "An earlier incomplete fence blocked later completed retirement");
        registry.RetireAndCollect(100u);
        Require(slow_destructions.load() == 0u, "Duplicate retirement did not preserve the largest actual fence");
        registry.RetireAndCollect(200u);
        Require(slow_destructions.load() == 1u, "Delayed fence owner was not released after completion");
    }

    void TestCapacityAndDestructorReentry()
    {
        std::atomic<u32> destructions{0u};
        std::atomic<u32> rejected_destructions{0u};
        GpuResourceRegistry registry(3u);
        std::vector<GpuResourceHandle> handles;
        for (u32 index = 0u; index < registry.Capacity(); ++index)
            handles.push_back(registry.Add(std::make_unique<SentinelResource>(index, destructions)));
        bool exhausted = false;
        try { (void) registry.Add(std::make_unique<SentinelResource>(100u, rejected_destructions)); }
        catch (const std::length_error &) { exhausted = true; }
        Require(exhausted && rejected_destructions.load() == 1u, "Capacity exhaustion leaked or silently wrapped a handle");
        Require(!registry.Publish({3u, 1u}) && registry.Resolve({GpuResourceRegistry::kMaxSlots, 1u}) == nullptr,
                "Capacity boundary accepted an invalid slot");
        registry.PublishPendingAdds();
        std::atomic<bool> reentered{false};
        auto *resource = static_cast<SentinelResource *>(registry.Resolve(handles[0]));
        resource->ReenterOnDestroy(registry, handles[1], reentered);
        registry.Retire(handles[0], 7u);
        registry.RetireAndCollect(7u);
        Require(reentered.load() && destructions.load() == 1u, "Resource destructor could not re-enter registry inventory/release");
        const auto nested_releases = registry.TakePendingReleases();
        Require(nested_releases.size() == 1u && nested_releases.front() == handles[1], "Destructor nested release was lost");
        const auto reused = registry.Add(std::make_unique<SentinelResource>(999u, destructions));
        Require(reused._index == handles[0]._index && reused._generation != handles[0]._generation, "Capacity did not recover through generation reuse");
        Require(registry.Publish(reused), "Publication after capacity reuse failed");
        bool invalid_capacity = false;
        try { GpuResourceRegistry invalid(GpuResourceRegistry::kMaxSlots + 1u); }
        catch (const std::invalid_argument &) { invalid_capacity = true; }
        Require(invalid_capacity, "Fixed page directory capacity was not enforced");
        registry.Clear();
        Require(destructions.load() == 4u, "Clear lost a staged/alive owner after capacity reuse");
    }

    void TestInventoryBorrowAndLockOrder()
    {
        std::atomic<u32> destructions{0u};
        GpuResourceRegistry registry;
        std::latch query_entered(1u);
        std::latch query_finish(1u);
        auto resource = std::make_unique<SentinelResource>(1u, destructions);
        resource->Name("Inventory snapshot target");
        resource->BlockNativeQuery(query_entered, query_finish);
        const auto target = registry.Add(std::move(resource));
        Require(registry.Publish(target), "Inventory fixture publication failed");
        GpuResourceInventorySummary summary;
        Vector<GpuResourceInventoryEntry> entries;
        std::exception_ptr inventory_failure;
        std::thread inventory([&]
        {
            try { registry.CaptureInventory(summary, entries); }
            catch (...) { inventory_failure = std::current_exception(); }
        });
        query_entered.wait();
        // Native metadata is blocked with its resource mutex held. Publication must not wait for that slow query.
        const auto concurrent = registry.Add(std::make_unique<SentinelResource>(2u, destructions));
        const bool published = registry.Publish(concurrent);
        registry.Retire(target, 1u);
        bool retirement_rejected = false;
        try { registry.RetireAndCollect(1u); }
        catch (const std::logic_error &) { retirement_rejected = true; }
        query_finish.count_down();
        inventory.join();
        if (inventory_failure)
            std::rethrow_exception(inventory_failure);
        Require(published && retirement_rejected && destructions.load() == 0u, "Inventory did not release the registry lock or pin its owner snapshot");
        Require(summary._alive_count == 1u && entries.size() == 1u && entries.front()._name == "Inventory snapshot target",
                "Inventory values did not correspond to its borrowed owner snapshot");
        registry.RetireAndCollect(1u);
        Require(destructions.load() == 1u, "Inventory borrow did not release after its native query finished");
        registry.Clear();
        Require(destructions.load() == 2u, "Inventory/publication fixture leaked owners");
    }

    void TestCreationRevisionAndAccounting()
    {
        std::atomic<u32> destructions{0u};
        const u64 initial_bytes = GpuResource::TotalMemSize();
        {
            SentinelResource staged(1u, destructions);
            staged.SetLogicalSize(256u);
        }
        Require(GpuResource::TotalMemSize() == initial_bytes, "Destroying an unuploaded wrapper subtracted unaccounted bytes");
        {
            SentinelResource resource(2u, destructions);
            const u64 old_revision = resource.BeginCreation();
            const u64 new_revision = resource.BeginCreation();
            resource.CompleteCreation(old_revision, 0u);
            Require(!resource.IsReady(), "An old successful submission made a newer pending creation ready");
            resource.CompleteCreation(new_revision, 0u);
            Require(resource.IsReady() && resource.IsReady(), "Current immediate creation was not ready without a GPU context");
            const u64 latest_revision = resource.BeginCreation();
            resource.CompleteCreation(new_revision, 0u);
            Require(!resource.IsReady(), "A cached ready state or repeated old completion overwrote new pending creation");
            resource.CompleteCreation(latest_revision, 0u);
            Require(resource.IsReady(), "Current creation completion was lost");
            resource.SetLogicalSize(64u);
            resource.Upload(nullptr, nullptr, nullptr);
            Require(GpuResource::TotalMemSize() == initial_bytes + 64u, "Initial upload accounting failed");
            resource.SetLogicalSize(128u);
            resource.Upload(nullptr, nullptr, nullptr);
            Require(GpuResource::TotalMemSize() == initial_bytes + 128u, "Repeated upload counted the whole resource twice");
            resource.SetLogicalSize(32u);
            resource.Upload(nullptr, nullptr, nullptr);
            Require(GpuResource::TotalMemSize() == initial_bytes + 32u, "Shrinking upload accounting did not subtract its delta");
        }
        Require(GpuResource::TotalMemSize() == initial_bytes && destructions.load() == 2u, "Final upload owner accounting did not balance");
    }

    void TestNonblockingCollectionAndDiagnostics()
    {
        std::atomic<u32> destructions{0u};
        GpuResourceRegistry registry(4u);
        auto resource = std::make_unique<SentinelResource>(1u, destructions);
        resource->SetLogicalSize(128u);
        const auto target = registry.Add(std::move(resource));
        Require(registry.Publish(target), "Normal collection fixture publication failed");
        registry.Retire(target, 9u);
        {
            GpuResourceRegistry::ReadScope borrow(registry);
            Require(!registry.TryRetireAndCollect(8u), "Try collection blocked or mutated a live reader generation");
            Require(registry.Resolve(target) != nullptr, "Skipped collection invalidated a borrowed handle");
            const auto stats = registry.GetCollectionStats();
            Require(stats._try_attempt_count == 1u && stats._try_skip_count == 1u && stats._consecutive_skip_count == 1u &&
                        stats._pending_retire_count == 1u && stats._pending_retire_bytes == 128u && stats._retired_resource_count == 0u,
                    "Skipped collection changed pending ownership or failed to report its backlog");
            bool invalid_fence_rejected = false;
            try { (void) registry.TryRetireAndCollect(~u64(0)); }
            catch (const std::invalid_argument &) { invalid_fence_rejected = true; }
            Require(invalid_fence_rejected, "Try collection swallowed an invalid GPU completion sentinel as a busy result");
        }
        Require(registry.TryRetireAndCollect(8u), "Try collection failed at a genuinely quiescent boundary");
        const auto pending_gpu = registry.GetCollectionStats();
        Require(registry.Resolve(target) == nullptr && destructions.load() == 0u && pending_gpu._try_success_count == 1u &&
                    pending_gpu._consecutive_skip_count == 0u && pending_gpu._max_consecutive_skip_count == 1u &&
                    pending_gpu._pending_retire_count == 0u && pending_gpu._pending_retire_bytes == 0u &&
                    pending_gpu._retired_resource_count == 1u && pending_gpu._retired_resource_bytes == 128u &&
                    pending_gpu._oldest_pending_collect_age >= 2u,
                "Normal retirement confused CPU invalidation with actual GPU destruction or lost logical backlog bytes");
        Require(registry.TryRetireAndCollect(9u) && destructions.load() == 1u, "Normal collection ignored the exact completed fence");
        const auto empty = registry.GetCollectionStats();
        Require(empty._retired_resource_count == 0u && empty._retired_resource_bytes == 0u && empty._oldest_pending_collect_age == 0u &&
                    empty._available_slot_count == registry.Capacity(), "Completed normal collection retained backlog diagnostics or capacity");
        std::atomic<bool> foreign_rejected{false};
        std::thread foreign([&]
        {
            try { (void) registry.TryRetireAndCollect(9u); }
            catch (const std::logic_error &) { foreign_rejected.store(true, std::memory_order_release); }
        });
        foreign.join();
        Require(foreign_rejected.load(std::memory_order_acquire), "Normal collection migrated destructors to a foreign owner");
    }

#if defined(_DEBUG)
    void TestNormalReadAdmissionAndStrictRejection()
    {
        std::atomic<u32> destructions{0u};
        GpuResourceRegistry registry;
        const auto original = registry.Add(std::make_unique<SentinelResource>(1u, destructions));
        Require(registry.Publish(original), "Reader admission fixture publication failed");
        GpuResourceHandle concurrent;
        std::atomic<bool> reader_done{false};
        std::atomic<bool> reader_entered{false};
        std::atomic<bool> resolved_both{false};
        std::atomic<bool> publication_done{false};
        std::exception_ptr failure;
        std::thread reader;
        bool waited = false;
        bool entered_while_held = false;
        bool published = false;
        try
        {
            GpuResourceRegistryTestAccess::HoldGate(registry, true, [&]
            {
                reader = std::thread([&]
                {
                    try
                    {
                        GpuResourceRegistry::ReadScope borrow(registry);
                        reader_entered.store(true, std::memory_order_release);
                        const bool ready = publication_done.load(std::memory_order_acquire);
                        resolved_both.store(ready && registry.Resolve(original) != nullptr && registry.Resolve(concurrent) != nullptr,
                                            std::memory_order_release);
                    }
                    catch (...) { failure = std::current_exception(); }
                    reader_done.store(true, std::memory_order_release);
                });
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!reader_done.load(std::memory_order_acquire) && registry.GetCollectionStats()._reader_wait_count == 0u &&
                       std::chrono::steady_clock::now() < deadline)
                    std::this_thread::yield();
                waited = registry.GetCollectionStats()._reader_wait_count != 0u;
                entered_while_held = reader_entered.load(std::memory_order_acquire);
                concurrent = registry.Add(std::make_unique<SentinelResource>(2u, destructions));
                published = registry.Publish(concurrent);
                publication_done.store(true, std::memory_order_release);
            });
        }
        catch (...)
        {
            if (reader.joinable())
                reader.join();
            throw;
        }
        reader.join();
        if (failure)
            std::rethrow_exception(failure);
        Require(waited && !entered_while_held && published && resolved_both.load(std::memory_order_acquire),
                "A reader threw/entered during normal collection, lost wakeup, or missed synchronized publication");

        std::atomic<bool> strict_done{false};
        std::atomic<bool> strict_rejected{false};
        bool finished_while_strict = false;
        GpuResourceRegistryTestAccess::HoldGate(registry, false, [&]
        {
            reader = std::thread([&]
            {
                try { GpuResourceRegistry::ReadScope borrow(registry); }
                catch (const std::logic_error &) { strict_rejected.store(true, std::memory_order_release); }
                strict_done.store(true, std::memory_order_release);
            });
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!strict_done.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                std::this_thread::yield();
            finished_while_strict = strict_done.load(std::memory_order_acquire);
        });
        reader.join();
        Require(finished_while_strict && strict_rejected.load(std::memory_order_acquire),
                "Strict teardown admission was silently converted to normal wait/retry");
    }
#endif

    void TestNormalDestructorOwnerAndQueuedStrongReferences()
    {
        std::atomic<u32> destructions{0u};
        GpuResourceRegistry registry;
        const auto nested = registry.Add(std::make_unique<SentinelResource>(2u, destructions));
        auto victim = std::make_unique<SentinelResource>(1u, destructions);
        std::thread::id destroyed_on;
        std::atomic<bool> reentered{false};
        victim->RecordDestructionThread(destroyed_on);
        victim->ReenterOnDestroy(registry, nested, reentered);
        const auto target = registry.Add(std::move(victim));
        Require(registry.Publish(nested) && registry.Publish(target), "Destructor reentry fixture publication failed");
        registry.Retire(target, 4u);
        Require(registry.TryRetireAndCollect(4u) && reentered.load(std::memory_order_acquire) &&
                    destroyed_on == std::this_thread::get_id(), "Normal collection held its gate/locks across a nested destructor or changed its owner");
        const auto pending_nested = registry.TakePendingReleases();
        Require(pending_nested.size() == 1u && pending_nested.front() == nested, "Normal destructor reentry lost its nested release");
        registry.Retire(nested, 4u);
        Require(registry.TryRetireAndCollect(4u), "Nested release could not be retired after normal destructor reentry");

        auto &global = GpuResourceRegistry::Get();
        std::atomic<u32> queued_destructions{0u};
        auto main_owner = PublishGpuResource(AdoptGpuResource(new SentinelResource(77u, queued_destructions)));
        const auto queued_handle = main_owner->Handle();
        Ref<GpuResource> queued_owner = main_owner;
        main_owner.reset();
        auto releases = global.TakePendingReleases();
        bool released_while_queued = false;
        for (const auto handle : releases)
        {
            released_while_queued |= handle == queued_handle;
            global.Release(handle);
        }
        Require(!released_while_queued && queued_destructions.load() == 0u,
                "A queued strong owner allowed last-ref release/generation invalidation before its CPU consumer");
        queued_owner.reset();
        releases = global.TakePendingReleases();
        u32 matching_releases = 0u;
        for (const auto handle : releases)
        {
            if (handle == queued_handle)
            {
                ++matching_releases;
                global.Retire(handle, 11u);
            }
            else
                global.Release(handle);
        }
        Require(matching_releases == 1u && global.TryRetireAndCollect(10u) && queued_destructions.load() == 0u,
                "Queued owner drop did not release exactly once or native lifetime ignored its real fence");
        Require(global.TryRetireAndCollect(11u) && queued_destructions.load() == 1u,
                "Dropped queued owner was not destroyed after the completed submission fence");
    }

    void TestShaderNotificationOwnershipAndCapacity()
    {
        GraphicsPipelineStateMgr::Init({}, false);
        struct NotificationCleanup
        {
            ~NotificationCleanup()
            {
                GraphicsPipelineStateMgr::Shutdown();
                GpuResourceRegistry::Get().Clear();
            }
        } cleanup;
        auto &manager = GraphicsPipelineStateMgr::Get();
        {
            Shader not_adopted;
            manager.OnShaderCompiled(&not_adopted, 0u, 0u);
            Require(!manager.HasPendingShaderCompiles(), "Constructor/unowned shader queued a raw-pointer notification");
        }
        auto shader = PublishGpuResource(AdoptGpuResource(new Shader()));
        std::atomic<u32> producer_failures{0u};
        std::vector<std::thread> producers;
        constexpr u32 kProducerCount = 4u;
        for (u32 producer = 0u; producer < kProducerCount; ++producer)
        {
            producers.emplace_back([&, producer]
            {
                try
                {
                    for (u32 index = producer; index < GraphicsPipelineStateMgr::kMaxPendingShaderCompiles; index += kProducerCount)
                    {
                        manager.OnShaderCompiled(shader.get(), 0u, static_cast<ShaderVariantHash>(index));
                        manager.OnShaderCompiled(shader.get(), 0u, static_cast<ShaderVariantHash>(index));
                    }
                }
                catch (...)
                {
                    producer_failures.fetch_add(1u, std::memory_order_relaxed);
                }
            });
        }
        for (auto &producer : producers)
            producer.join();
        Require(producer_failures.load() == 0u && manager.HasPendingShaderCompiles(), "MPSC notifications were lost or duplicates used extra capacity");
        bool overflow_rejected = false;
        try { manager.OnShaderCompiled(shader.get(), 0u, static_cast<ShaderVariantHash>(GraphicsPipelineStateMgr::kMaxPendingShaderCompiles)); }
        catch (const std::overflow_error &) { overflow_rejected = true; }
        Require(overflow_rejected, "Full Main-consumer notification queue did not fail explicitly instead of spinning");
        manager.ProcessPendingShaderCompiles();
        Require(!manager.HasPendingShaderCompiles(), "Bounded notification batch failed to consume its complete initial queue");
        manager.OnShaderCompiled(shader.get(), 0u, 0u);
        shader.reset();
        auto &registry = GpuResourceRegistry::Get();
        for (const auto handle : registry.TakePendingReleases())
            registry.Retire(handle, 0u);
        registry.RetireAndCollect(0u);
        manager.ProcessPendingShaderCompiles();
        Require(!manager.HasPendingShaderCompiles(), "Retired shader notification was not consumed safely by generation handle");
    }
}

int main()
{
    Ailu::Allocator::Init();
    Ailu::LogMgr::Init();
    int result = 0;
    try
    {
        TestConcurrentPublicationAndReaderQuiescence();
        TestStagedReleaseAndNonmonotonicFences();
        TestCapacityAndDestructorReentry();
        TestInventoryBorrowAndLockOrder();
        TestCreationRevisionAndAccounting();
        TestNonblockingCollectionAndDiagnostics();
#if defined(_DEBUG)
        TestNormalReadAdmissionAndStrictRejection();
#endif
        TestNormalDestructorOwnerAndQueuedStrongReferences();
        TestShaderNotificationOwnershipAndCapacity();
        std::cout << "PASS GpuResourceRegistryConcurrencySmoke: pages, publication, normal reader wait, strict gate, retirement backlog, "
                     "queued owners, inventory, creation epochs, shader queue\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL GpuResourceRegistryConcurrencySmoke: " << error.what() << '\n';
        result = 1;
    }
    Ailu::Allocator::Shutdown();
    Ailu::LogMgr::Shutdown();
    return result;
}
