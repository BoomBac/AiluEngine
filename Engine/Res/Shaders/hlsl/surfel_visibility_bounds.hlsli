#ifndef AIL_SURFEL_VISIBILITY_BOUNDS_HLSLI
#define AIL_SURFEL_VISIBILITY_BOUNDS_HLSLI
StructuredBuffer<float4> _VisibilityBounds;

bool SurfelSegmentIntersectsBounds(float3 start, float3 delta, float3 minimum, float3 maximum)
{
    if (any(minimum > maximum)) return false;
    float first = 0.0f, last = 1.0f;
    [unroll]
    for (uint axis = 0u; axis < 3u; ++axis)
    {
        if (abs(delta[axis]) < 1e-20f)
        {
            if (start[axis] < minimum[axis] || start[axis] > maximum[axis]) return false;
        }
        else
        {
            const float a = (minimum[axis] - start[axis]) / delta[axis];
            const float b = (maximum[axis] - start[axis]) / delta[axis];
            first = max(first, min(a, b)); last = min(last, max(a, b));
            if (first > last) return false;
        }
    }
    return true;
}

// Only a complete negative traversal certifies visibility. A leaf hit or exhausted work bound is unknown.
bool HasSurfelVisibilityCertificate(float3 receiver, float3 receiver_normal, float3 source, float3 source_normal)
{
    if (_VisibilityLeafCount == 0u) return false;
    const float3 start = receiver + receiver_normal * 1e-4f;
    const float3 delta = source + source_normal * 1e-4f - start;
    uint node = 1u;
    [loop]
    for (uint visited = 0u; visited < 64u; ++visited)
    {
        if (SurfelSegmentIntersectsBounds(start, delta, _VisibilityBounds[node * 2u].xyz, _VisibilityBounds[node * 2u + 1u].xyz))
        {
            if (node >= _VisibilityLeafCount) return false;
            node *= 2u;
        }
        else
        {
            // Stackless DFS successor of a rejected subtree in a complete binary hierarchy.
            while ((node & 1u) != 0u && node > 1u) node >>= 1u;
            if (node == 1u) return true;
            ++node;
        }
    }
    return false;
}
#endif
