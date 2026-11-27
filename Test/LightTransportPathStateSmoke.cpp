#include "Render/LightTransport/TransportMath.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace Ailu::Render::LightTransport
{
    struct LtPathHit;
    struct LtPathScatterStep;
    struct PathStateFixture
    {
        uint _scenario = 0u;
        uint _trace_count = 0u;
        uint _scatter_count = 0u;
        uint _accepted_count = 0u;
        uint _offset_count = 0u;
        float _observed_previous_pdf = 0.0f;
        bool _observed_previous_sample = false;
    };
    LtPathHit FixtureTrace(PathStateFixture &context, float3 origin, float3 direction);
    LtPathScatterStep FixtureScatter(PathStateFixture &context, const LtPathHit &hit, float3 outgoing, uint depth, RandomState &rng);
    float3 FixtureMiss(PathStateFixture &context, float3 direction, float previous_pdf, bool previous_sample);
    float3 FixtureOffset(PathStateFixture &context, const LtPathHit &hit, float3 direction);
    void FixtureAccepted(PathStateFixture &context, const LtPathHit &hit, uint depth);
}

#define LT_PATH_CONTEXT_PARAMETER PathStateFixture &context
#define LT_PATH_CONTEXT context
#define LT_PATH_RNG_TYPE RandomState
#define LT_PATH_SAMPLE_UNIT(rng) 0.5f
#define LT_PATH_TRACE_CLOSEST(ctx, origin, direction) FixtureTrace(ctx, origin, direction)
#define LT_PATH_EVALUATE_SCATTER(ctx, hit, outgoing, depth, rng) FixtureScatter(ctx, hit, outgoing, depth, rng)
#define LT_PATH_MISS_CONTRIBUTION(ctx, throughput, direction, pdf, previous) ((throughput) * FixtureMiss(ctx, direction, pdf, previous))
#define LT_PATH_OFFSET_ORIGIN(ctx, hit, direction) FixtureOffset(ctx, hit, direction)
#define LT_PATH_ACCEPTED_SURFACE(ctx, hit, depth) FixtureAccepted(ctx, hit, depth)
#define LT_PATH_CAPTURE_GUIDES 1
#include "Res/Shaders/hlsl/light_transport/path_integrator.hlsli"
#undef LT_PATH_CAPTURE_GUIDES
#undef LT_PATH_CONTEXT_PARAMETER
#undef LT_PATH_CONTEXT
#undef LT_PATH_RNG_TYPE
#undef LT_PATH_SAMPLE_UNIT
#undef LT_PATH_TRACE_CLOSEST
#undef LT_PATH_EVALUATE_SCATTER
#undef LT_PATH_MISS_CONTRIBUTION
#undef LT_PATH_OFFSET_ORIGIN
#undef LT_PATH_ACCEPTED_SURFACE

namespace Ailu::Render::LightTransport
{
    LtPathHit FixtureTrace(PathStateFixture &context, float3, float3)
    {
        ++context._trace_count;
        LtPathHit hit{};
        hit._distance = 1.0f;
        hit._opacity = 1.0f;
        hit._geometric_normal = float3(0.0f, 0.0f, -1.0f);
        hit._shading_normal = float3(0.0f, 0.0f, -2.0f);
        hit._albedo = float3(2.0f, 0.5f, -1.0f);
        if (context._scenario == 0u || (context._scenario == 2u && context._trace_count > 1u) ||
            (context._scenario == 3u && context._trace_count > 1u) || (context._scenario == 5u && context._trace_count > 2u))
        {
            hit._kind = kLtPathMiss;
            return hit;
        }
        hit._kind = kLtPathSurface;
        hit._emission = float3(1.0f, 1.0f, 1.0f);
        if (context._scenario == 2u || (context._scenario == 5u && context._trace_count == 2u))
            hit._opacity = 0.0f;
        if (context._scenario == 3u || context._scenario == 5u)
            hit._emission = float3(0.0f, 0.0f, 0.0f);
        return hit;
    }

    LtPathScatterStep FixtureScatter(PathStateFixture &context, const LtPathHit &, float3, uint, RandomState &)
    {
        ++context._scatter_count;
        LtPathScatterStep step{};
        step._valid = context._scenario != 4u;
        step._ray_direction = float3(0.0f, 0.0f, 1.0f);
        step._throughput_weight = float3(0.5f, 0.5f, 0.5f);
        step._direct_lighting = float3(2.0f, 2.0f, 2.0f);
        step._bsdf_pdf = 0.25f;
        step._carry_mis = true;
        if (context._scenario == 3u || context._scenario == 5u)
        {
            step._throughput_weight = float3(1.0f, 1.0f, 1.0f);
            step._direct_lighting = float3(0.0f, 0.0f, 0.0f);
        }
        if (context._scenario == 3u)
        {
            step._is_transmission = true;
            step._next_medium_sigma_a = float3(std::log(2.0f), std::log(2.0f), std::log(2.0f));
        }
        return step;
    }

    float3 FixtureMiss(PathStateFixture &context, float3, float previous_pdf, bool previous_sample)
    {
        context._observed_previous_pdf = previous_pdf;
        context._observed_previous_sample = previous_sample;
        return float3(2.0f, 3.0f, 4.0f);
    }

    float3 FixtureOffset(PathStateFixture &context, const LtPathHit &, float3)
    {
        ++context._offset_count;
        return float3(0.0f, 0.0f, 0.0f);
    }

    void FixtureAccepted(PathStateFixture &context, const LtPathHit &, uint) { ++context._accepted_count; }
}

int main()
{
    using namespace Ailu::Render::LightTransport;
    uint checks = 0u;
    auto require = [&](bool condition, const char *description)
    {
        ++checks;
        if (!condition) throw std::runtime_error(description);
    };
    try
    {
        RandomState rng{};
        PathStateFixture fixture;
        auto result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 2u, rng);
        require(result._radiance.x == 2.0f && result._radiance.y == 3.0f && result._scatter_count == 0u, "primary miss");
        require(result._first_hit_coverage == 0.0f, "miss has no guide coverage");
        fixture = {}; fixture._scenario = 1u;
        result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 2u, rng);
        require(result._radiance.x == 4.75f, "terminal emission survives exhausted depth");
        require(fixture._trace_count == 3u && fixture._scatter_count == 2u, "terminal does not sample BSDF or NEE");
        require(result._scatter_count == 2u && fixture._accepted_count == 3u, "scatter and segment counts differ");
        require(result._first_hit_albedo.x == 1.0f && result._first_hit_albedo.z == 0.0f, "guide albedo clamps");
        require(result._first_hit_normal.z == -1.0f && result._first_hit_coverage == 1.0f, "unit incident-facing guide normal");
        fixture = {}; fixture._scenario = 2u;
        result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 0u, rng);
        require(result._radiance.x == 2.0f && fixture._trace_count == 2u && fixture._offset_count == 1u, "coverage null preserves depth");
        require(fixture._accepted_count == 0u && fixture._scatter_count == 0u && result._first_hit_coverage == 0.0f,
                "rejected coverage has no emission or guides");
        fixture = {}; fixture._scenario = 3u;
        result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 1u, rng);
        require(std::abs(result._radiance.x - 1.0f) < 1e-6f && std::abs(result._radiance.z - 2.0f) < 1e-6f, "terminal segment medium absorption");
        fixture = {}; fixture._scenario = 4u;
        result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 2u, rng);
        require(result._radiance.x == 3.0f && result._scatter_count == 0u, "invalid bounce retains direct lighting");
        fixture = {}; fixture._scenario = 5u;
        result = IntegratePath(fixture, float3::kZero, float3(0.0f, 0.0f, 1.0f), 1u, rng);
        require(fixture._trace_count == 3u && fixture._scatter_count == 1u, "null segment consumes no scatter budget");
        require(fixture._observed_previous_sample && fixture._observed_previous_pdf == 0.25f, "null segment retains prior MIS state");
        float3 throughput(0.25f, 0.25f, 0.25f);
        require(LtPathApplyRussianRoulette(2u, rng, throughput) && throughput.x == 0.25f, "roulette starts after depth two");
        require(!LtPathApplyRussianRoulette(3u, rng, throughput), "roulette terminates rejected path");
        throughput = float3(0.75f, 0.75f, 0.75f);
        require(LtPathApplyRussianRoulette(3u, rng, throughput) && throughput.x == 1.0f, "roulette compensates surviving throughput");
        std::cout << "LightTransportPathStateSmoke PASS: " << checks << " checks\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportPathStateSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
