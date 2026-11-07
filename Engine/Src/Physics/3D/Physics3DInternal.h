#pragma once

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include "Physics/3D/Physics3DRuntime.h"
#include <mutex>

namespace Ailu
{
#ifdef AILU_PHYSICS3D_TEST_FAULTS
    void Physics3DTestCheckpoint(int stage);
#endif
    namespace Physics3DInternal
    {
        using Math::Vector3f;
        inline Physics3DResult Error(EPhysics3DError error, const char *message) { return {error, message}; }
        inline bool Finite(const Vector3f &value) { return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z); }
        inline JPH::Vec3 ToSdk(const Vector3f &value) { return JPH::Vec3(value.x, value.y, value.z); }
        inline Vector3f FromSdk(JPH::Vec3Arg value) { return Vector3f(value.GetX(), value.GetY(), value.GetZ()); }
        inline bool ToSdk(const Physics3DPose &pose, JPH::Quat &rotation)
        {
            const auto &value = pose._rotation;
            const double length = std::sqrt(double(value.x) * value.x + double(value.y) * value.y +
                                            double(value.z) * value.z + double(value.w) * value.w);
            if (!Finite(pose._position) || !std::isfinite(length) || length == 0.0) return false;
            rotation = JPH::Quat(float(value.x / length), float(value.y / length), float(value.z / length), float(value.w / length));
            return true;
        }

        // Jolt's fixed allocator aborts on exhaustion. Finish the synchronous update safely,
        // then report capacity overflow to the caller; never throw out of SDK worker jobs.
        class Scratch final : public JPH::TempAllocator
        {
        public:
            explicit Scratch(uint32_t bytes) : _fixed(bytes) {}
            void *Allocate(JPH::uint bytes) override
            {
                if (_fixed.CanAllocate(bytes)) return _fixed.Allocate(bytes);
                ++_fallback_count;
                return _fallback.Allocate(bytes);
            }
            void Free(void *address, JPH::uint bytes) override
            {
                if (address == nullptr || _fixed.OwnsMemory(address)) _fixed.Free(address, bytes);
                else _fallback.Free(address, bytes);
            }
            JPH::TempAllocatorImpl _fixed;
            JPH::TempAllocatorMalloc _fallback;
            uint32_t _fallback_count = 0;
        };
    }

    struct Physics3DRuntime::Impl
    {
        ~Impl();
        Physics3DResult Initialize(const Physics3DRuntimeDesc &desc);
        std::mutex _mutex;
        bool _accepting = false;
        bool _claimed = false;
        bool _registered = false;
        uint32_t _world_count = 0;
        std::unique_ptr<JPH::Factory> _factory;
        std::unique_ptr<Physics3DInternal::Scratch> _scratch;
        std::unique_ptr<JPH::JobSystemThreadPool> _jobs;
        JPH::TraceFunction _previous_trace = nullptr;
        JPH::AssertFailedFunction _previous_assert = nullptr;
        JPH::AllocateFunction _previous_allocate = nullptr;
        JPH::ReallocateFunction _previous_reallocate = nullptr;
        JPH::FreeFunction _previous_free = nullptr;
        JPH::AlignedAllocateFunction _previous_aligned_allocate = nullptr;
        JPH::AlignedFreeFunction _previous_aligned_free = nullptr;
    };
}
