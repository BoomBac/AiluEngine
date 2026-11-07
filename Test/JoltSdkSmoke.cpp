#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/JobSystemThreadPool.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>

namespace
{
    constexpr JPH::ObjectLayer kStaticLayer = 0;
    constexpr JPH::ObjectLayer kDynamicLayer = 1;
    constexpr int kStepCount = 600;
    constexpr int kTailCount = 120;
    std::atomic<int> sLiveAllocations = 0;
    std::atomic<int> sSdkErrors = 0;
    JPH::AllocateFunction sAllocate = nullptr;
    JPH::ReallocateFunction sReallocate = nullptr;
    JPH::FreeFunction sFree = nullptr;
    JPH::AlignedAllocateFunction sAlignedAllocate = nullptr;
    JPH::AlignedFreeFunction sAlignedFree = nullptr;

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void *Allocate(size_t size)
    {
        void *block = sAllocate(size);
        if (block) ++sLiveAllocations;
        return block;
    }

    void *Reallocate(void *block, size_t old_size, size_t new_size)
    {
        void *result = sReallocate(block, old_size, new_size);
        if (!block && result) ++sLiveAllocations;
        if (block && !result && new_size == 0) --sLiveAllocations;
        return result;
    }

    void Free(void *block)
    {
        if (block) --sLiveAllocations;
        sFree(block);
    }

    void *AlignedAllocate(size_t size, size_t alignment)
    {
        void *block = sAlignedAllocate(size, alignment);
        if (block) ++sLiveAllocations;
        return block;
    }

    void AlignedFree(void *block)
    {
        if (block) --sLiveAllocations;
        sAlignedFree(block);
    }

    void Trace(const char *format, ...)
    {
        ++sSdkErrors;
        va_list args;
        va_start(args, format);
        std::vfprintf(stderr, format, args);
        va_end(args);
        std::fputc('\n', stderr);
    }

    bool AssertFailed(const char *expression, const char *message, const char *file, JPH::uint line)
    {
        ++sSdkErrors;
        std::fprintf(stderr, "SDK assertion %s:%u: %s (%s)\n", file, line, expression, message ? message : "");
        return false; // Record failure without a debugger dialog on a worker thread.
    }

    class SdkSession
    {
    public:
        SdkSession()
        {
            Require(JPH::Factory::sInstance == nullptr, "SDK factory already owned");
            Require(sLiveAllocations == 0, "SDK allocations survived previous session");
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
            _previous_trace = JPH::Trace;
            _previous_assert = JPH::AssertFailed;
            JPH::Trace = Trace;
            JPH::AssertFailed = AssertFailed;
            try
            {
                _factory = std::make_unique<JPH::Factory>();
                JPH::Factory::sInstance = _factory.get();
                _registered = true;
                JPH::RegisterTypes();
            }
            catch (...)
            {
                Shutdown();
                throw;
            }
        }

        ~SdkSession() { Shutdown(); }
        SdkSession(const SdkSession &) = delete;
        SdkSession &operator=(const SdkSession &) = delete;

    private:
        void Shutdown()
        {
            if (_registered) JPH::UnregisterTypes();
            _registered = false;
            _factory.reset();
            JPH::Factory::sInstance = nullptr;
            JPH::Trace = _previous_trace;
            JPH::AssertFailed = _previous_assert;
            JPH::Allocate = sAllocate;
            JPH::Reallocate = sReallocate;
            JPH::Free = sFree;
            JPH::AlignedAllocate = sAlignedAllocate;
            JPH::AlignedFree = sAlignedFree;
        }

        std::unique_ptr<JPH::Factory> _factory;
        JPH::TraceFunction _previous_trace = nullptr;
        JPH::AssertFailedFunction _previous_assert = nullptr;
        bool _registered = false;
    };

    class BroadPhaseLayers final : public JPH::BroadPhaseLayerInterface
    {
    public:
        JPH::uint GetNumBroadPhaseLayers() const override { return 2; }
        JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer layer) const override
        {
            JPH_ASSERT(layer <= kDynamicLayer);
            return JPH::BroadPhaseLayer(static_cast<JPH::BroadPhaseLayer::Type>(layer));
        }
    };

    class ObjectPairFilter final : public JPH::ObjectLayerPairFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer first, JPH::ObjectLayer second) const override
        {
            return first == kDynamicLayer || second == kDynamicLayer;
        }
    };

    class BroadPhaseFilter final : public JPH::ObjectVsBroadPhaseLayerFilter
    {
    public:
        bool ShouldCollide(JPH::ObjectLayer object, JPH::BroadPhaseLayer broad_phase) const override
        {
            return object == kDynamicLayer || broad_phase == JPH::BroadPhaseLayer(kDynamicLayer);
        }
    };

    class TestBodies
    {
    public:
        explicit TestBodies(JPH::BodyInterface &bodies) : _bodies(bodies) {}
        ~TestBodies() { Clear(); }
        TestBodies(const TestBodies &) = delete;
        TestBodies &operator=(const TestBodies &) = delete;

        JPH::BodyID Add(JPH::Vec3Arg half_extent, JPH::RVec3Arg position, JPH::EMotionType motion, JPH::ObjectLayer layer)
        {
            JPH::BodyCreationSettings settings(new JPH::BoxShape(half_extent), position, JPH::Quat::sIdentity(), motion, layer);
            settings.mRestitution = 0.0f;
            settings.mLinearVelocity = JPH::Vec3::sZero();
            JPH::BodyID id = _bodies.CreateAndAddBody(settings,
                motion == JPH::EMotionType::Dynamic ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
            Require(!id.IsInvalid(), "body creation failed");
            _ids[_count++] = id;
            return id;
        }

        void Clear()
        {
            while (_count > 0)
            {
                const JPH::BodyID id = _ids[--_count];
                _bodies.RemoveBody(id);
                _bodies.DestroyBody(id);
            }
        }

    private:
        JPH::BodyInterface &_bodies;
        std::array<JPH::BodyID, 2> _ids;
        size_t _count = 0;
    };

    struct SampleRange
    {
        std::array<float, 6> _min;
        std::array<float, 6> _max;
        std::array<float, 6> _final = {};
        float _max_speed = 0.0f;
        bool _sleeping = false;

        SampleRange()
        {
            _min.fill(std::numeric_limits<float>::infinity());
            _max.fill(-std::numeric_limits<float>::infinity());
        }
    };

    SampleRange Simulate(int workers, bool fail_after_creation = false)
    {
        JPH::TempAllocatorImpl scratch(10 * 1024 * 1024);
        JPH::JobSystemThreadPool jobs(JPH::cMaxPhysicsJobs, JPH::cMaxPhysicsBarriers, workers);
        BroadPhaseLayers layers;
        ObjectPairFilter pairs;
        BroadPhaseFilter broad_phase_filter;
        JPH::PhysicsSystem world;
        world.Init(1024, 0, 1024, 1024, layers, broad_phase_filter, pairs);
        world.SetGravity(JPH::Vec3(0.0f, -9.8f, 0.0f));
        JPH::BodyInterface &body_interface = world.GetBodyInterface();
        TestBodies bodies(body_interface);
        bodies.Add(JPH::Vec3(10.0f, 0.5f, 10.0f), JPH::RVec3(0.0f, -0.5f, 0.0f), JPH::EMotionType::Static, kStaticLayer);
        const JPH::BodyID box = bodies.Add(JPH::Vec3::sReplicate(0.5f), JPH::RVec3(0.0f, 5.0f, 0.0f),
            JPH::EMotionType::Dynamic, kDynamicLayer);
        Require(world.GetNumBodies() == 2, "expected two live bodies");
        if (fail_after_creation) throw std::runtime_error("injected after body creation");
        world.OptimizeBroadPhase();
        SampleRange result;
        for (int step = 0; step < kStepCount; ++step)
        {
            Require(world.Update(1.0f / 60.0f, 1, &scratch, &jobs) == JPH::EPhysicsUpdateError::None, "SDK update error");
            Require(sSdkErrors == 0, "SDK assertion or trace error");
            const auto position = body_interface.GetCenterOfMassPosition(box);
            const auto velocity = body_interface.GetLinearVelocity(box);
            result._final = {position.GetX(), position.GetY(), position.GetZ(), velocity.GetX(), velocity.GetY(), velocity.GetZ()};
            for (size_t component = 0; component < result._final.size(); ++component)
            {
                Require(std::isfinite(result._final[component]), "non-finite position or velocity");
                if (step >= kStepCount - kTailCount)
                {
                    result._min[component] = std::min(result._min[component], result._final[component]);
                    result._max[component] = std::max(result._max[component], result._final[component]);
                }
            }
            if (step >= kStepCount - kTailCount) result._max_speed = std::max(result._max_speed, velocity.Length());
        }
        Require(result._min[1] >= 0.47f && result._max[1] <= 0.53f, "tail height outside 0.5 +/- 0.03 m");
        const auto velocity = body_interface.GetLinearVelocity(box);
        Require(velocity.Length() < 0.05f, "final speed >= 0.05 m/s");
        result._sleeping = !body_interface.IsActive(box);
        if (result._sleeping) Require(velocity.LengthSq() == 0.0f, "sleeping body must be stationary");
        bodies.Clear();
        Require(world.GetNumBodies() == 0, "bodies survived explicit teardown");
        return result; // world, filters, jobs (join), scratch all die before SdkSession.
    }

    void CheckTeardown()
    {
        Require(JPH::Factory::sInstance == nullptr, "factory survived teardown");
        Require(sLiveAllocations == 0, "SDK allocation leak");
        Require(sSdkErrors == 0, "SDK reported an error during teardown");
    }

    void PrintResult(int cycle, int workers, const SampleRange &result)
    {
        std::printf("%d,%d", cycle, workers);
        for (float value : result._final) std::printf(",%.9g", value);
        for (size_t component = 0; component < result._min.size(); ++component)
            std::printf(",%.9g,%.9g", result._min[component], result._max[component]);
        std::printf(",%.9g,%d,%d,%d\n", result._max_speed, result._sleeping, sLiveAllocations.load(), sSdkErrors.load());
    }
}

int main()
{
    try
    {
        std::puts("cycle,workers,x,y,z,vx,vy,vz,min_x,max_x,min_y,max_y,min_z,max_z,min_vx,max_vx,min_vy,max_vy,min_vz,max_vz,tail_max_speed,sleeping,live_allocations,sdk_errors");
        for (int cycle = 0; cycle < 101; ++cycle)
        {
            const int workers = cycle == 100 ? 0 : 2;
            SampleRange result;
            {
                SdkSession session;
                result = Simulate(workers);
            }
            CheckTeardown();
            PrintResult(cycle, workers, result);
        }
        bool caught = false;
        try
        {
            SdkSession session;
            Simulate(2, true);
        }
        catch (const std::runtime_error &error)
        {
            caught = std::string_view(error.what()) == "injected after body creation";
        }
        Require(caught, "exception cleanup fixture failed");
        CheckTeardown();
        std::puts("PASS: 100 full SDK cycles, zero-worker cycle, exception teardown; no live SDK allocations or errors");
        return 0;
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "FAIL: %s; live_allocations=%d sdk_errors=%d\n", error.what(), sLiveAllocations.load(), sSdkErrors.load());
        return 1;
    }
}
