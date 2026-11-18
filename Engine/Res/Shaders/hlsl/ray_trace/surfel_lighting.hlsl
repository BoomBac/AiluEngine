#pragma kernel SurfelLightingSchedulePrepareCS
#pragma kernel SurfelLightingScheduleCS
#pragma kernel SurfelLightingUpdateCS
#pragma kernel SurfelLightingSnapshotCS
#pragma kernel SurfelLightingComposeCS
#pragma kernel SurfelLightingResetCS
#pragma kernel SurfelLightingInvalidateCS
#pragma multi_compile SurfelLightingUpdateCS _ AL_RAY_QUERY_DXR_INLINE
#pragma multi_compile SurfelLightingUpdateCS _ AL_SURFEL_TWO_BOUNCE

#include "../common.hlsli"
#include "../surfel_common.hlsli"
#include "ray_surface.hlsli"
StructuredBuffer<MaterialData> g_material_buffer;
#include "gi_ray_lighting.hlsli"
#include "sampling.hlsli"
#include "path_tracer_environment.hlsli"

StructuredBuffer<SurfelData> _SurfelPool;
StructuredBuffer<uint> _SurfelStateRead;
StructuredBuffer<uint> _ActiveSurfelIndices;
RWStructuredBuffer<SurfelLightingData> _SurfelLighting;
RWStructuredBuffer<uint> _SurfelFrameState;
RWStructuredBuffer<uint> _LightingSchedule;
RWStructuredBuffer<uint> _LightingScheduleState;
RWStructuredBuffer<SurfelHitCandidate> _SurfelHitCandidates;
StructuredBuffer<SurfelOwnerData> _SurfelOwners;
StructuredBuffer<uint2> _SurfelPrimitiveOwners;

StructuredBuffer<SurfelLightingData> _SurfelFirstSnapshotRead;
StructuredBuffer<SurfelData> _SurfelGeometrySnapshotRead;
RWStructuredBuffer<SurfelLightingData> _SurfelFirstSnapshotWrite;
RWStructuredBuffer<SurfelData> _SurfelGeometrySnapshotWrite;
RWStructuredBuffer<SurfelSecondLightingData> _SurfelSecondLightingWrite;
StructuredBuffer<SurfelSecondLightingData> _SurfelSecondLightingRead;
RWStructuredBuffer<SurfelLightingData> _SurfelCombinedLighting;
StructuredBuffer<uint2> _SurfelQueryGridCells;
StructuredBuffer<uint> _SurfelQueryGridIndices;

CBUFFER_START(SurfelLightingCB)
    uint _SurfelFrameIndex;
    uint _LightingSchedulePadding;
    uint _LightingUpdateBudget;
    uint _RaysPerSurfel;
    uint _LightingMaxSurfelCount;
    float _LightingMaxRayDistance;
    uint _UnifiedLightCount;
    uint _SurfelTimeTick;
    float _SurfelDeltaSeconds;
    uint _SurfelViewCount;
    uint _SurfelOwnerCount;
    uint _SurfelPrimitiveCount;
    uint _GenerateHitCandidates;
    uint _SecondLightingReset;
    uint _VisibilityLeafCount;
    uint _SurfelGridResolution;
    uint _SurfelCascadeCount;
    float _SurfelBaseCellSize;
    float4 _SurfelGridCenter;
    float4x4 _SurfelViewVP[4];
    uint _LightingDomainGlobal;
    uint _LightingDomainCount;
    uint2 _LightingDomainPadding;
    float4 _LightingDomainMin[16];
    float4 _LightingDomainMax[16];
CBUFFER_END

#if defined(AL_SURFEL_TWO_BOUNCE)
#include "../surfel_visibility.hlsli"
#include "../surfel_visibility_bounds.hlsli"
#define _SurfelPool _SurfelGeometrySnapshotRead
#define _SurfelLighting _SurfelFirstSnapshotRead
#define _SurfelState _SurfelStateRead
#define _SurfelMaxCount _LightingMaxSurfelCount
#define _SurfelQueryEnabled 1u
#define _SurfelQueryDebugEnabled 0u
#define _SurfelQueryDebugCounters _SurfelFrameState
#include "../surfel_query.hlsli"
#undef _SurfelPool
#undef _SurfelLighting
#undef _SurfelState
#undef _SurfelMaxCount
#undef _SurfelQueryEnabled
#undef _SurfelQueryDebugEnabled
#undef _SurfelQueryDebugCounters
groupshared float3 s_second_irradiance[8];
#endif

[numthreads(256, 1, 1)]
void SurfelLightingSnapshotCS(uint3 id : SV_DispatchThreadID)
{
    const uint index = id.x;
    if (index >= _LightingMaxSurfelCount) return;
    const SurfelData current = _SurfelPool[index];
    const SurfelData previous = _SurfelGeometrySnapshotWrite[index];
    SurfelLightingData first = _SurfelLighting[index];
    const bool same_anchor = current._object_id == previous._object_id && current._owner_generation == previous._owner_generation &&
        current._owner_transform_revision == previous._owner_transform_revision && current._transition_tick == previous._transition_tick &&
        all(current._local_position == previous._local_position) && all(current._position == previous._position) &&
        all(current._normal == previous._normal);
    if (_SecondLightingReset != 0u || !same_anchor || first._history_count == 0u || (current._flags & kSurfelValid) == 0u)
        _SurfelSecondLightingWrite[index] = (SurfelSecondLightingData)0;
    // Donor seeds and an affected old field are not new first-order measurements.
    if (first._history_count == 0u || _SecondLightingReset != 0u) first._flags = 0u;
    _SurfelGeometrySnapshotWrite[index] = current;
    _SurfelFirstSnapshotWrite[index] = first;
}

[numthreads(256, 1, 1)]
void SurfelLightingComposeCS(uint3 id : SV_DispatchThreadID)
{
    const uint index = id.x;
    if (index >= _LightingMaxSurfelCount) return;
    SurfelLightingData combined = _SurfelLighting[index];
    const float3 second = _SurfelSecondLightingRead[index]._irradiance;
    // The NEE control variate is signed. Clamp the total, not E2 alone, to avoid a positive bias from noisy cancellation.
    combined._irradiance = max(combined._irradiance + (all(isfinite(second)) ? second : 0.0f.xxx), 0.0f.xxx);
    _SurfelCombinedLighting[index] = combined;
}

groupshared float3 s_irradiance[8];

float3 EvaluateSurfelSkyReflection(TraceSurface surface, MaterialData material, uint surfel_index, uint sample_cursor, uint sample_epoch,
                                  float hit_distance)
{
    if (g_EnvironmentEnabled <= 0.0f || g_EnvironmentIntensity <= 0.0f)
        return 0.0f.xxx;

    const float3 diffuse_albedo = GIReadMaterialAlbedo(material, surface._uv) *
                                 (1.0f - GIReadMaterialMetallic(material, surface._uv));
    if (!any(diffuse_albedo > 0.0f.xxx))
        return 0.0f.xxx;

    RandomCtx random_ctx = (RandomCtx)0;
    InitSeed(random_ctx, uint2(surfel_index ^ 0x68bc21ebu, sample_cursor), sample_epoch);
    const float3 direction = sample_cosine_hemisphere(surface._shading_normal, rand(random_ctx), rand(random_ctx));
    TraceRayDesc ray = (TraceRayDesc)0;
    ray._origin = OffsetRayOrigin(surface._world_position, surface._geometric_normal, direction, hit_distance);
    ray._direction = direction;
    ray._t_min = 0.001f;
    ray._t_max = max(_LightingMaxRayDistance, 0.001f);
    ray._mask = 0xffu;
    // Cosine sampling cancels the Lambert cosine / PI factor. This is reflected sky, not direct IBL.
    return TraceAny(ray) ? 0.0f.xxx : diffuse_albedo * EvaluateEnvironmentRadiance(direction);
}

float HashToUnit(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    value ^= value >> 16u;
    return (float)(value & 0x00ffffffu) / 16777216.0f;
}

[numthreads(256, 1, 1)]
void SurfelLightingResetCS(uint3 thread_id : SV_DispatchThreadID)
{
    if (thread_id.x < _LightingMaxSurfelCount)
        _SurfelLighting[thread_id.x] = (SurfelLightingData)0;
}

[numthreads(256, 1, 1)]
void SurfelLightingInvalidateCS(uint3 thread_id : SV_DispatchThreadID)
{
    const uint index = thread_id.x;
    if (index >= _LightingMaxSurfelCount) return;
    const SurfelData surfel = _SurfelPool[index];
    if ((surfel._flags & kSurfelValid) == 0u) return;
    SurfelLightingData lighting = _SurfelLighting[index];
    const uint previous_history_count = lighting._history_count;
    bool affected = _LightingDomainGlobal != 0u;
    // Origin bias extends the traced reach slightly beyond the stored anchor.
    const float bias = max(0.001f, surfel._radius * 0.02f);
    for (uint i = 0u; i < _LightingDomainCount && !affected; ++i)
        affected = all(surfel._position >= _LightingDomainMin[i].xyz - bias) &&
                   all(surfel._position <= _LightingDomainMax[i].xyz + bias);
    if (affected)
    {
        lighting._flags = (lighting._flags | kSurfelLightingResponsive | kSurfelLightingUrgent) & ~kSurfelLightingInherited;
        lighting._history_count = min(lighting._history_count, 64u);
        _SurfelLighting[index] = lighting;
    }
    InterlockedAdd(_SurfelFrameState[affected ? 14u : 15u], 1u);
    InterlockedMax(_SurfelFrameState[16u], _SurfelFrameIndex - lighting._last_update_frame);
    if (lighting._sample_count > 0u) InterlockedAdd(_SurfelFrameState[17u], 1u);
    if (previous_history_count > 0u)
    {
        // Fixed-point per-point retention: 1024 * maximum pool capacity still fits uint32.
        const uint retained = (uint)(1024.0f * saturate((float)lighting._history_count / (float)previous_history_count));
        InterlockedAdd(_SurfelFrameState[18u], retained);
        InterlockedAdd(_SurfelFrameState[19u], 1u);
    }
}

// State: priority counts [0..2], current background start [3], next start [4], update sequence [5].
// The background reservation cannot be displaced by an arbitrarily long urgent queue.
uint SurfelBackgroundBudget(uint count)
{
    return _LightingUpdateBudget >= count ? count : max(1u, (_LightingUpdateBudget + 1u) / 2u);
}

bool SurfelLightingEligible(SurfelData surfel)
{
    return (surfel._flags & (kSurfelValid | kSurfelRetiring)) == kSurfelValid && surfel._radius > 0.0f &&
           dot(surfel._normal, surfel._normal) > 1e-8f;
}

[numthreads(1, 1, 1)]
void SurfelLightingSchedulePrepareCS(uint3 thread_id : SV_DispatchThreadID)
{
    const uint count = _SurfelStateRead[kSurfelStateActiveListCount];
    const uint start = count > 0u ? _LightingScheduleState[4] % count : 0u;
    const uint background = SurfelBackgroundBudget(count);
    _LightingScheduleState[0] = _LightingScheduleState[1] = _LightingScheduleState[2] = 0u;
    _LightingScheduleState[3] = start;
    _LightingScheduleState[4] = count > 0u ? (start + background) % count : 0u;
    _LightingScheduleState[5] += 1u;
    for (uint i = 20u; i < 64u; ++i) _SurfelFrameState[i] = 0u;
    _SurfelFrameState[27] = _LightingScheduleState[5];
    _SurfelFrameState[28] = background;
    _SurfelFrameState[29] = count;
}

[numthreads(256, 1, 1)]
void SurfelLightingScheduleCS(uint3 thread_id : SV_DispatchThreadID)
{
    const uint count = _SurfelStateRead[kSurfelStateActiveListCount];
    const uint lane = thread_id.x;
    if (lane >= count) return;
    const uint slot = (_LightingScheduleState[3] + lane) % count;
    const uint index = _ActiveSurfelIndices[slot];
    const SurfelData surfel = _SurfelPool[index];
    if (!SurfelLightingEligible(surfel)) return;
    SurfelLightingData lighting = _SurfelLighting[index];
    if ((lighting._flags & kSurfelLightingScheduled) == 0u)
    {
        lighting._last_update_sequence = _LightingScheduleState[5] - 1u;
        lighting._last_update_tick = _SurfelTimeTick;
        lighting._flags |= kSurfelLightingScheduled;
        _SurfelLighting[index] = lighting;
    }
    const uint age = _LightingScheduleState[5] - lighting._last_update_sequence;
    InterlockedAdd(_SurfelFrameState[20], 1u);
    InterlockedMax(_SurfelFrameState[21], age);
    InterlockedMax(_SurfelFrameState[22], _SurfelTimeTick - lighting._last_update_tick);
    const uint bin = age > 0u ? min(31u, (uint)firstbithigh(age)) : 0u;
    InterlockedAdd(_SurfelFrameState[32u + bin], 1u);
    if (lane < SurfelBackgroundBudget(count)) return;
    bool visible = false;
    for (uint view = 0u; view < _SurfelViewCount && !visible; ++view)
    {
        const float4 clip = mul(_SurfelViewVP[view], float4(surfel._position, 1.0f));
        visible = clip.w > 0.0f && all(abs(clip.xy) <= clip.w) && clip.z >= 0.0f && clip.z <= clip.w;
    }
    const bool urgent = lighting._sample_count == 0u || (lighting._flags & kSurfelLightingUrgent) != 0u;
    const uint bucket = urgent ? 0u : (visible && lighting._relative_error > 0.05f ? 1u : 2u);
    uint offset;
    InterlockedAdd(_LightingScheduleState[bucket], 1u, offset);
    // Each active index appends once; each bucket is bounded by pool capacity.
    _LightingSchedule[bucket * _LightingMaxSurfelCount + offset] = index;
}

[numthreads(8, 1, 1)]
void SurfelLightingUpdateCS(uint3 group_id : SV_GroupID, uint3 group_thread_id : SV_GroupThreadID)
{
    const uint ray_index = group_thread_id.x;
    const uint local_index = group_id.x;
    const uint active_count = _SurfelStateRead[kSurfelStateActiveListCount];
    if (ray_index == 0u && _GenerateHitCandidates != 0u) _SurfelHitCandidates[local_index] = (SurfelHitCandidate)0;
    if (local_index == 0u && ray_index == 0u)
    {
        _SurfelFrameState[8u] = min(active_count, _LightingUpdateBudget);
        _SurfelFrameState[9u] = active_count;
        _SurfelFrameState[10u] = _SurfelStateRead[0u];
        _SurfelFrameState[11u] = _SurfelStateRead[1u];
        _SurfelFrameState[12u] = _SurfelStateRead[2u];
        _SurfelFrameState[13u] = _SurfelStateRead[3u];
    }
    if (active_count == 0u || local_index >= _LightingUpdateBudget || local_index >= active_count)
        return;

    const uint background = SurfelBackgroundBudget(active_count);
    uint surfel_index;
    if (local_index < background)
        surfel_index = _ActiveSurfelIndices[(_LightingScheduleState[3] + local_index) % active_count];
    else
    {
        uint offset = local_index - background;
        uint bucket = 0u;
        while (bucket < 3u && offset >= _LightingScheduleState[bucket])
        {
            offset -= _LightingScheduleState[bucket];
            ++bucket;
        }
        if (bucket == 3u) return;
        surfel_index = _LightingSchedule[bucket * _LightingMaxSurfelCount + offset];
    }
    const SurfelData surfel = _SurfelPool[surfel_index];
    SurfelLightingData old_data = _SurfelLighting[surfel_index];
    if ((surfel._flags & kSurfelValid) == 0u || surfel._radius <= 0.0f)
    {
        if (ray_index == 0u)
            InterlockedAdd(_SurfelFrameState[7u], 1u);
        return;
    }

    if ((surfel._flags & kSurfelRetiring) != 0u)
        return;

    const float normal_length_sq = dot(surfel._normal, surfel._normal);
    if (normal_length_sq <= 1e-8f)
    {
        if (ray_index == 0u)
            InterlockedAdd(_SurfelFrameState[7u], 1u);
        return;
    }

    const uint rays_per_surfel = clamp(_RaysPerSurfel, 1u, 8u);
    float3 irradiance_sample = 0.0f.xxx;
#if defined(AL_SURFEL_TWO_BOUNCE)
    float3 second_sample = 0.0f.xxx;
#endif
    if (ray_index < rays_per_surfel)
    {
        const uint sequence_cursor = old_data._sequence_cursor;
        const uint sample_cursor = sequence_cursor + ray_index;
        const uint sample_epoch = old_data._sequence_epoch + (sample_cursor < sequence_cursor ? 1u : 0u);
        const uint scramble_key = surfel_index ^ (sample_cursor >> 20u) ^ (sample_epoch * 0x85ebca6bu);
        const float2 scramble = float2(HashToUnit(scramble_key), HashToUnit(scramble_key ^ 0x9e3779b9u));
        // R2-style progressive sequence: samples stay ordered across lighting updates.
        const float2 sequence = float2(0.7548776662f, 0.569840296f) *
                                (float)(sample_cursor & 0x000fffffu);
        const float2 xi = frac(sequence + scramble);
        const float3 normal = normalize(surfel._normal);
        const float3 ray_direction = sample_cosine_hemisphere(normal, xi.x, xi.y);
        const float origin_bias = max(0.001f, surfel._radius * 0.02f);

        TraceRayDesc ray;
        ray._origin = surfel._position + normal * origin_bias;
        ray._direction = ray_direction;
        ray._t_min = 0.001f;
        ray._t_max = max(_LightingMaxRayDistance, 0.001f);
        ray._mask = 0xffu;

        // Direct environment illumination is owned by IBL. Surfel stores only light arriving from surfaces.
        float3 incoming_radiance = 0.0f.xxx;
        TraceHit hit;
        if (TraceClosest(ray, hit))
        {
            const float hit_distance = min(max(hit._t, 0.0f), ray._t_max);
            if (hit._front_face == 0u)
            {
                incoming_radiance = 0.0f.xxx;
            }
            else
            {
                TraceSurface surface;
                if (LoadTraceSurface(hit, surface))
                {
                    if (ray_index == 0u && _GenerateHitCandidates != 0u && surface._primitive_index < _SurfelPrimitiveCount)
                    {
                        const uint2 identity = _SurfelPrimitiveOwners[surface._primitive_index];
                        if (identity.x > 0u && identity.x < _SurfelOwnerCount)
                        {
                            const SurfelOwnerData owner = _SurfelOwners[identity.x];
                            if (owner._valid != 0u && owner._generation == identity.y)
                            {
                                SurfelHitCandidate candidate;
                                candidate._local_position = mul(owner._world_to_local, float4(surface._world_position, 1.0f)).xyz;
                                candidate._local_normal = normalize(mul(surface._shading_normal, (float3x3)owner._local_to_world));
                                candidate._owner_index = identity.x;
                                candidate._owner_generation = identity.y;
                                _SurfelHitCandidates[local_index] = candidate;
                            }
                        }
                    }
                    const MaterialData material = g_material_buffer[surface._material_index];
#if defined(AL_SURFEL_TWO_BOUNCE)
                    float3 emissive_direct;
                    incoming_radiance = GIEvaluateHitRadianceWithEmissiveDirect(surface, material, surfel_index, sample_cursor, sample_epoch,
                                                                              _UnifiedLightCount, hit_distance, emissive_direct);
                    float3 first_irradiance;
                    if (SampleSurfelIrradianceWithSupport(surface._world_position, surface._shading_normal, 1.0f, 1.5f, first_irradiance))
                    {
                        const float3 diffuse_albedo = saturate(GIReadMaterialAlbedo(material, surface._uv)) *
                            (1.0f - GIReadMaterialMetallic(material, surface._uv));
                        // Lambert / PI and the outer cosine PDF cancel. Only E1 is sampled, never the combined field.
                        // Mesh emission already participates in the direct-light estimator at this hit. Remove that same
                        // sampled NEE term before adding the E1 field, using its original sample/PDF without another shadow ray.
                        second_sample = diffuse_albedo * max(first_irradiance, 0.0f.xxx) - emissive_direct * PI;
                    }
#else
                    incoming_radiance = GIEvaluateHitRadiance(surface, material, surfel_index, sample_cursor, sample_epoch,
                                                            _UnifiedLightCount, hit_distance);
#endif
                    incoming_radiance += EvaluateSurfelSkyReflection(surface, material, surfel_index, sample_cursor, sample_epoch,
                                                                    hit_distance);
                }
            }
        }
        irradiance_sample = incoming_radiance * PI;
    }

    s_irradiance[ray_index] = irradiance_sample;
#if defined(AL_SURFEL_TWO_BOUNCE)
    s_second_irradiance[ray_index] = all(isfinite(second_sample)) ? second_sample : 0.0f.xxx;
#endif
    GroupMemoryBarrierWithGroupSync();

    if (ray_index == 0u)
    {
        float3 irradiance_sum = 0.0f.xxx;
        [unroll]
        for (uint i = 0u; i < 8u; ++i)
            irradiance_sum += s_irradiance[i];

        const float3 new_irradiance = irradiance_sum / (float)rays_per_surfel;
        // An inherited estimate is not a traced sample and must not bias the running mean.
        const bool history_valid = old_data._history_count > 0u;
        const bool responsive = (old_data._flags & kSurfelLightingResponsive) != 0u;
        const uint history_samples = responsive ? min(old_data._history_count, 64u - rays_per_surfel) : old_data._history_count;
        const uint history_count = min(history_samples, 0xffffffffu - rays_per_surfel) + rays_per_surfel;
        const uint sample_count = min(old_data._sample_count, 0xffffffffu - rays_per_surfel) + rays_per_surfel;
        const float elapsed = old_data._sample_count > 0u
            ? min(SurfelElapsedSeconds(_SurfelTimeTick, old_data._last_update_tick), 1.0f) : _SurfelDeltaSeconds;
        const float sample_weight = responsive && history_valid
            ? 1.0f - pow(15.0f / 16.0f, 60.0f * elapsed) : (float)rays_per_surfel / (float)history_count;
        old_data._history_count = history_count;
        const uint previous_cursor = old_data._sequence_cursor;
        old_data._sequence_cursor += rays_per_surfel;
        if (old_data._sequence_cursor < previous_cursor) ++old_data._sequence_epoch;
        const float3 sampled_irradiance = history_valid
            ? old_data._sampled_irradiance + (new_irradiance - old_data._sampled_irradiance) * sample_weight
            : new_irradiance;

        old_data._relative_error = length(sampled_irradiance - old_data._sampled_irradiance) / max(length(sampled_irradiance), 0.001f);
        old_data._sampled_irradiance = max(sampled_irradiance, 0.0f.xxx);
        const float3 irradiance = (old_data._flags & kSurfelLightingInherited) != 0u
            ? lerp(old_data._inherited_irradiance, old_data._sampled_irradiance,
                   SurfelLightingMaturity(sample_count))
            : old_data._sampled_irradiance;
        // Static history is an unbiased mean; affected history is a bounded exponential estimator. A short display filter
        // suppresses individual low-SPP update jumps without feeding filtered values back into sampling.
        const bool output_valid = (old_data._flags & kSurfelLightingValid) != 0u;
        old_data._irradiance = max(output_valid ? lerp(old_data._irradiance, irradiance, 1.0f - pow(0.75f, 60.0f * elapsed)) : irradiance, 0.0f.xxx);
        old_data._history_weight = 1.0f - sample_weight;
        old_data._last_update_frame = _SurfelFrameIndex;
        old_data._last_update_tick = _SurfelTimeTick;
        old_data._last_update_sequence = _LightingScheduleState[5];
        old_data._flags &= ~kSurfelLightingUrgent;
        old_data._sample_count = sample_count;
        old_data._flags |= kSurfelLightingValid;
#if defined(AL_SURFEL_TWO_BOUNCE)
        float3 second_sum = 0.0f.xxx;
        [unroll] for (uint second_index = 0u; second_index < 8u; ++second_index) second_sum += s_second_irradiance[second_index];
        SurfelSecondLightingData second = _SurfelSecondLightingWrite[surfel_index];
        const float second_elapsed = second._history_count > 0u
            ? min(SurfelElapsedSeconds(_SurfelTimeTick, second._last_update_tick), 1.0f) : _SurfelDeltaSeconds;
        // E1 keeps changing while it converges. E2 therefore always uses bounded, elapsed-time history.
        const float second_weight = second._history_count > 0u ? 1.0f - pow(15.0f / 16.0f, 60.0f * second_elapsed) : 1.0f;
        second._sampled_irradiance = lerp(second._sampled_irradiance, second_sum / (float)rays_per_surfel, second_weight);
        second._irradiance = second._history_count > 0u
            ? lerp(second._irradiance, second._sampled_irradiance, 1.0f - pow(0.75f, 60.0f * second_elapsed))
            : second._sampled_irradiance;
        second._history_count = min(second._history_count + rays_per_surfel, 64u);
        second._last_update_tick = _SurfelTimeTick;
        _SurfelSecondLightingWrite[surfel_index] = second;
#endif
        _SurfelLighting[surfel_index] = old_data;
        InterlockedAdd(_SurfelFrameState[6u], 1u);
        InterlockedAdd(_SurfelFrameState[26u], rays_per_surfel);
    }
}
