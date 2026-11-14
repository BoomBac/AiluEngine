#ifndef AIL_SURFEL_VISIBILITY_HLSLI
#define AIL_SURFEL_VISIBILITY_HLSLI

// Both endpoints lie just outside their geometric support. This is a segment test, not a lighting ray.
bool IsSurfelSegmentVisible(float3 receiver, float3 receiver_normal, float3 source, float3 source_normal)
{
    const float3 start = receiver + receiver_normal * 1e-4f;
    const float3 end = source + source_normal * 1e-4f;
    const float3 delta = end - start;
    const float distance = length(delta);
    if (distance <= 2e-5f) return true;
    TraceRayDesc ray;
    ray._origin = start;
    ray._direction = delta / distance;
    ray._t_min = 1e-5f;
    ray._t_max = distance - 1e-5f;
    ray._mask = 0xffu;
    return !TraceAny(ray);
}

#endif
