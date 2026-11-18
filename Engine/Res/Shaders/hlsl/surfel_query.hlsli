#ifndef AIL_SURFEL_QUERY_HLSLI
#define AIL_SURFEL_QUERY_HLSLI

float4 SurfelGetGridInfo(uint level)
{
    return SurfelComputeGridInfo(_SurfelGridCenter.xyz, level, _SurfelGridResolution, _SurfelBaseCellSize);
}

uint SurfelGetCellIndex(uint level, int3 cell)
{
    const uint resolution = _SurfelGridResolution;
    return ((level * resolution + (uint)cell.z) * resolution + (uint)cell.y) * resolution + (uint)cell.x;
}

struct SurfelFieldSamples
{
    float3 _irradiance;
    float3 _irradiance_sq;
    float _weight;
    float _weight_sq;
    float2 _offset;
    float3 _second_moment;
    float3 _offset_irradiance_x;
    float3 _offset_irradiance_y;
    uint _guide_indices[8];
    float _guide_weights[8];
    uint _guide_visibility[8];
    uint _guide_count;
    uint _select_guides;
    uint _reference_valid;
    float3 _reference;
    float _reference_confidence;
    float _reference_weight;
    float _reference_weight_sq;
    float _reference_history;
    float _field_weight;
    float _field_history;
    float _maturity_confidence;
};

SurfelFieldSamples EmptySurfelFieldSamples()
{
    return (SurfelFieldSamples)0;
}

float3 ReconstructSurfelIrradiance(SurfelFieldSamples samples)
{
    const float inverse_weight = rcp(max(samples._weight, 1e-12f));
    const float3 mean_irradiance = samples._irradiance * inverse_weight;
    const float2 mean_offset = samples._offset * inverse_weight;
    const float3 covariance = samples._second_moment * inverse_weight -
                              float3(mean_offset.x * mean_offset.x, mean_offset.x * mean_offset.y, mean_offset.y * mean_offset.y);
    const float determinant = max(covariance.x * covariance.z - covariance.y * covariance.y, 0.0f);
    const float trace = max(covariance.x + covariance.z, 0.0f);
    const float effective_count = samples._weight * samples._weight / max(samples._weight_sq, 1e-12f);
    // A local constant estimate follows the sample centroid as placement changes. Fit a tangent-plane
    // gradient and evaluate it at the receiver instead, without widening the reconstruction footprint.
    const float2 centroid_coefficients = float2(covariance.z * mean_offset.x - covariance.y * mean_offset.y,
                                                covariance.x * mean_offset.y - covariance.y * mean_offset.x) / max(determinant, 1e-8f);
    const float3 covariance_x = samples._offset_irradiance_x * inverse_weight - mean_offset.x * mean_irradiance;
    const float3 covariance_y = samples._offset_irradiance_y * inverse_weight - mean_offset.y * mean_irradiance;
    const float3 fitted = mean_irradiance - centroid_coefficients.x * covariance_x - centroid_coefficients.y * covariance_y;
    // Require redundant support beyond the three-point fit minimum to preserve sparse-region detail.
    // Collinear/coincident or insufficient samples retain the normalized estimate. Limit extrapolation
    // outside the sampled neighborhood. Weighted variance bounds remain continuous when a newborn
    // or retiring point has negligible weight; hard min/max bounds would jump with its membership.
    const float conditioning = determinant / max(trace * trace, 1e-8f);
    const float leverage = max(dot(mean_offset, centroid_coefficients), 0.0f);
    // Keep most of the redundant-support guard: early fitting can erase weak occlusion contrast.
    const float sample_confidence = lerp(smoothstep(4.0f, 6.0f, effective_count), smoothstep(4.0f, 5.0f, effective_count), 0.125f);
    const float fit_weight = sample_confidence * smoothstep(0.01f, 0.15f, conditioning) *
                             smoothstep(1e-4f, 1e-3f, trace) * saturate((4.0f - leverage) / 3.0f);
    const float3 variance = max(samples._irradiance_sq * inverse_weight - mean_irradiance * mean_irradiance, 0.0f.xxx);
    const float3 correction_limit = 2.0f * sqrt(variance);
    const float3 bounded = max(clamp(fitted, mean_irradiance - correction_limit, mean_irradiance + correction_limit), 0.0f.xxx);
    return lerp(mean_irradiance, bounded, fit_weight);
}

void SelectSurfelGuide(inout SurfelFieldSamples samples, uint index, float weight)
{
    if (weight <= 1e-12f) return;
    uint slot = samples._guide_count;
    if (slot < 8u) ++samples._guide_count;
    else
    {
        slot = 0u;
        [unroll]
        for (uint i = 1u; i < 8u; ++i) if (samples._guide_weights[i] < samples._guide_weights[slot]) slot = i;
        if (weight <= samples._guide_weights[slot]) return;
    }
    samples._guide_indices[slot] = index; samples._guide_weights[slot] = weight;
}

void ResolveSurfelGuides(float3 position, float3 normal, inout SurfelFieldSamples samples, inout uint visibility_remaining)
{
    const float field_history = samples._field_history / max(samples._field_weight, 1e-12f);
    samples._maturity_confidence = smoothstep(512.0f, 1024.0f, field_history);
    [loop]
    for (uint i = 0u; i < samples._guide_count; ++i)
    {
        const SurfelData surfel = _SurfelPool[samples._guide_indices[i]];
        if (visibility_remaining == 0u) continue;
        --visibility_remaining;
        if (_SurfelQueryDebugEnabled != 0u) InterlockedAdd(_SurfelQueryDebugCounters[5], 1u);
        const bool visible = IsSurfelSegmentVisible(position, normal, surfel._position, normalize(surfel._normal));
        samples._guide_visibility[i] = visible ? 1u : 2u;
        if (!visible)
        {
            if (_SurfelQueryDebugEnabled != 0u) InterlockedAdd(_SurfelQueryDebugCounters[7], 1u);
            continue;
        }
        const SurfelLightingData lighting = _SurfelLighting[samples._guide_indices[i]];
        const float weight = samples._guide_weights[i];
        samples._reference += lighting._irradiance * weight;
        samples._reference_weight += weight;
        samples._reference_weight_sq += weight * weight;
        samples._reference_history += (float)min(lighting._sample_count, lighting._history_count) * weight;
    }
    samples._reference_valid = samples._reference_weight > 1e-12f ? 1u : 0u;
    if (samples._reference_valid != 0u)
    {
        samples._reference /= samples._reference_weight;
        const float history = samples._reference_history / samples._reference_weight;
        const float effective_count = samples._reference_weight * samples._reference_weight / max(samples._reference_weight_sq, 1e-12f);
        samples._reference_confidence = smoothstep(1024.0f, 4096.0f, history) * smoothstep(8.0f, 16.0f, effective_count);
    }
}

void AccumulateVisibleSurfelSupport(float3 position, float3 normal, uint index, SurfelData surfel, SurfelLightingData lighting,
                                   float weight, float coverage, inout SurfelFieldSamples samples,
                                   inout uint visibility_remaining, inout float confidence)
{
    if (weight <= 1e-12f) return;
    if (!HasSurfelVisibilityCertificate(position, normal, surfel._position, normalize(surfel._normal)))
    {
        uint cached = 0u;
        [loop]
        for (uint i = 0u; i < samples._guide_count; ++i)
            if (samples._guide_indices[i] == index) { cached = samples._guide_visibility[i]; break; }
        if (cached == 2u) return;
        if (cached == 0u)
        {
            if (visibility_remaining == 0u)
            {
                if (_SurfelQueryDebugEnabled != 0u) InterlockedAdd(_SurfelQueryDebugCounters[6], 1u);
                return;
            }
            --visibility_remaining;
            if (_SurfelQueryDebugEnabled != 0u) InterlockedAdd(_SurfelQueryDebugCounters[5], 1u);
            if (!IsSurfelSegmentVisible(position, normal, surfel._position, normalize(surfel._normal)))
            {
                if (_SurfelQueryDebugEnabled != 0u) InterlockedAdd(_SurfelQueryDebugCounters[7], 1u);
                return;
            }
        }
    }
    // Immature fields need equal geometric weights; otherwise growing SPP changes their spatial reconstruction.
    // Once the field has actual history, retain the original confidence reduction for newborn noninherited points.
    const float maturity = (lighting._flags & kSurfelLightingInherited) != 0u ? 1.0f : SurfelLightingMaturity(lighting._sample_count);
    const float maturity_weight = lerp(1.0f, maturity, samples._maturity_confidence);
    weight *= maturity_weight; coverage *= maturity_weight;
    if (samples._reference_valid != 0u && samples._reference_confidence > 0.0f)
    {
        const float scale = max(max(samples._reference.x, samples._reference.y), samples._reference.z);
        const float sigma = max(scale * 0.03f, 0.001f);
        const float3 difference = (lighting._irradiance - samples._reference) / sigma;
        weight *= lerp(1.0f, exp(-0.5f * dot(difference, difference) / 3.0f), samples._reference_confidence);
        if (weight <= 1e-12f) return;
    }
    float3 tangent, bitangent;
    OrthonormalBasis(normal, tangent, bitangent);
    const float3 delta = position - surfel._position;
    const float2 offset = float2(dot(delta, tangent), dot(delta, bitangent)) / max(_SurfelBaseCellSize, 0.001f);
    samples._irradiance += lighting._irradiance * weight;
    samples._irradiance_sq += lighting._irradiance * lighting._irradiance * weight;
    samples._weight += weight;
    samples._weight_sq += weight * weight;
    samples._offset += offset * weight;
    samples._second_moment += float3(offset.x * offset.x, offset.x * offset.y, offset.y * offset.y) * weight;
    samples._offset_irradiance_x += lighting._irradiance * (offset.x * weight);
    samples._offset_irradiance_y += lighting._irradiance * (offset.y * weight);
    confidence = max(confidence, coverage);
}

void SampleSurfelCascade(float3 world_position, float3 surface_normal, uint cascade, float4 grid_info,
                         float support_scale, uint high_watermark, inout SurfelFieldSamples samples,
                         inout float geometry_confidence, out uint candidate_count, inout uint visibility_remaining)
{
    candidate_count = 0u;
    float3 tangent;
    float3 bitangent;
    OrthonormalBasis(surface_normal, tangent, bitangent);
    // Placement caps the indexed radius at 0.7 cell; include the gather's world-space filter floor.
    const float max_support_radius = support_scale * max(0.7f * grid_info.w, 1.5f * _SurfelBaseCellSize);
    const int3 cell_min = max((int3)floor((world_position - max_support_radius - grid_info.xyz) / grid_info.w), 0);
    const int3 cell_max = min((int3)floor((world_position + max_support_radius - grid_info.xyz) / grid_info.w),
                             (int)_SurfelGridResolution - 1);
    if (any(cell_min > cell_max))
        return;

    [loop]
    for (int z = cell_min.z; z <= cell_max.z; ++z)
    {
        const uint2 slab_first = _SurfelQueryGridCells[SurfelGetCellIndex(cascade, int3(cell_min.xy, z))];
        const uint2 slab_last = _SurfelQueryGridCells[SurfelGetCellIndex(cascade, int3(cell_max.xy, z))];
        if (slab_first.x == slab_last.x + slab_last.y)
            continue;

        [loop]
        for (int y = cell_min.y; y <= cell_max.y; ++y)
        {
            // Bound this row by the support sphere, using the closest point in its YZ slab.
            // Keep a small conservative margin at cell boundaries to avoid rounding out a sample.
            const float2 row_min = grid_info.yz + float2(y, z) * grid_info.w;
            const float2 row_delta = max(max(row_min - world_position.yz,
                                            world_position.yz - row_min - grid_info.w), 0.0f);
            const float row_radius_sq = max_support_radius * max_support_radius - dot(row_delta, row_delta);
            if (row_radius_sq < 0.0f)
                continue;
            const float row_radius = sqrt(row_radius_sq) + grid_info.w * 1e-4f;
            const int row_min_x = max(cell_min.x,
                (int)floor((world_position.x - row_radius - grid_info.x) / grid_info.w));
            const int row_max_x = min(cell_max.x,
                (int)floor((world_position.x + row_radius - grid_info.x) / grid_info.w));
            // X cells are contiguous in the prefix index. Two reads cover the entire row,
            // including empty cells; no per-pixel walk through each empty X cell is needed.
            if (row_min_x > row_max_x)
                continue;
            const uint2 row_first = _SurfelQueryGridCells[SurfelGetCellIndex(cascade, int3(row_min_x, y, z))];
            const uint2 row_last = _SurfelQueryGridCells[SurfelGetCellIndex(cascade, int3(row_max_x, y, z))];
            const uint row_end = row_last.x + row_last.y;
            [loop]
            for (uint i = row_first.x; i < row_end; ++i)
            {
                const uint surfel_index = _SurfelQueryGridIndices[i];
                ++candidate_count;
                if (surfel_index >= high_watermark)
                    continue;
                const SurfelData surfel = _SurfelPool[surfel_index];
                if ((surfel._flags & kSurfelValid) == 0u || surfel._cascade_level != cascade || surfel._radius <= 0.0f)
                    continue;
                const int3 surfel_cell = (int3)floor((surfel._position - grid_info.xyz) / grid_info.w);
                if (surfel_cell.y != y || surfel_cell.z != z ||
                    surfel_cell.x < cell_min.x || surfel_cell.x > cell_max.x)
                    continue;

                const float3 delta = world_position - surfel._position;
                // Keep a world-space filter floor as placement refines; density changes must not sharpen the GI field.
                const float support_radius = support_scale * max(surfel._radius, 1.5f * _SurfelBaseCellSize);
                const float distance_sq = dot(delta, delta);
                if (distance_sq >= support_radius * support_radius)
                    continue;
                const float contribution = SurfelContributionWeight(surfel, _SurfelTimeTick);
                if (contribution <= 0.0f)
                    continue;
                const float3 surfel_normal = normalize(surfel._normal);
                const float normal_weight = saturate((dot(surface_normal, surfel_normal) - 0.25f) / 0.75f);
                if (normal_weight <= 0.0f)
                    continue;
                const SurfelLightingData lighting = _SurfelLighting[surfel_index];
                if ((lighting._flags & kSurfelLightingValid) == 0u)
                    continue;

                const float relative_distance = sqrt(distance_sq) / support_radius;
                const float falloff = saturate(1.0f - relative_distance);
                // A broad C1 kernel blends sparse neighbors instead of exposing each point's estimate.
                const float radial_weight = falloff * falloff * (3.0f - 2.0f * falloff);
                const float plane_distance = abs(dot(delta, surfel_normal));
                const float plane_scale = max(surfel._radius * 0.35f, 0.001f);
                const float plane_weight = exp(-0.5f * plane_distance * plane_distance / (plane_scale * plane_scale));
                const float lighting_weight = contribution;
                const float weight = radial_weight * plane_weight * normal_weight * lighting_weight;
                const float coverage = smoothstep(0.0f, 0.25f, falloff) * plane_weight * normal_weight * lighting_weight;
                if (samples._select_guides != 0u)
                {
                    samples._field_weight += weight;
                    samples._field_history += (float)min(lighting._sample_count, lighting._history_count) * weight;
                    const float guide_radius = max(1.5f * _SurfelBaseCellSize, 0.001f);
                    const float guide_falloff = saturate(1.0f - sqrt(distance_sq) / guide_radius);
                    const float guide_weight = guide_falloff * guide_falloff * (3.0f - 2.0f * guide_falloff) *
                                               plane_weight * normal_weight * contribution;
                    if (guide_weight <= 1e-12f) continue;
                    if (HasSurfelVisibilityCertificate(world_position, surface_normal, surfel._position, surfel_normal))
                    {
                        samples._reference += lighting._irradiance * guide_weight;
                        samples._reference_weight += guide_weight;
                        samples._reference_weight_sq += guide_weight * guide_weight;
                        samples._reference_history += (float)min(lighting._sample_count, lighting._history_count) * guide_weight;
                    }
                    else SelectSurfelGuide(samples, surfel_index, guide_weight);
                }
                else AccumulateVisibleSurfelSupport(world_position, surface_normal, surfel_index, surfel, lighting, weight, coverage,
                                                    samples, visibility_remaining, geometry_confidence);
            }
        }
    }
}

static const float kSurfelFallbackConfidence = 0.35f;

void AccumulateSurfelCascade(float3 world_position, float3 surface_normal, uint cascade, float support_scale,
                             uint high_watermark, inout SurfelFieldSamples samples,
                             inout float geometry_confidence, inout uint cascade_query_count,
                             inout uint candidate_count, inout uint visibility_remaining)
{
    if (cascade >= min(_SurfelCascadeCount, 5u))
        return;

    ++cascade_query_count;

    const float4 grid_info = SurfelGetGridInfo(cascade);
    const float3 grid_max = grid_info.xyz + grid_info.www * (float)_SurfelGridResolution;
    const float max_support_radius = support_scale * max(0.7f * grid_info.w, 1.5f * _SurfelBaseCellSize);
    if (any(world_position < grid_info.xyz - max_support_radius) ||
        any(world_position >= grid_max + max_support_radius))
        return;

    uint level_candidate_count;
    SampleSurfelCascade(world_position, surface_normal, cascade, grid_info, support_scale, high_watermark,
                        samples, geometry_confidence, level_candidate_count, visibility_remaining);
    candidate_count += level_candidate_count;
}

void SampleSurfelField(float3 world_position, float3 surface_normal, float support_scale, uint high_watermark,
                       out SurfelFieldSamples samples, out float geometry_confidence,
                       out uint cascade_query_count, out uint candidate_count, inout uint visibility_remaining)
{
    samples = EmptySurfelFieldSamples();
    geometry_confidence = 0.0f;
    cascade_query_count = 0u;
    candidate_count = 0u;
    const uint cascade_count = min(_SurfelCascadeCount, 5u);
    // Cascades index one continuous surface field. Changing the contributing set at a desired
    // level or confidence threshold creates visible seams; normalize all supported levels together.
    // Merge moments before fitting so the result is independent of cascade bucket membership.
    samples._select_guides = 1u;
    [loop]
    for (uint cascade = 0u; cascade < cascade_count; ++cascade)
        AccumulateSurfelCascade(world_position, surface_normal, cascade, support_scale, high_watermark,
                                samples, geometry_confidence, cascade_query_count, candidate_count, visibility_remaining);
    ResolveSurfelGuides(world_position, surface_normal, samples, visibility_remaining);
    samples._select_guides = 0u;
    [loop]
    for (uint cascade = 0u; cascade < cascade_count; ++cascade)
        AccumulateSurfelCascade(world_position, surface_normal, cascade, support_scale, high_watermark,
                                samples, geometry_confidence, cascade_query_count, candidate_count, visibility_remaining);
}

bool SampleSurfelIrradianceWithSupport(float3 world_position, float3 surface_normal, float primary_support, float fallback_support, out float3 irradiance)
{
    irradiance = 0.0f.xxx;
    if (_SurfelQueryEnabled == 0u || _SurfelCascadeCount == 0u || _SurfelGridResolution == 0u ||
        _SurfelMaxCount == 0u)
        return false;

    const uint high_watermark = min(_SurfelState[0], _SurfelMaxCount);
    if (high_watermark == 0u)
        return false;

    uint visibility_remaining = 16u;
    SurfelFieldSamples samples;
    float geometry_confidence;
    uint cascade_query_count;
    uint candidate_count;
    SampleSurfelField(world_position, surface_normal, primary_support, high_watermark,
                      samples, geometry_confidence,
                      cascade_query_count, candidate_count, visibility_remaining);
    // Sampling density is not visibility: normalize valid estimates without darkening sparse interiors.
    irradiance = ReconstructSurfelIrradiance(samples);
    if (geometry_confidence < kSurfelFallbackConfidence)
    {
        SurfelFieldSamples fallback_samples;
        float fallback_geometry_confidence;
        uint fallback_cascade_count;
        uint fallback_candidate_count;
        SampleSurfelField(world_position, surface_normal, fallback_support, high_watermark,
                          fallback_samples, fallback_geometry_confidence,
                          fallback_cascade_count, fallback_candidate_count, visibility_remaining);
        const float fill_weight = saturate((kSurfelFallbackConfidence - geometry_confidence) /
                                           kSurfelFallbackConfidence) * smoothstep(0.0f, 0.05f, fallback_geometry_confidence);
        irradiance = lerp(irradiance, ReconstructSurfelIrradiance(fallback_samples), fill_weight);
        geometry_confidence = max(geometry_confidence, fallback_geometry_confidence * fill_weight);
        cascade_query_count += fallback_cascade_count;
        candidate_count += fallback_candidate_count;
        if (_SurfelQueryDebugEnabled != 0u)
            InterlockedAdd(_SurfelQueryDebugCounters[3], 1u);
    }
    if (_SurfelQueryDebugEnabled != 0u)
    {
        InterlockedAdd(_SurfelQueryDebugCounters[0], 1u);
        InterlockedAdd(_SurfelQueryDebugCounters[1], cascade_query_count);
        InterlockedAdd(_SurfelQueryDebugCounters[2], candidate_count);
        InterlockedMax(_SurfelQueryDebugCounters[4], candidate_count);
    }
    // Fade only at the outer support boundary, retaining plane/normal rejection against light leaks.
    irradiance *= smoothstep(0.0f, 0.05f, geometry_confidence);
    return geometry_confidence > 1e-5f;
}


bool SampleSurfelIrradiance(float3 world_position, float3 surface_normal, out float3 irradiance)
{
    return SampleSurfelIrradianceWithSupport(world_position, surface_normal, 4.0f, 5.0f, irradiance);
}


#endif
