#ifndef AILU_CLOUD_AIR_LAYER_RADIANCE
#define AILU_CLOUD_AIR_LAYER_RADIANCE
// Lend and Lfront are prefixes from the SAME observer through the same air.
// For image based lighting use an explicit-disk-free boundary; retain its scattered halo.
// At this centroid-layer accuracy: clouds and foreground air must not already be composed.
// Do not bind observer-space prefixes for a world probe at another location.
float3 CloudAirLayerRadiance(float3 Lfront,float3 Tfront,float3 Lend,float3 Tend,
    float3 cloudL,float3 cloudT,float3 boundary)
{
    return lerp(Lfront,Lend,cloudT)+Tfront*cloudL+cloudT*Tend*boundary;
}
#endif
