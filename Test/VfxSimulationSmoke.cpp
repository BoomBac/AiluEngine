#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Vfx/VfxSimulator.h"
#include "Vfx/VfxCodec.h"
#include "Render/Vfx/VfxRenderData.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <iterator>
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

    void TestOutputsShareSimulation()
    {
        for (const EVfxSimulationSpace space: {EVfxSimulationSpace::kLocal, EVfxSimulationSpace::kWorld})
        {
            VfxEmitterDesc emitter = MakeEmitter();
            emitter._space = space;
            emitter._capacity = 32u;
            emitter._duration = 0.5f;
            emitter._loop = true;
            emitter._emission._rate = 120.0f;
            emitter._emission._bursts = {{0.0f, 7u}, {0.2f, 3u}};
            emitter._initialize._shape._type = EVfxShape::kSphere;
            emitter._initialize._shape._radius = 2.0f;
            emitter._initialize._lifetime = {0.15f, 0.6f};
            emitter._initialize._speed = {0.5f, 3.0f};
            emitter._initialize._size_x = {0.1f, 0.5f};
            emitter._initialize._size_y = {0.2f, 0.7f};
            emitter._initialize._rotation_degrees = {-90.0f, 90.0f};
            emitter._update._gravity = Vector3f(0.0f, -2.0f, 0.0f);
            VfxInstance single(MakeEffect(emitter, 0xfedcba9876543210ull));
            VfxRendererDesc mesh;
            mesh._type = EVfxRendererType::kMesh;
            mesh._mesh_guid = Guid("d5d415bf-e429-4690-93be-bcfcad000001");
            mesh._mesh_alignment = EVfxMeshAlignment::kVelocity;
            mesh._mesh_scale = Vector3f(1.0f, 2.0f, 0.5f);
            emitter._renderers.push_back(mesh);
            VfxInstance multiple(MakeEffect(emitter, 0xfedcba9876543210ull));
            Check(single.IsValid() && multiple.IsValid() && single.Play() && multiple.Play(), "single and multiple output instances start");
            for (u32 step = 0u; step < 90u; ++step)
            {
                Matrix4x4f transform = Matrix4x4f::Identity();
                transform[3][0] = static_cast<f32>(step) * 0.05f;
                Check(single.Advance(1.0f / 60.0f, transform) && multiple.Advance(1.0f / 60.0f, transform), "output parity simulation advances");
                const auto &a = single.Diagnostics();
                const auto &b = multiple.Diagnostics();
                Check(a._tick == b._tick && a._steps == b._steps && a._spawned == b._spawned && a._died == b._died && a._alive == b._alive &&
                              a._dropped_spawn == b._dropped_spawn && a._allocated_bytes == b._allocated_bytes &&
                              single.SimulationTime() == multiple.SimulationTime(),
                      "adding mesh output does not advance, allocate or emit a second simulation");
                Vector<VfxParticleSample> first_samples;
                Vector<VfxParticleSample> second_samples;
                single.CopySamples(first_samples, true);
                multiple.CopySamples(second_samples, true);
                Check(first_samples.size() == second_samples.size(), "all outputs consume the same number of live particles");
                for (size_t index = 0u; index < first_samples.size(); ++index)
                {
                    const auto &left = first_samples[index];
                    const auto &right = second_samples[index];
                    Check(left._emitter_id == right._emitter_id && left._stable_id == right._stable_id && left._age == right._age &&
                                  left._lifetime == right._lifetime && left._rotation == right._rotation &&
                                  left._position.x == right._position.x && left._position.y == right._position.y && left._position.z == right._position.z &&
                                  left._velocity.x == right._velocity.x && left._velocity.y == right._velocity.y && left._velocity.z == right._velocity.z &&
                                  left._size.x == right._size.x && left._size.y == right._size.y && left._color.x == right._color.x &&
                                  left._color.y == right._color.y && left._color.z == right._color.z && left._color.w == right._color.w,
                          "mesh output leaves birth identity, random stream, physics and output samples unchanged");
                }
            }
        }
    }

    Matrix4x4f TrailTransform(f32 x, f32 y = 0.0f, f32 z = 0.0f)
    {
        Matrix4x4f transform = Matrix4x4f::Identity();
        transform[3][0] = x;
        transform[3][1] = y;
        transform[3][2] = z;
        return transform;
    }

    VfxEmitterDesc TrailEmitter()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._loop = true;
        emitter._capacity = 8u;
        VfxRendererDesc renderer;
        renderer._type = EVfxRendererType::kTrail;
        renderer._sort = EVfxSortMode::kNone;
        renderer._trail._max_points = 8u;
        renderer._trail._point_lifetime = 0.5f;
        renderer._trail._min_distance = 0.25f;
        renderer._trail._sample_interval = 0.1f;
        emitter._renderers = {renderer};
        return emitter;
    }

    Vector<VfxTrailSample> TrailSamples(const VfxInstance &instance)
    {
        Vector<VfxTrailSample> samples;
        instance.CopyTrailSamples(samples);
        return samples;
    }

    void TestTrailThresholdsPauseTeleportAndDrain()
    {
        VfxSimulationConfig config;
        config._fixed_step = 0.05f;
        VfxInstance instance(MakeEffect(TrailEmitter()), config);
        Check(instance.IsValid() && instance.Play() && instance.Advance(0.0f, TrailTransform(0.0f)), "trail starts at the simulation tick-zero boundary");
        auto samples = TrailSamples(instance);
        Check(samples.size() == 1u && samples[0]._points.size() == 1u && samples[0]._points[0]._time == 0.0 &&
                      samples[0]._points[0]._break_before && samples[0]._points[0]._distance == 0.0,
              "trail origin is an owned world-space point, with a new segment and zero cumulative distance");
        const u64 trail_bytes = instance.Diagnostics()._trail_allocated_bytes;
        Check(instance.Diagnostics()._alive == 0u && instance.Diagnostics()._trail_points == 1u && instance.Diagnostics()._trail_capacity == 8u,
              "trajectory points are separate from particle statistics and have a bounded reserve");
        Check(instance.Advance(0.05f, TrailTransform(0.4f)) && TrailSamples(instance)[0]._points.size() == 1u,
              "movement alone cannot sample before the interval threshold");
        Check(instance.Advance(0.05f, TrailTransform(0.1f)) && TrailSamples(instance)[0]._points.size() == 1u,
              "time alone cannot sample before the distance threshold");
        Check(instance.Advance(0.05f, TrailTransform(0.3f)) && TrailSamples(instance)[0]._points.size() == 2u,
              "a changed position samples once after both thresholds pass");
        const f64 first_time = instance.SimulationTime();
        Check(instance.Advance(0.0f, TrailTransform(9.0f)) && TrailSamples(instance)[0]._points.size() == 2u,
              "zero-delta render preparation does not sample a moving trail");
        Check(instance.Pause() && instance.Advance(0.2f, TrailTransform(9.0f)) && instance.SimulationTime() == first_time &&
                      TrailSamples(instance)[0]._points.size() == 2u, "Pause freezes point sampling and lifetime aging");
        Check(instance.Resume() && instance.Advance(0.05f, TrailTransform(0.4f)) && TrailSamples(instance)[0]._points.size() == 2u,
              "Resume retains the sampling clock instead of collecting paused elapsed time");
        Check(instance.Advance(0.05f, TrailTransform(0.6f)) && TrailSamples(instance)[0]._points.size() == 3u,
              "sampling continues from the last accepted position");
        samples = TrailSamples(instance);
        const f64 distance_before_teleport = samples[0]._points.back()._distance;
        Check(instance.Advance(0.05f, TrailTransform(20.0f)) && instance.Advance(0.05f, TrailTransform(20.0f)), "teleport path advances fixed time");
        samples = TrailSamples(instance);
        Check(samples[0]._points.size() == 4u && samples[0]._points.back()._break_before &&
                      samples[0]._points.back()._distance == distance_before_teleport,
              "Teleport marks a segment break and excludes its jump from cumulative UV distance");
        samples[0]._points.back()._position.x = -500.0f;
        Check(TrailSamples(instance)[0]._points.back()._position.x == 20.0f, "copied trail samples cannot mutate runtime storage");
        Check(instance.StopEmitting() && instance.State() == EVfxInstanceState::kDraining && instance.Diagnostics()._alive == 0u,
              "trail-only instances drain their live points rather than finish with zero particles");
        Check(instance.Pause() && instance.Advance(0.2f, TrailTransform(100.0f)) && instance.Resume(), "draining trail can pause and resume");
        for (u32 step = 0u; step < 12u && instance.State() != EVfxInstanceState::kFinished; ++step)
        {
            Check(instance.Advance(0.05f, TrailTransform(100.0f + step)), "stopped trail advances only lifetime drain");
            Check(instance.Diagnostics()._trail_points <= 4u && instance.Diagnostics()._spawned == 0u,
                  "StopEmitting cannot create more trajectory points or fake particles");
        }
        Check(instance.State() == EVfxInstanceState::kFinished && instance.Diagnostics()._trail_points == 0u &&
                      instance.Diagnostics()._trail_allocated_bytes == trail_bytes, "finished waits for the last point lifetime and retains fixed capacity");

        VfxInstance stationary(MakeEffect(TrailEmitter()), config);
        Check(stationary.Play() && stationary.Advance(0.0f), "stationary trail seeds one point");
        for (u32 step = 0u; step < 30u; ++step)
        {
            Check(stationary.Advance(0.05f), "stationary trail simulation advances");
        }
        Check(stationary.Diagnostics()._trail_points == 0u && stationary.Diagnostics()._trail_dropped_points == 0u &&
                      stationary.Diagnostics()._alive == 0u, "zero motion never duplicates points, including after the initial point expires");
    }

    void TestTrailRingBudgetAndReset()
    {
        VfxEmitterDesc emitter = TrailEmitter();
        auto &settings = emitter._renderers.front()._trail;
        settings._max_points = 4u;
        settings._point_lifetime = 30.0f;
        settings._min_distance = 0.1f;
        settings._sample_interval = 0.125f;
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxInstance instance(MakeEffect(emitter), config);
        Check(instance.IsValid() && instance.Play() && instance.Advance(0.0f), "fixed-capacity ring fixture seeds");
        const u64 bytes = instance.Diagnostics()._trail_allocated_bytes;
        const u64 particle_bytes = instance.Diagnostics()._allocated_bytes;
        for (u32 step = 1u; step <= 7u; ++step)
        {
            Check(instance.Advance(0.125f, TrailTransform(step * 0.25f)), "ring fixture moves along the actual emitter transform");
        }
        const auto samples = TrailSamples(instance);
        Check(samples.size() == 1u && samples[0]._points.size() == 4u && instance.Diagnostics()._trail_dropped_points == 4u,
              "full ring evicts and counts the oldest sample instead of allocating more storage");
        for (u32 index = 0u; index < 4u; ++index)
        {
            const auto &point = samples[0]._points[index];
            Check(point._position.x == 1.0f + index * 0.25f && point._time == 0.5 + index * 0.125 &&
                          Near(static_cast<f32>(point._distance), point._position.x, 1e-6f),
                  "wrapped ring copies points in time order and preserves cumulative distance rather than renormalizing UV");
        }
        for (u32 step = 8u; step <= 507u; ++step)
        {
            Check(instance.Advance(0.125f, TrailTransform(step * 0.25f)), "long-running ring fixture advances");
            Check(instance.Diagnostics()._trail_capacity == 4u && instance.Diagnostics()._trail_allocated_bytes == bytes &&
                          instance.Diagnostics()._allocated_bytes == particle_bytes && instance.Diagnostics()._trail_points == 4u,
                  "trail and particle capacity payloads remain stable through repeated ring wrapping");
        }
        instance.StopAndClear();
        Check(instance.Diagnostics()._trail_points == 0u && instance.Diagnostics()._trail_dropped_points == 0u &&
                      instance.Diagnostics()._trail_capacity == 4u && instance.Diagnostics()._trail_allocated_bytes == bytes,
              "StopClear resets point clock, ring and drops while retaining the owned allocation");
        Check(instance.Play() && instance.Advance(0.0f, TrailTransform(5.0f)), "cleared trail restarts at a new world origin");
        const auto reset = TrailSamples(instance);
        Check(reset[0]._points.size() == 1u && reset[0]._points[0]._position.x == 5.0f && reset[0]._points[0]._distance == 0.0 &&
                      reset[0]._points[0]._time == 0.0 && reset[0]._points[0]._break_before, "restart has no previous trail history");
        config._max_trail_points_per_effect = 3u;
        VfxInstance over_budget(MakeEffect(emitter), config);
        Check(!over_budget.IsValid(), "instance rejects trail capacity before allocating a ring beyond its configured effect budget");
        emitter._enabled = false;
        VfxInstance disabled(MakeEffect(emitter), config);
        Check(disabled.IsValid() && disabled.Diagnostics()._trail_capacity == 0u, "disabled emitters do not reserve trajectory points");
    }

    void TestTrailOutputIsolationAndEmitterTiming()
    {
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._capacity = 64u;
        emitter._loop = true;
        emitter._emission._rate = 24.0f;
        emitter._initialize._lifetime = {0.2f, 0.5f};
        emitter._initialize._shape._type = EVfxShape::kSphere;
        emitter._initialize._shape._radius = 1.0f;
        VfxInstance baseline(MakeEffect(emitter), config);
        VfxRendererDesc first = TrailEmitter()._renderers.front();
        first._trail._point_lifetime = 1.0f;
        first._trail._sample_interval = 0.125f;
        VfxRendererDesc second = first;
        second._id = Guid::Generate();
        second._trail._max_points = 4u;
        second._trail._sample_interval = 0.25f;
        emitter._renderers.push_back(first);
        emitter._renderers.push_back(second);
        VfxInstance combined(MakeEffect(emitter), config);
        Check(baseline.Play() && combined.Play() && baseline.Advance(0.0f) && combined.Advance(0.0f), "multi-output trail fixture starts");
        for (u32 step = 1u; step <= 6u; ++step)
        {
            const auto transform = TrailTransform(step * 0.5f, step * 0.25f);
            Check(baseline.Advance(0.125f, transform) && combined.Advance(0.125f, transform), "shared simulation clock advances once per fixed step");
            Check(baseline.Diagnostics()._tick == combined.Diagnostics()._tick && baseline.Diagnostics()._spawned == combined.Diagnostics()._spawned &&
                          baseline.Diagnostics()._died == combined.Diagnostics()._died && baseline.Diagnostics()._alive == combined.Diagnostics()._alive &&
                          baseline.Diagnostics()._allocated_bytes == combined.Diagnostics()._allocated_bytes,
                  "multiple Trail outputs leave particle simulation counts, random stream and storage unchanged");
            Vector<VfxParticleSample> expected, actual;
            baseline.CopySamples(expected, true);
            combined.CopySamples(actual, true);
            Check(expected.size() == actual.size(), "multiple Trail outputs do not duplicate particle samples");
            for (u32 index = 0u; index < expected.size(); ++index)
            {
                Check(expected[index]._stable_id == actual[index]._stable_id && expected[index]._age == actual[index]._age &&
                              expected[index]._position.x == actual[index]._position.x && expected[index]._position.y == actual[index]._position.y &&
                              expected[index]._position.z == actual[index]._position.z, "Trail sampling cannot alter particle state or seed consumption");
            }
        }
        const auto samples = TrailSamples(combined);
        Check(samples.size() == 2u && samples[0]._renderer_id == first._id && samples[1]._renderer_id == second._id &&
                      samples[0]._emitter_id == emitter._id && samples[0]._points.size() == 7u && samples[1]._points.size() == 4u,
              "Trail outputs keep independent sample intervals and stable authored output ordering");
        Check(combined.Diagnostics()._trail_capacity == 12u && combined.Diagnostics()._trail_points == 11u,
              "multiple ring capacities and live point counts are aggregated separately");
        config._max_trail_points_per_effect = 11u;
        VfxInstance over_budget(MakeEffect(emitter), config);
        Check(!over_budget.IsValid(), "effect trail budget aggregates all output rings");

        emitter = TrailEmitter();
        emitter._loop = false;
        emitter._start_delay = 0.25f;
        emitter._duration = 0.25f;
        emitter._renderers.front()._trail._sample_interval = 0.125f;
        emitter._renderers.front()._trail._min_distance = 0.0f;
        config._max_trail_points_per_effect = 65536u;
        VfxInstance delayed(MakeEffect(emitter), config);
        Check(delayed.Play() && delayed.Advance(0.0f) && delayed.Diagnostics()._trail_points == 0u, "start delay prevents premature trail points");
        Check(delayed.Advance(0.125f, TrailTransform(0.25f)) && delayed.Diagnostics()._trail_points == 0u, "inactive delay ticks remain empty");
        Check(delayed.Advance(0.125f, TrailTransform(0.5f)) && delayed.Diagnostics()._trail_points == 1u, "first active fixed boundary starts the trail");
        Check(delayed.Advance(0.125f, TrailTransform(0.75f)) && delayed.Advance(0.125f, TrailTransform(1.0f)) &&
                      delayed.State() == EVfxInstanceState::kDraining && delayed.Diagnostics()._trail_points == 3u,
              "natural emitter completion stops new samples but retains the last active endpoint for drain");
        for (u32 step = 0u; step < 4u; ++step)
        {
            Check(delayed.Advance(0.125f, TrailTransform(10.0f + step)), "completed emitter drains without new trajectory points");
        }
        Check(delayed.State() == EVfxInstanceState::kFinished && delayed.Diagnostics()._trail_points == 0u,
              "natural completion waits for particles and trajectory lifetimes");
        emitter._loop = true;
        emitter._renderers.front()._trail._point_lifetime = 2.0f;
        VfxInstance looping(MakeEffect(emitter), config);
        Check(looping.Play(), "looped delayed Trail fixture starts");
        for (u32 step = 1u; step <= 6u; ++step)
        {
            Check(looping.Advance(0.125f, TrailTransform(step * 0.25f)), "looped delayed emitter advances");
        }
        const auto loop_samples = TrailSamples(looping);
        Check(loop_samples[0]._points.size() == 3u && loop_samples[0]._points.back()._break_before,
              "a new emission window breaks the trail across the loop start delay instead of drawing through the inactive interval");
    }

    VfxParameterValue ParameterValue(EVfxParameterType type, Vector4f value = Vector4f(1.0f), bool enabled = true)
    {
        VfxParameterValue result;
        result._type = type;
        result._value = value;
        result._bool_value = enabled;
        return result;
    }

    Ref<VfxEffectDesc> ParameterEffect()
    {
        auto description = MakeRef<VfxEffectDesc>();
        auto &emitter = description->_emitters.front();
        emitter = MakeEmitter();
        emitter._capacity = 64u;
        emitter._duration = 2.0f;
        emitter._initialize._lifetime = {2.0f, 2.0f};
        emitter._initialize._size_x = {1.0f, 1.0f};
        emitter._initialize._size_y = {1.0f, 1.0f};
        emitter._emission._rate = 8.0f;
        emitter._emission._bursts = {{0.0f, 2u}};
        const EVfxParameterTarget targets[] = {EVfxParameterTarget::kEmissionRateMultiplier, EVfxParameterTarget::kSizeMultiplier,
                EVfxParameterTarget::kColorMultiplier, EVfxParameterTarget::kBirthVelocity, EVfxParameterTarget::kAcceleration,
                EVfxParameterTarget::kEmissionEnabled, EVfxParameterTarget::kRendererIntensity};
        const EVfxParameterType types[] = {EVfxParameterType::kFloat, EVfxParameterType::kFloat, EVfxParameterType::kColor,
                EVfxParameterType::kVector, EVfxParameterType::kVector, EVfxParameterType::kBool, EVfxParameterType::kFloat};
        for (u32 index = 0u; index < std::size(targets); ++index)
        {
            VfxParameterDesc parameter;
            parameter._name = "Runtime" + std::to_string(index);
            parameter._type = types[index];
            parameter._minimum = types[index] == EVfxParameterType::kVector ? -4.0f : 0.0f;
            parameter._maximum = types[index] == EVfxParameterType::kBool ? 1.0f : 4.0f;
            parameter._default_value = ParameterValue(types[index], types[index] == EVfxParameterType::kVector ? Vector4f(0.0f) : Vector4f(1.0f));
            parameter._bindings = {{emitter._id, targets[index]}};
            description->_parameters.push_back(std::move(parameter));
        }
        Check(ValidateVfxEffect(*description), "runtime parameter fixture satisfies canonical type/binding/range validation");
        return description;
    }

    VfxParameterRuntimeValue ParameterState(const VfxInstance &instance, Guid parameter_id)
    {
        Vector<VfxParameterRuntimeValue> values;
        instance.CopyParameterValues(values);
        const auto found = std::find_if(values.begin(), values.end(), [&](const auto &value) { return value._parameter_id == parameter_id; });
        Check(found != values.end(), "parameter inspection retains the stable ID");
        return *found;
    }

    void TestParameterBoundariesAndIsolation()
    {
        auto description = ParameterEffect();
        const String authored = EncodeVfxEffect(*description);
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxInstance first(description, config), second(description, config);
        const Guid size_id = description->_parameters[1]._id, color_id = description->_parameters[2]._id;
        const Guid intensity_id = description->_parameters[6]._id, rate_id = description->_parameters[0]._id;
        String error;
        Check(first.SetParameter(size_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(2.0f)), error) &&
                      first.SetParameter(color_id, ParameterValue(EVfxParameterType::kColor, Vector4f(0.5f, 2.0f, 1.0f, 0.25f)), error) &&
                      first.SetParameter(intensity_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(3.0f)), error) &&
                      first.SetParameter(rate_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(2.0f)), error),
              "typed instance overrides queue independently");
        auto state = ParameterState(first, size_id);
        Check(state._value._value.x == 1.0f && state._pending_value._value.x == 2.0f && state._has_pending && !state._overridden,
              "inspection distinguishes active defaults from pending instance overrides");
        Check(first.Advance(0.0f) && ParameterState(first, size_id)._has_pending, "stopped Advance cannot commit queued parameters");
        Check(!first.SetParameter(size_id, ParameterValue(EVfxParameterType::kVector), error) && error == "parameter_type_mismatch",
              "type mismatch rejects synchronously");
        Check(!first.SetParameter(size_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(5.0f)), error) && error == "parameter_out_of_range",
              "out-of-range value rejects synchronously");
        Check(!first.SetParameter(size_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(std::numeric_limits<f32>::quiet_NaN())), error),
              "nonfinite values never enter pending slots");
        Check(ParameterState(first, size_id)._pending_value._value.x == 2.0f && !first.ClearParameter(Guid::Generate(), error) &&
                      error == "parameter_not_found", "rejected requests preserve earlier pending values");
        Check(first.Play() && first.Advance(0.0f) && second.Play() && second.Advance(0.0f), "initial zero-time boundary commits before zero bursts");
        Vector<VfxParticleSample> samples, independent;
        first.CopySamples(samples);
        second.CopySamples(independent);
        Check(samples.size() == 2u && independent.size() == 2u && samples[0]._size.x == 2.0f && independent[0]._size.x == 1.0f &&
                      samples[0]._color.x == 1.5f && samples[0]._color.y == 6.0f && samples[0]._color.z == 3.0f && samples[0]._color.w == 0.25f,
              "size/color/intensity affect all output samples, intensity changes RGB only, and same-asset instances remain independent");
        Check(ParameterState(first, size_id)._overridden && !ParameterState(first, size_id)._has_pending,
              "committed runtime inspection reports an active override");
        Check(first.SetParameter(size_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(3.0f)), error) && first.Advance(0.0f) &&
                      first.Advance(0.0625f) && ParameterState(first, size_id)._value._value.x == 2.0f && ParameterState(first, size_id)._has_pending,
              "after initialization, zero or substep delta never commits pending values even while tick remains zero");
        Check(first.Pause() && first.Advance(0.25f) && ParameterState(first, size_id)._has_pending && first.Resume() && first.Advance(0.0625f),
              "paused values stay pending until the resumed fixed-step boundary");
        first.CopySamples(samples);
        Check(first.Diagnostics()._tick == 1u && first.Diagnostics()._spawned == 4u && samples[0]._size.x == 3.0f,
              "one step commits output modifiers and scales only continuous rate, without scaling the initial burst");
        Check(first.ClearParameter(size_id, error) && first.Advance(0.0f) && ParameterState(first, size_id)._overridden && first.Advance(0.125f),
              "ClearParameter queues the default rather than changing live output immediately");
        Check(!ParameterState(first, size_id)._overridden && ParameterState(first, size_id)._value._value.x == 1.0f,
              "clear commits the declared default and clears only that override flag");
        Check(first.SetParameter(size_id, ParameterValue(EVfxParameterType::kFloat, Vector4f(4.0f)), error), "queue an override before StopClear");
        first.StopAndClear();
        Check(ParameterState(first, size_id)._has_pending && first.Play() && first.Advance(0.0f), "StopClear retains active and pending instance overrides");
        first.CopySamples(samples);
        Check(samples.size() == 2u && samples[0]._size.x == 4.0f && ParameterState(first, size_id)._overridden,
              "restart applies retained pending values before newly born particles");
        Check(first.StopEmitting() && first.ClearParameter(color_id, error) && first.Advance(0.125f),
              "draining instances still commit update/output parameters");
        first.CopySamples(samples);
        Check(first.State() == EVfxInstanceState::kDraining && samples[0]._color.x == 3.0f && samples[0]._color.w == 1.0f &&
                      EncodeVfxEffect(*description) == authored, "drain output changes neither resurrect emission nor mutate the immutable asset");
    }

    void TestParameterBirthUpdateAndGate()
    {
        auto description = ParameterEffect();
        auto &emitter = description->_emitters.front();
        emitter._initialize._speed = {1.0f, 1.0f};
        emitter._emission._bursts = {{0.0f, 1u}};
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxInstance instance(description, config);
        String error;
        Check(instance.Play() && instance.Advance(0.0f) &&
                      instance.SetParameter(description->_parameters[3]._id, ParameterValue(EVfxParameterType::kVector, Vector4f(1, 0, 0, 0)), error) &&
                      instance.Advance(0.125f), "birth velocity binds before later births");
        Vector<VfxParticleSample> samples;
        instance.CopySamples(samples, false);
        Check(samples.size() == 2u && samples[0]._velocity.x == 0.0f && samples[0]._velocity.y == 1.0f &&
                      samples[1]._velocity.x == 1.0f && samples[1]._velocity.y == 1.0f, "birth-only velocity leaves existing particle velocity unchanged");
        Check(instance.SetParameter(description->_parameters[4]._id, ParameterValue(EVfxParameterType::kVector, Vector4f(0, 2, 0, 0)), error) &&
                      instance.Advance(0.125f), "additive acceleration commits on the next update boundary");
        instance.CopySamples(samples, false);
        Check(samples.size() == 3u && Near(samples[0]._velocity.y, 1.25f, 1e-6f) && Near(samples[1]._velocity.y, 1.25f, 1e-6f) &&
                      samples[2]._velocity.y == 1.0f, "acceleration affects all alive particles, while end-of-step births have no fabricated age");
        auto world = MakeRef<VfxEffectDesc>(*description);
        world->_emitters.front()._space = EVfxSimulationSpace::kWorld;
        world->_emitters.front()._emission._rate = 0.0f;
        VfxInstance world_instance(world, config);
        Matrix4x4f transform = Matrix4x4f::Identity();
        transform[0][0] = 0.0f;
        transform[0][1] = 1.0f;
        transform[1][0] = -1.0f;
        transform[1][1] = 0.0f;
        Check(world_instance.SetParameter(world->_parameters[3]._id, ParameterValue(EVfxParameterType::kVector, Vector4f(1, 0, 0, 0)), error) &&
                      world_instance.Play() && world_instance.Advance(0.0f, transform), "world birth override commits before the birth transform");
        world_instance.CopySamples(samples, true);
        Check(samples.size() == 1u && Near(samples[0]._velocity.x, -1.0f, 1e-6f) && Near(samples[0]._velocity.y, 1.0f, 1e-6f),
              "additive birth velocity is authored in simulation space and transformed once to world space");

        auto gated = ParameterEffect();
        auto &gate_emitter = gated->_emitters.front();
        gate_emitter._emission._bursts = {{0.0f, 2u}, {0.125f, 3u}};
        gate_emitter._duration = 1.0f;
        VfxRendererDesc trail = TrailEmitter()._renderers.front();
        trail._trail._sample_interval = 0.125f;
        trail._trail._min_distance = 0.0f;
        gate_emitter._renderers.push_back(trail);
        VfxInstance gate(gated, config);
        const Guid gate_id = gated->_parameters[5]._id;
        Check(gate.SetParameter(gate_id, ParameterValue(EVfxParameterType::kBool, Vector4f(1.0f), false), error) && gate.Play() && gate.Advance(0.0f) &&
                      gate.Advance(0.125f, TrailTransform(0.25f)) && gate.Advance(0.125f, TrailTransform(0.5f)),
              "bool emission gate suppresses initial and later births");
        Vector<VfxEmitterDiagnostics> diagnostics;
        gate.CopyEmitterDiagnostics(diagnostics);
        Check(gate.Diagnostics()._spawned == 0u && gate.Diagnostics()._trail_points == 0u && diagnostics[0]._emission_elapsed == 0.25 &&
                      diagnostics[0]._emitting, "disabled emission suppresses bursts/rate/Trail while keeping its emitter clock and future window");
        Check(gate.SetParameter(gate_id, ParameterValue(EVfxParameterType::kBool), error) && gate.Advance(0.125f, TrailTransform(0.75f)),
              "bool emission can re-enable inside the active duration");
        Check(gate.Diagnostics()._spawned == 1u && gate.Diagnostics()._trail_points == 1u && gate.Diagnostics()._dropped_spawn == 0u,
              "reenabling emits only current continuous births and does not replay missed bursts or count gated events as budget drops");
    }

    void TestParameterTrailPackets()
    {
        auto description = ParameterEffect();
        auto &emitter = description->_emitters.front();
        emitter._emission._rate = 0.0f;
        emitter._emission._bursts.clear();
        emitter._renderers = {TrailEmitter()._renderers.front()};
        emitter._renderers.front()._trail._width = 0.2f;
        emitter._renderers.front()._trail._color_over_age._keys = {{0.0f, Vector4f(1, 2, 3, 0.5f)}, {1.0f, Vector4f(1, 2, 3, 0.5f)}};
        const String authored = EncodeVfxEffect(*description);
        VfxSimulationConfig config;
        config._fixed_step = 0.125f;
        VfxInstance instance(description, config);
        String error;
        Check(instance.SetParameter(description->_parameters[1]._id, ParameterValue(EVfxParameterType::kFloat, Vector4f(2)), error) &&
                      instance.SetParameter(description->_parameters[2]._id, ParameterValue(EVfxParameterType::kColor, Vector4f(0.5f, 1, 2, 0.25f)), error) &&
                      instance.SetParameter(description->_parameters[6]._id, ParameterValue(EVfxParameterType::kFloat, Vector4f(3)), error) &&
                      instance.Play() && instance.Advance(0.0f) && instance.Advance(0.125f, TrailTransform(0.5f)),
              "Trail renderer modifiers commit at the shared boundary");
        const Ref<const Render::VfxCpuRenderSnapshot> packet = Render::BuildVfxRenderSnapshot(instance, *description, 1u);
        const auto &output = packet->_emitters.front()._renderers.front()._trail;
        const auto &color = output._color_over_age._keys.front()._color;
        Check(packet->_emitters.front()._particles.empty() && packet->_emitters.front()._trail_points.front().size() == 2u &&
                      Near(output._width, 0.4f, 1e-6f) && color.x == 1.5f && color.y == 6.0f && color.z == 18.0f && color.w == 0.125f,
              "Trail packet copies apply size/color/intensity once without inventing particles or mutating point geometry");
        Check(instance.ClearParameter(description->_parameters[1]._id, error) && instance.Advance(0.125f, TrailTransform(1.0f)),
              "Trail output default can be restored");
        const auto next = Render::BuildVfxRenderSnapshot(instance, *description, 1u);
        Check(Near(next->_emitters.front()._renderers.front()._trail._width, 0.2f, 1e-6f) && Near(output._width, 0.4f, 1e-6f) &&
                      EncodeVfxEffect(*description) == authored, "old Trail packets stay immutable while new output values use the current parameter snapshot");
    }

    void TestWorldWindAndPlane()
    {
        VfxEmitterDesc emitter = MakeEmitter();
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._emission._bursts = {{0.0f, 1u}};
        emitter._update._wind_strength = 2.0f;
        WindFieldSnapshot wind;
        wind._has_global_wind = true;
        wind._direction = Vector3f(1.0f, 0.0f, 0.0f);
        wind._speed = 3.0f;
        wind._cloud_speed_scale = 999.0f; // Particle wind must not use cloud advection scale.
        VfxInstance following(MakeEffect(emitter));
        following.SetWindSnapshot(wind);
        Check(following.Play() && following.Advance(0.0f), "wind fixture initial birth");
        for (u32 tick = 0u; tick < 60u; ++tick)
            Check(following.Advance(1.0f / 60.0f), "wind fixed step");
        Vector<VfxParticleSample> samples;
        following.CopySamples(samples, true);
        Check(samples.size() == 1u && Near(samples.front()._velocity.x, 3.0f * (1.0f - std::exp(-2.0f)), 1e-4f),
              "exponential wind response matches the analytic constant-velocity field");
        Check(std::abs(samples.front()._position.y) < 1e-5f, "wind is in world units");
        emitter._update._wind_strength = 0.0f;
        VfxInstance disabled(MakeEffect(emitter));
        disabled.SetWindSnapshot(wind);
        Check(disabled.Play() && disabled.Advance(1.0f / 60.0f), "disabled wind starts");
        disabled.CopySamples(samples, true);
        Check(samples.size() == 1u && Length(samples.front()._velocity) == 0.0f, "zero response never changes default trajectory");

        emitter._initialize._direction = Vector3f(0.0f, -1.0f, 0.0f);
        emitter._initialize._speed = {2.0f, 2.0f};
        emitter._update._collision_plane = VfxPlaneCollisionDesc{0.25f, 0.5f};
        VfxInstance bounce(MakeEffect(emitter));
        Check(bounce.Play() && bounce.Advance(0.0f), "plane fixture initial birth");
        bounce.CopySamples(samples, true);
        Check(samples.size() == 1u && Near(samples.front()._position.y, 0.25f, 1e-6f) &&
              Near(samples.front()._velocity.y, 1.0f, 1e-6f), "zero-time birth below a plane clamps and reflects the negative Y component");
        Check(bounce.Advance(1.0f / 60.0f), "plane bounce fixed step");
        bounce.CopySamples(samples, true);
        Check(Near(samples.front()._position.y, 0.25f + 1.0f / 60.0f, 1e-6f) &&
              Near(samples.front()._velocity.y, 1.0f, 1e-6f), "upward motion is not reflected");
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
#include "VfxChildSimulationSmoke.h"
}// namespace

int main(int argc, char **argv)
{
    LogMgr::Init();
    Allocator::Init();
    int result = 0;
    try
    {
        const bool mesh_only = argc == 2 && StringView(argv[1]) == "--mesh-only";
        const bool trail_only = argc == 2 && StringView(argv[1]) == "--trail-only";
        const bool parameters_only = argc == 2 && StringView(argv[1]) == "--parameters-only";
        const bool children_only = argc == 2 && StringView(argv[1]) == "--children-only";
        if (argc > 1 && !mesh_only && !trail_only && !parameters_only && !children_only)
            throw std::runtime_error("usage: VfxSimulationSmoke [--mesh-only|--trail-only|--parameters-only|--children-only]");
        if (!mesh_only && !trail_only && !parameters_only && !children_only)
        {
            TestRateAndRepeatability();
            TestBurstPauseStopAndRestart();
            TestCapacityAndTimeBudget();
            TestForcesCurvesAndSpace();
            TestShapeRanges();
            TestOtherShapesAndEmitterIsolation();
            TestPressureAndDeathAccounting();
            TestSpawnRequestBudget();
            TestWorldWindAndPlane();
        }
        if (!trail_only && !parameters_only && !children_only)
        {
            TestOutputsShareSimulation();
        }
        if (!mesh_only && !parameters_only && !children_only)
        {
            TestTrailThresholdsPauseTeleportAndDrain();
            TestTrailRingBudgetAndReset();
            TestTrailOutputIsolationAndEmitterTiming();
        }
        if (!mesh_only && !trail_only && !children_only)
        {
            TestParameterBoundariesAndIsolation();
            TestParameterBirthUpdateAndGate();
            TestParameterTrailPackets();
        }
        if (children_only)
        {
            TestChildEventBoundaries();
            TestChildEventBudgetAndControls();
            TestChildEventPrewarmAndTrail();
        }
        std::puts(children_only ? "VfxSimulationSmoke PASS children-only" : parameters_only ? "VfxSimulationSmoke PASS parameters-only" :
                          trail_only ? "VfxSimulationSmoke PASS trail-only" : "VfxSimulationSmoke PASS");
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
