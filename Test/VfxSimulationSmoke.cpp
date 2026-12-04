#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Vfx/VfxSimulator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;

    void Check(bool condition, const char *message)
    {
        if (!condition) { throw std::runtime_error(message); }
    }

    bool Near(f32 left, f32 right, f32 epsilon = 0.025f) { return std::abs(left - right) <= epsilon; }
    f32 Length(const Vector3f &value) { return std::sqrt(value.x * value.x + value.y * value.y + value.z * value.z); }

    Ref<const VfxEffectDesc> MakeEffect(VfxEmitterDesc emitter, u64 seed = 1234)
    {
        auto description = MakeRef<VfxEffectDesc>();
        description->_seed = seed;
        description->_emitters = {std::move(emitter)};
        return description;
    }

    VfxEmitterDesc MakeEmitter()
    {
        VfxEmitterDesc emitter;
        emitter._capacity = 512;
        emitter._duration = 10.0f;
        emitter._initialize._lifetime = {10.0f, 10.0f};
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._size_x = {2.0f, 2.0f};
        emitter._initialize._size_y = {2.0f, 2.0f};
        return emitter;
    }

    void TestRateAndRepeatability()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._emission._rate = 60.0f;
        VfxInstance first(MakeEffect(emitter));
        VfxInstance second(MakeEffect(emitter));
        Check(first.IsValid() && first.Play() && second.Play(), "valid rate emitter starts");
        const Matrix4x4f identity = Matrix4x4f::Identity();
        for (u32 step = 0; step < 120; ++step)
        {
            Check(first.Advance(1.0f / 60.0f, identity) && second.Advance(1.0f / 60.0f, identity), "fixed step advances");
        }
        Vector<VfxParticleSample> first_samples;
        Vector<VfxParticleSample> second_samples;
        first.CopySamples(first_samples, false);
        second.CopySamples(second_samples, false);
        Check(first.Diagnostics()._spawned == 120 && first_samples.size() == 120, "60 particles per second accumulates to 120 in two seconds");
        Check(first.Diagnostics()._allocated_bytes == 512ull * first.Diagnostics()._particle_stride && first.Diagnostics()._particle_stride > 0,
              "reserved particle capacity and storage stride are reported");
        Vector<VfxParticleSample> capped_samples;
        Vector<VfxParticleSample> repeat_samples;
        Check(first.CopySamples(capped_samples, 32u, Guid::EmptyGuid(), false) &&
                      first.CopySamples(repeat_samples, 32u, Guid::EmptyGuid(), false) && capped_samples.size() == 32u,
              "bounded particle sampling respects the caller cap");
        Check(std::equal(capped_samples.begin(), capped_samples.end(), repeat_samples.begin(), [](const VfxParticleSample &left,
                                                                                                  const VfxParticleSample &right) {
                  return left._stable_id == right._stable_id && left._emitter_id == right._emitter_id;
              }),
              "bounded particle sampling is deterministic");
        VfxParticleObservation observation;
        first.Observe(observation);
        Check(observation._available && observation._sampled == 120u && observation._nonfinite_count == 0u &&
                      observation._size_min.x == 2.0f && observation._size_max.x == 2.0f,
              "on-demand observation reports finite particle ranges");
        for (size_t index = 0; index < first_samples.size(); ++index)
        {
            Check(first_samples[index]._position.x == second_samples[index]._position.x &&
                          first_samples[index]._position.y == second_samples[index]._position.y &&
                          first_samples[index]._position.z == second_samples[index]._position.z,
                  "same seed and inputs produce same particle state");
        }
        const f64 second_time = second.SimulationTime();
        first.Advance(1.0f / 60.0f, identity);
        Check(first.Diagnostics()._alive == 121 && second.Diagnostics()._alive == 120 && second.SimulationTime() == second_time,
              "instances sharing one immutable description keep independent simulation state");
    }

    void TestBurstPauseStopAndRestart()
    {
        VfxEmitterDesc zero_emitter = MakeEmitter();
        zero_emitter._emission._bursts = {{0.0f, 2}, {0.0f, 3}};
        VfxInstance zero_instance(MakeEffect(zero_emitter));
        Check(zero_instance.Play() && zero_instance.Advance(0.0f), "zero-time burst is observable without advancing the clock");
        Vector<VfxParticleSample> zero_samples;
        zero_instance.CopySamples(zero_samples, false);
        Check(zero_samples.size() == 5u && zero_instance.Diagnostics()._tick == 0u &&
                      std::all_of(zero_samples.begin(), zero_samples.end(), [](const VfxParticleSample &sample) { return sample._age == 0.0f; }),
              "all zero-time bursts spawn at age zero without incrementing the tick");
        Check(zero_instance.Advance(0.0f) && zero_instance.Diagnostics()._spawned == 5u,
              "repeated zero-delta advance does not duplicate initial bursts");
        Check(zero_instance.Advance(1.0f / 60.0f), "zero-burst particles advance on the next simulation step");
        zero_instance.CopySamples(zero_samples, false);
        Check(zero_samples.size() == 5u && Near(zero_samples[0]._age, 1.0f / 60.0f, 1e-6f),
              "initial burst particles age exactly once on the following step");

        VfxEmitterDesc delayed_emitter = MakeEmitter();
        delayed_emitter._start_delay = 0.1f;
        delayed_emitter._emission._bursts = {{0.0f, 2u}, {0.0f, 3u}};
        VfxInstance delayed_instance(MakeEffect(delayed_emitter));
        Check(delayed_instance.Play() && delayed_instance.Advance(0.0f) && delayed_instance.Diagnostics()._spawned == 0u,
              "delayed zero-time bursts wait for the authored start delay");
        for (u32 step = 0u; step < 7u; ++step)
            Check(delayed_instance.Advance(1.0f / 60.0f), "delayed burst fixed-step simulation advances");
        Check(delayed_instance.Diagnostics()._spawned == 5u,
              "all bursts at delayed emitter time zero spawn together when start delay is crossed");
        delayed_instance.Advance(1.0f / 60.0f);
        Check(delayed_instance.Diagnostics()._spawned == 5u,
              "delayed time-zero bursts do not repeat on later simulation steps");

        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 16;
        emitter._duration = 2.0f;
        emitter._initialize._lifetime = {0.25f, 0.25f};
        emitter._emission._bursts = {{0.0f, 3}, {0.05f, 2}};
        VfxInstance instance(MakeEffect(emitter));
        Check(instance.Play(), "burst emitter starts");
        instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned == 3, "zero-time burst triggers on first simulation step");
        Vector<VfxParticleSample> birth_samples;
        instance.CopySamples(birth_samples, false);
        Check(birth_samples.size() == 3 && Near(birth_samples[0]._age, 1.0f / 60.0f, 1e-6f),
              "zero-time burst ages exactly once for its remaining birth step");
        Check(instance.Pause(), "playing instance pauses");
        const f64 paused_time = instance.SimulationTime();
        instance.Advance(0.1f);
        Check(instance.SimulationTime() == paused_time, "pause does not accumulate simulation time");
        Check(instance.Resume(), "instance resumes");
        instance.Advance(1.0f / 60.0f);
        instance.Advance(1.0f / 60.0f);
        instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned == 5, "later burst crosses step boundary exactly once");
        Check(instance.StopEmitting(), "stop-emitting enters drain");
        const u64 spawned = instance.Diagnostics()._spawned;
        instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned == spawned, "stopped emitter does not spawn again");
        Check(instance.Restart(), "restart resets and plays");
        instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned == 3, "restart resets burst cursor and seed stream");
        instance.StopAndClear();
        Check(instance.Diagnostics()._alive == 0 && instance.State() == EVfxInstanceState::kStopped, "stop-and-clear drops particles and time");

        VfxEmitterDesc offset_emitter = MakeEmitter();
        offset_emitter._emission._bursts = {{0.005f, 1}};
        VfxInstance offset_instance(MakeEffect(offset_emitter));
        Check(offset_instance.Play() && offset_instance.Advance(1.0f / 60.0f), "intra-step burst starts");
        offset_instance.CopySamples(birth_samples, false);
        Check(birth_samples.size() == 1 && Near(birth_samples[0]._age, 1.0f / 60.0f - 0.005f, 1e-6f),
              "intra-step burst ages only from exact birth time to step end");

        VfxEmitterDesc loop_emitter = MakeEmitter();
        loop_emitter._capacity = 16;
        loop_emitter._duration = 0.05f;
        loop_emitter._loop = true;
        loop_emitter._initialize._lifetime = {1.0f, 1.0f};
        loop_emitter._emission._bursts = {{0.0f, 1}};
        VfxInstance looping(MakeEffect(loop_emitter));
        Check(looping.Play(), "loop emitter starts");
        for (u32 index = 0; index < 12; ++index) looping.Advance(1.0f / 60.0f);
        Check(looping.Diagnostics()._spawned == 4, "zero-time burst fires once per crossed loop cycle");
    }

    void TestCapacityAndTimeBudget()
    {
        VfxSimulationConfig tiny_step;
        tiny_step._fixed_step = std::numeric_limits<f32>::denorm_min();
        VfxInstance invalid_step(MakeEffect(MakeEmitter()), tiny_step);
        Check(!invalid_step.IsValid(), "subnormal fixed step is rejected before integer step-count conversion");
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 4;
        emitter._emission._bursts = {{0.0f, 9}};
        VfxSimulationConfig config;
        config._max_steps_per_advance = 2;
        config._max_prewarm_steps = 2;
        VfxInstance instance(MakeEffect(emitter), config);
        Check(instance.Play(), "capacity fixture starts");
        instance.Advance(0.2f);
        Check(instance.Diagnostics()._alive == 4 && instance.Diagnostics()._dropped_spawn == 5, "capacity rejects new particles and counts drops");
        Check(instance.Diagnostics()._budget_dropped_steps > 0 && instance.Diagnostics()._dropped_time > 0.0, "step budget reports discarded time");
        Check(!instance.Advance(-1.0f) && !instance.Advance(std::numeric_limits<f32>::infinity()), "invalid delta is rejected");
        Check(instance.Diagnostics()._invalid_inputs == 2 && instance.Diagnostics()._last_error_code == "invalid_delta_time",
              "invalid time inputs expose structured diagnostics");
        instance.StopAndClear();
        Check(!instance.Prewarm(1.0f) && instance.Diagnostics()._last_error_code == "prewarm_budget_exceeded",
              "prewarm budget rejects oversized requests with a diagnostic");
        Check(instance.Prewarm(1.0f / 60.0f), "prewarm accepts bounded fixed-step durations");
    }

    void TestForcesCurvesAndSpace()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 8;
        emitter._duration = 1.0f;
        emitter._initialize._lifetime = {1.0f, 1.0f};
        emitter._initialize._speed = {1.0f, 1.0f};
        emitter._initialize._direction = Vector3f(0.0f, 1.0f, 0.0f);
        emitter._emission._bursts = {{0.0f, 1}};
        emitter._update._gravity = Vector3f(0.0f, -9.81f, 0.0f);
        emitter._update._drag = 1.0f;
        emitter._update._size_over_lifetime._keys = {{0.0f, 1.0f}, {1.0f, 0.0f}};
        emitter._update._color_over_lifetime._keys = {{0.0f, Vector4f(2.0f, 1.0f, 0.5f, 1.0f)}, {1.0f, Vector4f(0.0f, 0.0f, 0.0f, 0.0f)}};
        VfxInstance local(MakeEffect(emitter));
        Check(local.Play(), "force fixture starts");
        Matrix4x4f translated = Matrix4x4f::Identity();
        translated[0][0] = 0.0f;
        translated[0][1] = 2.0f;
        translated[1][0] = -3.0f;
        translated[1][1] = 0.0f;
        translated[2][2] = 4.0f;
        translated[3][0] = 10.0f;
        translated[3][1] = 20.0f;
        local.Advance(1.0f / 60.0f, translated);
        Vector<VfxParticleSample> local_samples;
        local.CopySamples(local_samples, false);
        Vector<VfxParticleSample> world_samples;
        local.CopySamples(world_samples, true);
        Check(local_samples.size() == 1 && world_samples.size() == 1, "zero-time burst produces one sample");
        const f32 expected_velocity = (1.0f - 9.81f / 60.0f) * std::exp(-1.0f / 60.0f);
        Check(Near(local_samples[0]._velocity.y, expected_velocity), "gravity and drag follow semi-implicit Euler step");
        Check(Near(world_samples[0]._position.x, -3.0f * local_samples[0]._position.y + 10.0f) &&
                      Near(world_samples[0]._position.y, 2.0f * local_samples[0]._position.x + 20.0f),
              "local particles follow emitter rotation and translation when sampled");
        Check(Near(world_samples[0]._size.x, 8.0f * (1.0f - local_samples[0]._age)) && Near(world_samples[0]._size.y, 6.0f * (1.0f - local_samples[0]._age)),
              "local billboard size uses nonuniform transform scale");
        Check(world_samples[0]._color.x < 2.0f, "age curves affect output without mutating base values");
        Check(local.Advance(0.0f, Matrix4x4f::Identity()), "zero-time advance updates latest emitter transform");
        local.CopySamples(world_samples, true);
        Check(Near(world_samples[0]._position.x, local_samples[0]._position.x), "current transform is observed without a simulation step");

        VfxEmitterDesc invalid = emitter;
        invalid._backend = EVfxBackend::kGpu;
        VfxInstance unsupported(MakeEffect(invalid));
        Check(!unsupported.IsValid() && !unsupported.Diagnostics()._last_error_code.empty(), "unsupported simulation backend is rejected with diagnostics");
        Matrix4x4f invalid_transform = Matrix4x4f::Identity();
        invalid_transform[1][1] = std::numeric_limits<f32>::quiet_NaN();
        Check(!local.Advance(0.0f, invalid_transform) && local.Diagnostics()._last_error_code == "invalid_transform",
              "non-finite transforms are rejected with diagnostics");
        invalid_transform = Matrix4x4f::Identity();
        invalid_transform[3][3] = 0.0f;
        Check(!local.Advance(0.0f, invalid_transform), "emitter input must be an affine transform");

        emitter._space = EVfxSimulationSpace::kWorld;
        VfxInstance world(MakeEffect(emitter));
        world.Play();
        world.Advance(1.0f / 60.0f, translated);
        Vector<VfxParticleSample> world_state;
        world.CopySamples(world_state, true);
        Check(world_state.size() == 1 && Near(world_state[0]._position.x, 10.0f) && Near(world_state[0]._position.y, 20.0f),
              "world-space particle captures emitter transform at spawn");

        emitter._initialize._direction = Vector3f(1.0f, 1.0f, 0.0f);
        emitter._update._gravity = Vector3f(0.0f, 0.0f, 0.0f);
        emitter._update._drag = 0.0f;
        VfxInstance oblique(MakeEffect(emitter));
        Check(oblique.Play() && oblique.Advance(1.0f / 60.0f, translated), "world direction fixture advances");
        oblique.CopySamples(world_state, true);
        Check(world_state.size() == 1 && Near(world_state[0]._velocity.x, -3.0f / std::sqrt(13.0f), 0.0001f) &&
                      Near(world_state[0]._velocity.y, 2.0f / std::sqrt(13.0f), 0.0001f),
              "world launch direction uses the normalized linear emitter basis, preserving speed under nonuniform scale");
    }

    void TestShapeRanges()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 512;
        emitter._duration = 1.0f;
        emitter._initialize._lifetime = {2.0f, 2.0f};
        emitter._initialize._speed = {0.0f, 0.0f};
        emitter._initialize._shape._type = EVfxShape::kSphere;
        emitter._initialize._shape._radius = 2.0f;
        emitter._emission._bursts = {{0.0f, 512}};
        VfxInstance instance(MakeEffect(emitter));
        Check(instance.Play(), "shape fixture starts");
        instance.Advance(1.0f / 60.0f);
        Vector<VfxParticleSample> samples;
        instance.CopySamples(samples, false);
        f64 radius_sum = 0.0;
        for (const VfxParticleSample &sample: samples)
        {
            const f32 radius =
                    std::sqrt(sample._position.x * sample._position.x + sample._position.y * sample._position.y + sample._position.z * sample._position.z);
            Check(radius <= 2.0001f, "sphere samples remain within radius");
            radius_sum += radius;
        }
        Check(samples.size() == 512 && radius_sum / samples.size() > 1.35 && radius_sum / samples.size() < 1.65,
              "sphere volume uses uniform-volume radial distribution");
        std::printf("VfxParticle stride=%u capacity_bytes=%llu peak_alive=%u\n", instance.Diagnostics()._particle_stride,
                    static_cast<unsigned long long>(instance.Diagnostics()._allocated_bytes), instance.Diagnostics()._peak_alive);
    }

    void TestOtherShapesAndEmitterIsolation()
    {
        VfxEmitterDesc box = MakeEmitter();
        box._capacity = 256;
        box._duration = 1.0f;
        box._initialize._lifetime = {2.0f, 2.0f};
        box._initialize._speed = {0.0f, 0.0f};
        box._initialize._shape._type = EVfxShape::kBox;
        box._initialize._shape._size = Vector3f(2.0f, 4.0f, 6.0f);
        box._emission._bursts = {{0.0f, 256}};
        VfxInstance box_instance(MakeEffect(box));
        Check(box_instance.Play(), "box emitter starts");
        box_instance.Advance(1.0f / 60.0f);
        Vector<VfxParticleSample> samples;
        box_instance.CopySamples(samples, false);
        for (const VfxParticleSample &sample: samples)
            Check(std::abs(sample._position.x) <= 1.0f && std::abs(sample._position.y) <= 2.0f && std::abs(sample._position.z) <= 3.0f,
                  "box shape samples remain inside its bounds");
        box._initialize._shape._distribution = EVfxDistribution::kSurface;
        VfxInstance box_surface_instance(MakeEffect(box, 4321));
        Check(box_surface_instance.Play(), "box surface emitter starts");
        box_surface_instance.Advance(1.0f / 60.0f);
        box_surface_instance.CopySamples(samples, false);
        for (const VfxParticleSample &sample: samples)
            Check(Near(std::abs(sample._position.x), 1.0f) || Near(std::abs(sample._position.y), 2.0f) || Near(std::abs(sample._position.z), 3.0f),
                  "box surface samples select a weighted face");

        VfxEmitterDesc circle = MakeEmitter();
        circle._capacity = 256;
        circle._duration = 1.0f;
        circle._initialize._lifetime = {2.0f, 2.0f};
        circle._initialize._speed = {0.0f, 0.0f};
        circle._initialize._shape._type = EVfxShape::kCircle;
        circle._initialize._shape._distribution = EVfxDistribution::kSurface;
        circle._initialize._shape._radius = 3.0f;
        circle._emission._bursts = {{0.0f, 256}};
        VfxInstance circle_instance(MakeEffect(circle));
        Check(circle_instance.Play(), "circle emitter starts");
        circle_instance.Advance(1.0f / 60.0f);
        circle_instance.CopySamples(samples, false);
        for (const VfxParticleSample &sample: samples)
        {
            const f32 radius = std::sqrt(sample._position.x * sample._position.x + sample._position.z * sample._position.z);
            Check(Near(radius, 3.0f, 1e-4f) && Near(sample._position.y, 0.0f, 1e-5f), "circle surface samples lie on the XZ ring");
        }

        VfxEmitterDesc cone = MakeEmitter();
        cone._capacity = 256;
        cone._duration = 1.0f;
        cone._initialize._lifetime = {2.0f, 2.0f};
        cone._initialize._speed = {1.0f, 1.0f};
        cone._initialize._shape._type = EVfxShape::kCone;
        cone._initialize._shape._angle_degrees = 30.0f;
        cone._emission._bursts = {{0.0f, 256}};
        VfxInstance cone_instance(MakeEffect(cone));
        Check(cone_instance.Play(), "cone emitter starts");
        cone_instance.Advance(1.0f / 60.0f);
        cone_instance.CopySamples(samples, false);
        const f32 minimum_axis = std::cos(30.0f * Math::kDegToRad);
        for (const VfxParticleSample &sample: samples)
            Check(sample._velocity.y >= minimum_axis && Near(Length(sample._velocity), 1.0f), "cone directions remain inside solid angle");

        VfxEmitterDesc first = MakeEmitter();
        first._capacity = 256;
        first._duration = 2.0f;
        first._emission._rate = 60.0f;
        VfxEmitterDesc second = first;
        second._name = "Independent";
        second._emission._rate = 30.0f;
        second._initialize._shape._type = EVfxShape::kBox;
        second._initialize._shape._size = Vector3f(1.0f, 1.0f, 1.0f);
        auto baseline = MakeRef<VfxEffectDesc>();
        baseline->_emitters = {first, second};
        VfxEmitterDesc noisy = first;
        noisy._emission._rate = 120.0f;
        auto changed = MakeRef<VfxEffectDesc>();
        changed->_emitters = {noisy, second};
        VfxInstance baseline_instance(baseline);
        VfxInstance changed_instance(changed);
        baseline_instance.Play();
        changed_instance.Play();
        for (u32 index = 0; index < 30; ++index)
        {
            baseline_instance.Advance(1.0f / 60.0f);
            changed_instance.Advance(1.0f / 60.0f);
        }
        Vector<VfxParticleSample> baseline_samples;
        Vector<VfxParticleSample> changed_samples;
        baseline_instance.CopySamples(baseline_samples, false);
        changed_instance.CopySamples(changed_samples, false);
        size_t baseline_second = 0;
        size_t changed_second = 0;
        for (size_t index = 0; index < baseline_samples.size(); ++index)
        {
            if (!(baseline_samples[index]._emitter_id == second._id)) continue;
            if (baseline_second < changed_samples.size())
            {
                while (changed_second < changed_samples.size() && !(changed_samples[changed_second]._emitter_id == second._id)) ++changed_second;
                if (changed_second < changed_samples.size())
                {
                    Check(baseline_samples[index]._position.x == changed_samples[changed_second]._position.x &&
                                  baseline_samples[index]._position.y == changed_samples[changed_second]._position.y &&
                                  baseline_samples[index]._position.z == changed_samples[changed_second]._position.z,
                          "first emitter activity does not perturb second emitter random stream");
                    ++changed_second;
                }
            }
            ++baseline_second;
        }
        changed_second = 0;
        for (size_t index = 0; index < changed_samples.size(); ++index) changed_second += changed_samples[index]._emitter_id == second._id;
        Check(baseline_second == changed_second, "one emitter's spawn rate does not perturb another emitter's random stream");
    }

    void TestPressureAndDeathAccounting()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 8192;
        emitter._duration = 10.0f;
        emitter._initialize._lifetime = {0.1f, 0.1f};
        emitter._emission._rate = 30000.0f;
        VfxInstance instance(MakeEffect(emitter));
        Check(instance.Play(), "pressure fixture starts");
        const u64 initial_bytes = instance.Diagnostics()._allocated_bytes;
        for (u32 index = 0; index < 300; ++index) instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned > 80000 && instance.Diagnostics()._died > 70000, "pressure run spawns and reclaims particles");
        Check(instance.Diagnostics()._allocated_bytes == initial_bytes && instance.Diagnostics()._peak_alive <= emitter._capacity,
              "particle storage remains preallocated under pressure");
        Vector<VfxParticleSample> samples;
        instance.CopySamples(samples, false);
        Check(instance.Diagnostics()._spawned == instance.Diagnostics()._died + instance.Diagnostics()._alive,
              "dense swap-remove accounts for each particle exactly once");
        for (const VfxParticleSample &sample: samples)
            Check(sample._age > 0.0f && sample._age < sample._lifetime, "particles moved into removed slots continue updating");
    }

    void TestSpawnRequestBudget()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 8;
        emitter._duration = 1.0f;
        emitter._emission._rate = 600.0f;
        VfxSimulationConfig config;
        config._max_spawn_per_emitter_step = 3;
        VfxInstance instance(MakeEffect(emitter), config);
        Check(instance.Play(), "spawn-budget fixture starts");
        instance.Advance(1.0f / 60.0f);
        Check(instance.Diagnostics()._spawned == 3 && instance.Diagnostics()._dropped_spawn == 7,
              "per-emitter spawn budget accounts for rejected integral rate requests");
    }
}// namespace

int main()
{
    LogMgr::Init();
    Allocator::Init();
    int result = 0;
    try
    {
        TestRateAndRepeatability();
        TestBurstPauseStopAndRestart();
        TestCapacityAndTimeBudget();
        TestForcesCurvesAndSpace();
        TestShapeRanges();
        TestOtherShapesAndEmitterIsolation();
        TestPressureAndDeathAccounting();
        TestSpawnRequestBudget();
        std::puts("VfxSimulationSmoke PASS");
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "VfxSimulationSmoke FAIL: %s\n", error.what());
        result = 1;
    }
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
