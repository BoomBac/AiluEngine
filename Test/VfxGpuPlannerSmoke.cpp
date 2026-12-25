#include "Vfx/VfxGpuTickPlan.h"
#include <cstdio>
#include <limits>
#include <numeric>

using namespace Ailu;

namespace
{
    bool Near(f32 x, f32 y)
    {
        return std::abs(x - y) <= 1e-6f;
    }

    u64 Kept(const VfxGpuTickPlan &plan)
    {
        return std::accumulate(plan._birth_ranges.begin(), plan._birth_ranges.end(), 0ull,
            [](u64 total, const VfxGpuBirthRange &range) { return total + range._count; });
    }

    VfxEffectDesc MakeEffect()
    {
        VfxEffectDesc desc;
        auto &emitter = desc._emitters.front();
        emitter._backend = EVfxBackend::kGpu;
        emitter._space = EVfxSimulationSpace::kWorld;
        emitter._renderers.front()._blend = EVfxBlendMode::kAdditive;
        emitter._renderers.front()._sort = EVfxSortMode::kNone;
        emitter._capacity = 65536;
        emitter._duration = 8.0f;
        emitter._initialize._lifetime = {0.25f, 0.25f};
        emitter._bounds = VfxEmitterBounds{Vector3f(-1.f), Vector3f(1.f)};
        return desc;
    }
}

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); return 1; } ++checks; } while(false)

int main()
{
    u32 checks = 0;
    VfxSimulationConfig config;
    config._fixed_step = 0.125f; // exactly representable, useful for boundary fixtures.
    const auto identity = Matrix4x4f::Identity();

    // Initial zero-time boundary is a separate tick, emitted exactly once after Play/Resume, even
    // when the preview's PrepareForRender(0) runs repeatedly. Requests retain original array order.
    auto desc = MakeEffect();
    desc._emitters.front()._emission._bursts = {{0.0f, 10000}, {0.0f, 1}};
    VfxGpuTimeline timeline(desc, config);
    CHECK(timeline.IsValid() && timeline.Play() && timeline.Pause());
    CHECK(timeline.Advance(0.0f, identity) && timeline.Consume(0).empty());
    CHECK(timeline.Resume() && timeline.Advance(0.0f, identity));
    for (u32 i = 0; i < 8; ++i)
        CHECK(timeline.Advance(0.0f, identity));
    auto plans = timeline.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._tick == 0 && plans[0]._delta_time == 0.0f && plans[0]._requested == 10001);
    CHECK(Kept(plans[0]) == 4096 && plans[0]._requested - Kept(plans[0]) == 5905);
    CHECK(plans[0]._birth_ranges.size() == 1 && plans[0]._birth_ranges[0]._count == 4096);
    CHECK(timeline.Consume(0).empty());
    CHECK(timeline.Advance(config._fixed_step, identity));
    plans = timeline.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._tick == 1 && plans[0]._requested == 0);

    // Exact 10000-birth plan, the requested/kept counts are independent of actual GPU slot availability.
    desc._emitters.front()._emission._bursts = {{0.0f, 10000}};
    VfxGpuTimeline cap(desc, config);
    CHECK(cap.Play() && cap.Advance(0.0f, identity));
    plans = cap.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._requested == 10000 && Kept(plans[0]) == 4096 &&
        plans[0]._requested - Kept(plans[0]) == 5904);

    // Fractional crossing, precise birth offsets, rate range preceding authored burst array.
    desc = MakeEffect();
    desc._emitters.front()._emission._rate = 16.0f;
    desc._emitters.front()._emission._bursts = {{0.03125f, 2}, {0.0625f, 1}, {0.125f, 3}};
    VfxGpuTimeline rate(desc, config);
    CHECK(rate.Play() && rate.Advance(0.0625f, identity) && rate.Consume(0).empty());
    CHECK(rate.Advance(0.0625f, identity));
    plans = rate.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._requested == 5 && plans[0]._birth_ranges.size() == 3);
    CHECK(plans[0]._birth_ranges[0]._count == 2 && Near(plans[0]._birth_ranges[0]._first_birth_offset, 0.0625f) &&
        Near(plans[0]._birth_ranges[0]._birth_interval, 0.0625f));
    CHECK(plans[0]._birth_ranges[1]._count == 2 && Near(plans[0]._birth_ranges[1]._first_birth_offset, 0.03125f));
    CHECK(plans[0]._birth_ranges[2]._count == 1 && Near(plans[0]._birth_ranges[2]._first_birth_offset, 0.0625f));
    CHECK(rate.Advance(0.125f, identity));
    plans = rate.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._requested == 5 && plans[0]._birth_ranges.size() == 2);
    CHECK(plans[0]._birth_ranges[1]._count == 3 && Near(plans[0]._birth_ranges[1]._first_birth_offset, 0.0f));

    // Delayed zero-time bursts, multiple authored events at the same time, and wrap preserving order.
    // Cycle length .375; active starts .125, .5, .875; steps on the exact boundary must not double emit.
    desc = MakeEffect();
    auto &emitter = desc._emitters.front();
    emitter._start_delay = 0.125f;
    emitter._duration = 0.25f;
    emitter._loop = true;
    emitter._emission._bursts = {{0.0f, 2}, {0.0f, 3}, {0.125f, 1}};
    VfxGpuTimeline loop(desc, config);
    CHECK(loop.Play() && loop.Advance(0.0f, identity) && loop.Consume(0).empty());
    const u32 expected[] = {0, 5, 1, 0, 5, 1, 0, 5, 1};
    for (u32 step = 0; step < 9; ++step)
    {
        CHECK(loop.Advance(config._fixed_step, identity));
        plans = loop.Consume(0);
        CHECK(plans.size() == 1 && plans[0]._requested == expected[step]);
        if (expected[step] == 5)
            CHECK(plans[0]._birth_ranges.size() == 2 && plans[0]._birth_ranges[0]._count == 2 &&
                plans[0]._birth_ranges[1]._count == 3 && Near(plans[0]._birth_ranges[0]._first_birth_offset, 0.0f));
    }

    // Pause/drain never advances unintentionally; restart clears rate remainder and pending state.
    CHECK(loop.Pause());
    const auto old_tick = loop.Tick();
    CHECK(loop.Advance(0.25f, identity) && loop.Tick() == old_tick && loop.Consume(0).empty());
    CHECK(loop.StopEmitting() && loop.State() == EVfxInstanceState::kPaused && loop.Resume());
    CHECK(loop.State() == EVfxInstanceState::kDraining);
    CHECK(loop.Advance(0.25f, identity) && loop.State() == EVfxInstanceState::kDraining);
    // M2: lifetime estimation cannot retire GPU particles; only a fence-qualified zero alive count can.
    loop.ConfirmDrained();
    CHECK(loop.State() == EVfxInstanceState::kFinished);
    plans = loop.Consume(0);
    CHECK(plans.size() == 2 && plans[0]._requested == 0 && plans[1]._requested == 0);
    loop.Clear();
    CHECK(loop.Tick() == 0 && loop.Elapsed() == 0.0 && loop.State() == EVfxInstanceState::kStopped && loop.Consume(0).empty());
    CHECK(loop.Play() && loop.Advance(0.25f, identity));
    plans = loop.Consume(0);
    CHECK(plans.size() == 2 && plans[0]._requested == 0 && plans[1]._requested == 5);

    // Invalid input must not consume initial boundary or increment simulation time.
    VfxGpuTimeline invalid(desc, config);
    CHECK(invalid.Play());
    auto invalid_matrix = identity;
    invalid_matrix[3][0] = std::numeric_limits<f32>::infinity();
    CHECK(!invalid.Advance(0.125f, invalid_matrix));
    CHECK(!invalid.Advance(std::numeric_limits<f32>::quiet_NaN(), identity));
    CHECK(!invalid.Advance(-0.125f, identity));
    CHECK(invalid.Tick() == 0 && invalid.Consume(0).empty() && invalid.Consume(99).empty());
    auto invalid_config = config;
    invalid_config._fixed_step = 0.0f;
    VfxGpuTimeline invalid_step(desc, invalid_config);
    CHECK(!invalid_step.IsValid() && !invalid_step.Play());
    auto invalid_desc = desc;
    invalid_desc._emitters.front()._start_delay = 0;
    invalid_desc._emitters.front()._duration = 1e-8f;
    VfxGpuTimeline invalid_cycle(invalid_desc, config);
    CHECK(!invalid_cycle.IsValid() && !invalid_cycle.Play());
    // M2: all typed parameters resolve at initial/fixed boundaries and preserve the distinction
    // between birth/update modifiers and renderer-only values. No CPU sample array is generated.
    desc = MakeEffect();
    desc._emitters.front()._emission._rate = 8.0f;
    desc._emitters.front()._emission._bursts = {{0.0f, 3}};
    const EVfxParameterTarget targets[] = {EVfxParameterTarget::kEmissionRateMultiplier, EVfxParameterTarget::kSizeMultiplier,
        EVfxParameterTarget::kColorMultiplier, EVfxParameterTarget::kBirthVelocity, EVfxParameterTarget::kAcceleration,
        EVfxParameterTarget::kRendererIntensity, EVfxParameterTarget::kEmissionEnabled};
    const EVfxParameterType types[] = {EVfxParameterType::kFloat, EVfxParameterType::kFloat, EVfxParameterType::kColor,
        EVfxParameterType::kVector, EVfxParameterType::kVector, EVfxParameterType::kFloat, EVfxParameterType::kBool};
    for (u32 index = 0; index < 7; ++index)
    {
        VfxParameterDesc param;
        param._name = "Parameter" + std::to_string(index);
        param._type = param._default_value._type = types[index];
        param._minimum = 0.0f;
        param._maximum = types[index] == EVfxParameterType::kBool ? 1.0f : 8.0f;
        param._default_value._value = (types[index] == EVfxParameterType::kVector) ? Vector4f(0.0f) : Vector4f(1.0f);
        param._bindings.push_back({desc._emitters.front()._id, targets[index]});
        desc._parameters.push_back(std::move(param));
    }
    VfxGpuTimeline params(desc, config);
    String error;
    CHECK(params.Play() && params.Pause());
    for (u32 index = 0; index < 7; ++index)
    {
        VfxParameterValue value;
        value._type = types[index];
        value._value = index == 2 ? Vector4f(.25f, .5f, .75f, .5f) : Vector4f(2.0f, 3.0f, 4.0f, 0.0f);
        value._bool_value = false;
        CHECK(params.SetParameter(desc._parameters[index]._id, value, error));
    }
    CHECK(params.Advance(0.0f, identity) && Near(params.Parameters(0)._size, 1.0f));
    Vector<VfxParameterRuntimeValue> parameter_values;
    params.CopyParameterValues(parameter_values);
    CHECK(parameter_values.size() == 7 && parameter_values[0]._has_pending);
    CHECK(params.Resume() && params.Advance(0.0f, identity) && params.Consume(0).empty()); // disabled emission suppresses zero burst.
    const auto &modifiers = params.Parameters(0);
    CHECK(Near(modifiers._emission_rate, 2.0f) && Near(modifiers._size, 2.0f) && Near(modifiers._intensity, 2.0f));
    CHECK(Near(modifiers._color.z, .75f) && Near(modifiers._color.w, .5f) && !modifiers._emission_enabled);
    CHECK(Near(modifiers._birth_velocity.y, 3.0f) && Near(modifiers._acceleration.z, 4.0f));
    CHECK(params.ClearParameter(desc._parameters[6]._id, error));
    CHECK(params.Advance(0.0f, identity) && !params.Parameters(0)._emission_enabled);
    CHECK(params.Advance(config._fixed_step, identity));
    plans = params.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._parameters._emission_enabled && plans[0]._requested == 2);
    CHECK(Near(plans[0]._parameters._size, 2.0f) && Near(plans[0]._parameters._acceleration.z, 4.0f));
    params.CopyParameterValues(parameter_values);
    CHECK(!parameter_values[6]._has_pending && !parameter_values[6]._overridden);
    CHECK(parameter_values[0]._overridden && !parameter_values[0]._has_pending);
    VfxParameterValue wrong_type;
    wrong_type._type = EVfxParameterType::kBool;
    CHECK(!params.SetParameter(desc._parameters[0]._id, wrong_type, error));
    const auto earlier = plans[0]._parameters;
    CHECK(params.ClearParameter(desc._parameters[0]._id, error));
    CHECK(params.Advance(config._fixed_step, identity));
    plans = params.Consume(0);
    CHECK(plans.size() == 1 && plans[0]._requested == 1 && Near(earlier._emission_rate, 2.0f));

    // Pending queues are bounded even without a render owner to consume them.
    VfxGpuTimeline blocked(desc, config);
    CHECK(blocked.Play());
    u32 advanced = 0;
    while (blocked.Advance(config._fixed_step, identity))
        ++advanced;
    CHECK(advanced > 0 && blocked.PendingTickCount() <= VfxGpuTimeline::kMaxPendingTicks);
    CHECK(!blocked.Consume(0).empty() && blocked.Advance(config._fixed_step, identity));
    std::printf("VfxGpuPlannerSmoke PASS checks=%u (device-neutral planning only; no simulated GPU particle counts)\n", checks);
    return 0;
}
