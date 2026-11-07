#include "Physics3DInternal.h"
#include <Jolt/RegisterTypes.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        std::atomic<bool> sSdkClaimed = false;
        std::atomic<uint64_t> sLiveAllocations = 0;
        std::atomic<uint64_t> sSdkErrors = 0;
        JPH::AllocateFunction sAllocate = nullptr;
        JPH::ReallocateFunction sReallocate = nullptr;
        JPH::FreeFunction sFree = nullptr;
        JPH::AlignedAllocateFunction sAlignedAllocate = nullptr;
        JPH::AlignedFreeFunction sAlignedFree = nullptr;

        void *Allocate(size_t bytes) { void *result = sAllocate(bytes); if (result) ++sLiveAllocations; return result; }
        void *Reallocate(void *address, size_t old_bytes, size_t new_bytes)
        {
            void *result = sReallocate(address, old_bytes, new_bytes);
            if (result && address == nullptr) ++sLiveAllocations;
            return result;
        }
        void Free(void *address) { if (address) --sLiveAllocations; sFree(address); }
        void *AlignedAllocate(size_t bytes, size_t alignment)
        {
            void *result = sAlignedAllocate(bytes, alignment);
            if (result) ++sLiveAllocations;
            return result;
        }
        void AlignedFree(void *address) { if (address) --sLiveAllocations; sAlignedFree(address); }
        void Trace(const char *format, ...)
        {
            ++sSdkErrors;
            va_list arguments;
            va_start(arguments, format);
            std::fputs("[Physics3D SDK] ", stderr);
            std::vfprintf(stderr, format, arguments);
            std::fputc('\n', stderr);
            va_end(arguments);
        }
        bool AssertFailed(const char *expression, const char *message, const char *file, JPH::uint line)
        {
            Trace("%s:%u: %s (%s)", file, line, expression, message ? message : "");
            return false;
        }
    }

    Physics3DResult Physics3DRuntime::Impl::Initialize(const Physics3DRuntimeDesc &desc)
    {
        bool expected = false;
        if (!sSdkClaimed.compare_exchange_strong(expected, true))
            return Physics3DInternal::Error(EPhysics3DError::kInvalidState, "Jolt already has a runtime owner");
        if (JPH::Factory::sInstance != nullptr)
        {
            sSdkClaimed = false;
            return Physics3DInternal::Error(EPhysics3DError::kInvalidState, "Jolt factory is externally owned");
        }
        _claimed = true;
        sSdkErrors = 0;
        _previous_allocate = JPH::Allocate;
        _previous_reallocate = JPH::Reallocate;
        _previous_free = JPH::Free;
        _previous_aligned_allocate = JPH::AlignedAllocate;
        _previous_aligned_free = JPH::AlignedFree;
        _previous_trace = JPH::Trace;
        _previous_assert = JPH::AssertFailed;
        JPH::RegisterDefaultAllocator();
        sAllocate = JPH::Allocate;
        sReallocate = JPH::Reallocate;
        sFree = JPH::Free;
        sAlignedAllocate = JPH::AlignedAllocate;
        sAlignedFree = JPH::AlignedFree;
        JPH::Allocate = Allocate;
        JPH::Reallocate = Reallocate;
        JPH::Free = Free;
        JPH::AlignedAllocate = AlignedAllocate;
        JPH::AlignedFree = AlignedFree;
        JPH::Trace = Trace;
        JPH::AssertFailed = AssertFailed;
        _factory = std::make_unique<JPH::Factory>();
        JPH::Factory::sInstance = _factory.get();
        _registered = true;
        JPH::RegisterTypes();
#ifdef AILU_PHYSICS3D_TEST_FAULTS
        Physics3DTestCheckpoint(1);
#endif
        _scratch = std::make_unique<Physics3DInternal::Scratch>(desc._scratch_bytes);
#ifdef AILU_PHYSICS3D_TEST_FAULTS
        Physics3DTestCheckpoint(2);
#endif
        _jobs = std::make_unique<JPH::JobSystemThreadPool>();
        _jobs->Init(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, 0);
#ifdef AILU_PHYSICS3D_TEST_FAULTS
        Physics3DTestCheckpoint(3);
#endif
        _accepting = true;
        return {};
    }

    Physics3DRuntime::Impl::~Impl()
    {
        if (!_claimed) return;
        _jobs.reset();
        _scratch.reset();
        if (_registered) JPH::UnregisterTypes();
        _factory.reset();
        JPH::Factory::sInstance = nullptr;
        JPH::Trace = _previous_trace;
        JPH::AssertFailed = _previous_assert;
        JPH::Allocate = _previous_allocate;
        JPH::Reallocate = _previous_reallocate;
        JPH::Free = _previous_free;
        JPH::AlignedAllocate = _previous_aligned_allocate;
        JPH::AlignedFree = _previous_aligned_free;
        sSdkClaimed = false;
    }

    Physics3DRuntime::Physics3DRuntime() = default;
    Physics3DRuntime::~Physics3DRuntime()
    {
        BeginShutdown();
        Drain();
        // A misordered caller cannot unregister SDK types under a surviving world.
        // Only this owner's state is retained until its last world releases it.
    }

    Physics3DResult Physics3DRuntime::Initialize(const Physics3DRuntimeDesc &desc)
    {
        using namespace Physics3DInternal;
        if (_impl) return Error(EPhysics3DError::kInvalidState, "Physics3D runtime is already initialized; shut it down before reinitializing");
        if (desc._worker_count != 0 || desc._scratch_bytes < 16 || desc._scratch_bytes > 64 * 1024 * 1024)
            return Error(EPhysics3DError::kInvalidArgument, "Physics3D requires zero workers (SDK thread-start rollback limitation) and 16 bytes..64 MiB initial scratch");
        try
        {
            auto candidate = std::make_shared<Impl>();
            auto result = candidate->Initialize(desc);
            if (!result) return result;
            _impl = std::move(candidate);
            return {};
        }
        catch (const std::exception &error) { return {EPhysics3DError::kSdk, std::string("Physics3D runtime initialization failed: ") + error.what()}; }
    }

    void Physics3DRuntime::BeginShutdown()
    {
        if (_impl) { std::lock_guard lock(_impl->_mutex); _impl->_accepting = false; }
    }
    void Physics3DRuntime::Drain() { if (_impl) { std::lock_guard lock(_impl->_mutex); } }
    Physics3DResult Physics3DRuntime::Shutdown()
    {
        if (!_impl) return {};
        BeginShutdown();
        {
            std::lock_guard lock(_impl->_mutex);
            if (_impl->_world_count != 0)
                return Physics3DInternal::Error(EPhysics3DError::kInvalidState, "Physics3D Shutdown requires all worlds to be released");
        }
        _impl.reset();
        return {};
    }
    bool Physics3DRuntime::IsInitialized() const { return _impl != nullptr; }
    uint32_t Physics3DRuntime::GetWorldCount() const
    {
        if (!_impl) return 0;
        std::lock_guard lock(_impl->_mutex);
        return _impl->_world_count;
    }
    uint64_t Physics3DRuntime::GetLiveSdkAllocationCount() { return sLiveAllocations.load(); }
    uint64_t Physics3DRuntime::GetSdkErrorCount() { return sSdkErrors.load(); }
}
