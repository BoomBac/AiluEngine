#ifndef AILU_CLOUD_SHELL_HLSLI
#define AILU_CLOUD_SHELL_HLSLI

#include "atmosphere_geometry.hlsli"

float CloudSphereTerm(float3 p, float altitude)
{
    return AtmosphereSphereTerm(p,altitude);
}

bool CloudSphereInterval(float3 origin, float3 direction, float altitude, out float2 interval)
{
    return AtmosphereSphereInterval(origin,direction,altitude,interval);
}

bool FindCloudShellInterval(float3 origin, float3 direction, float base_altitude, float top_altitude, out float2 interval)
{
    interval = 0.0.xx;
    float2 outer;
    if (!CloudSphereInterval(origin, direction, top_altitude, outer))
        return false;
    float first = max(outer.x, 0.0), last = outer.y;
    // Cap against the planet before subtracting the inner shell.
    float2 ground;
    if (CloudSphereTerm(origin, 0.0) >= 0.0 &&
        CloudSphereInterval(origin, direction, 0.0, ground) && ground.y > max(ground.x, 0.0))
        last = min(last, max(ground.x, 0.0));
    else if (CloudSphereTerm(origin, 0.0) < 0.0 && dot(direction,AtmosphereLocalUp(origin)) < 0.0)
        return false;
    float2 inner;
    if (CloudSphereInterval(origin, direction, base_altitude, inner) && inner.y > first && inner.x < last)
    {
        if (inner.x > first)
            last = min(last, inner.x);
        else
            first = max(first, inner.y);
    }
    interval = float2(first, last);
    return last > first;
}

#endif
