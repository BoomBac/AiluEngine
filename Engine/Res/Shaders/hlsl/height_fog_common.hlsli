#ifndef AILU_HYBRID_HEIGHT_FOG
#define AILU_HYBRID_HEIGHT_FOG
#include "common.hlsli"
#include "atmosphere_common.hlsli"
#include "cloud_aerial_prefix.hlsli"

// Both the near medium and the analytic far segment use these two authored densities,
// in inverse metres. Only the high-density end is artistically limited to avoid overflow;
// the low-density clamp merely avoids numerical underflow (not a visible constant layer).
static const float kHeightFogExpMin = -80.0f;
static const float kHeightFogExpMax = 10.0f;
bool HybridHeightFogEnabled() { return _HeightFogParams.x > .5f; }
bool HeightFogUsesPlanetAltitude() { return _HeightFogParams.y > .5f; }
float HeightFogAltitude(float3 world)
{
    return HeightFogUsesPlanetAltitude() ? AtmosphereHeight(world) : world.y;
}
float HeightFogExponent(float h,float4 layer)
{
    return -(h-layer.y)*layer.z;
}
float HeightFogSigmaLayerAtHeight(float h,float4 layer)
{
    return max(layer.x,0.f)*exp(clamp(HeightFogExponent(h,layer),kHeightFogExpMin,kHeightFogExpMax));
}
float HeightFogBaseExtinction(float3 world)
{
    float h=HeightFogAltitude(world);
    if(HeightFogUsesPlanetAltitude() && (h<0.f || h>AtmosphereTopHeight())) return 0.f;
    return HeightFogSigmaLayerAtHeight(h,_HeightFogLayer0)+HeightFogSigmaLayerAtHeight(h,_HeightFogLayer1);
}
float HeightFogOneMinusExp(float x)
{
    return x<.01f ? x*(1.f-.5f*x+x*x/6.f-x*x*x/24.f) : 1.f-exp(-x);
}
// Exact integral for a linear exponent, including both clamped tails.
// Symmetric in direction; the horizontal limit never divides by a tiny falloff.
float HeightFogIntegrateLinearExponentClamped(float ea,float eb,float ds,float minExponent,float maxExponent)
{
    float lo=min(ea,eb),hi=max(ea,eb),span=hi-lo;
    if(span<1e-3f) return ds*exp(clamp(.5f*(lo+hi),minExponent,maxExponent));
    float lowWidth=max(min(hi,minExponent)-lo,0.f);
    float highWidth=max(hi-max(lo,maxExponent),0.f);
    float ca=max(lo,minExponent),cb=min(hi,maxExponent);
    float integral=lowWidth*exp(minExponent)+highWidth*exp(maxExponent);
    if(cb>ca) integral+=exp(cb)*HeightFogOneMinusExp(cb-ca);
    return ds*integral/span;
}
float HeightFogIntegrateLinearExponent(float ea,float eb,float ds)
{
    return HeightFogIntegrateLinearExponentClamped(ea,eb,ds,kHeightFogExpMin,kHeightFogExpMax);
}
float HeightFogTauHeights(float ha,float hb,float ds)
{
    float tau=0.f;
    if(_HeightFogLayer0.x>0.f)
        tau+=_HeightFogLayer0.x*HeightFogIntegrateLinearExponent(HeightFogExponent(ha,_HeightFogLayer0),HeightFogExponent(hb,_HeightFogLayer0),ds);
    if(_HeightFogLayer1.x>0.f)
        tau+=_HeightFogLayer1.x*HeightFogIntegrateLinearExponent(HeightFogExponent(ha,_HeightFogLayer1),HeightFogExponent(hb,_HeightFogLayer1),ds);
    return max(tau,0.f);
}
// M4 invokes this for each existing physical atmosphere quadrature segment.
// Planar is exact. Spherical altitude is not linear along a ray: evaluate true
// radial altitude at endpoints & interior samples, then integrate each local chord.
float HeightFogSegmentTau(float3 origin,float3 ray,float a,float b)
{
    float ds=b-a;
    if(ds<=0.f) return 0.f;
    if(!HeightFogUsesPlanetAltitude())
        return HeightFogTauHeights(origin.y+ray.y*a,origin.y+ray.y*b,ds);
    // Bound the exponent error from chord curvature. Small planets or a very sharp
    // falloff get more segments; ordinary Earth near-ground intervals remain cheap.
    float maxFalloff=max(_HeightFogLayer0.x>0.f?_HeightFogLayer0.z:0.f,
                         _HeightFogLayer1.x>0.f?_HeightFogLayer1.z:0.f);
    float curvature=ds*ds*maxFalloff/(8.f*max(AtmosphereGroundRadius(),1.f));
    uint count=(uint)clamp(ceil(sqrt(max(curvature,0.f)/.01f)),ds>2000.f?4.f:2.f,8.f);
    float tau=0.f;
    float h0=HeightFogAltitude(origin+ray*a);
    [loop] for(uint k=1u;k<=count;k++)
    {
        float h1=HeightFogAltitude(origin+ray*lerp(a,b,(float)k/count));
        tau+=HeightFogTauHeights(h0,h1,ds/count);
        h0=h1;
    }
    return tau;
}
// Shared light-to-sample base medium extinction only. Never camera-prefix, local volume, aerosol, or atmospheric-proper extinction.
float HeightFogPunctualBaseTransmission(float3 light_pos, float3 travel, float distance_m)
{
    if (_volumetric_fog_enabled <= .5f || _HeightFogLayer0.w <= .5f || distance_m <= 0.0f)
        return 1.0f;
    float tau = 0.0f;
    if (HybridHeightFogEnabled())
    {
        if (_HeightFogLayer0.x <= 0.0f && _HeightFogLayer1.x <= 0.0f)
            return 1.0f;
        if (!HeightFogUsesPlanetAltitude())
        {
            if (_HeightFogLayer0.z == 0.0f && _HeightFogLayer1.z == 0.0f)
                tau = (_HeightFogLayer0.x + _HeightFogLayer1.x) * distance_m;
            else
                tau = HeightFogSegmentTau(light_pos, travel, 0.0f, distance_m);
        }
        else
        {
            // EvaluateFogMedium clips base extinction to the atmosphere shell.
            // Intersect the same shell then integrate at most two radial chords.
            float2 outer;
            if (!AtmosphereSphereInterval(light_pos, travel, AtmosphereTopHeight(), outer))
                return 1.0f;
            const float begin = max(0.0f, outer.x);
            const float end = min(distance_m, outer.y);
            if (end <= begin)
                return 1.0f;
            float2 inner;
            if (AtmosphereSphereInterval(light_pos, travel, 0.0f, inner) &&
                inner.y > begin && inner.x < end)
            {
                tau = HeightFogSegmentTau(light_pos, travel, begin, min(end, inner.x)) +
                      HeightFogSegmentTau(light_pos, travel, max(begin, inner.y), end);
            }
            else
                tau = HeightFogSegmentTau(light_pos, travel, begin, end);
        }
    }
    else
    {
        // M4 without hybrid excludes legacy base density from EvaluateFogMedium.
        if (_atmosphere_transport_enabled > .5f || _HeightFogLayer0.x <= 0.0f)
            return 1.0f;
        const float ea = -(light_pos.y - _HeightFogLayer0.y) * _HeightFogLayer0.z;
        const float eb = -(light_pos.y + travel.y * distance_m - _HeightFogLayer0.y) * _HeightFogLayer0.z;
        tau = _HeightFogLayer0.x *
              HeightFogIntegrateLinearExponentClamped(ea, eb, distance_m, -10.0f, 10.0f);
    }
    return exp(-min(max(tau, 0.0f), 80.0f));
}

// Stable radial fallback for legacy (non-M4) composition. Split about the
// tangent and cluster ends to resolve a low atmospheric shell, with a bounded
// budget. Planar mode still uses a single closed-form integral.
float HeightFogFarTau(float3 origin,float3 ray,float a,float b)
{
    if(!HeightFogUsesPlanetAltitude()) return HeightFogSegmentTau(origin,ray,a,b);
    float tangent=clamp(-dot(AtmosphereCentreRelative(origin),ray),a,b);
    float tau=0.f;
    [loop] for(uint side=0;side<2u;side++)
    {
        float start=side==0u?a:tangent;
        float end=side==0u?tangent:b;
        if(end<=start) continue;
        float last=start;
        [loop] for(uint i=1u;i<=8u;i++)
        {
            float u=(float)i/8.f;
            float f=side==0u ? 1.f-(1.f-u)*(1.f-u) : u*u;
            float next=lerp(start,end,f);
            tau+=HeightFogSegmentTau(origin,ray,last,next);
            last=next;
        }
    }
    return tau;
}
float3 HeightFogFarLighting(float3 world,float3 ray,float sunVisibility)
{
    float3 source=max(_HeightFogFarSource.rgb,0.f.xxx);
    float len2=dot(_MainlightWorldPosition,_MainlightWorldPosition);
    // This optional low-frequency direct term is unshadowed outside M4;
    // its authored default is off. M4 supplies its existing cloud visibility.
    if(_HeightFogFarSource.w>0.f && _ActiveLightCount.x>0.f && len2>1e-8f)
    {
        float3 sun=-_MainlightWorldPosition*rsqrt(len2);
        float g=clamp(_HeightFogParams.w,-.999f,.999f);
        float denom=max(1.f+g*g-2.f*g*dot(sun,ray),1e-6f);
        float phase=(1.f-g*g)/(4.f*PI*pow(denom,1.5f));
        source+=max(_MainlightColor,0.f.xxx)*AtmosphereIncidentSunTransmission(world,sun)*
                (phase*saturate(sunVisibility)*_HeightFogFarSource.w);
    }
    return source;
}
// Shared near prefix reconstruction. Both the opaque/sky composite and all
// surface/cloud queries use this identical projected-depth boundary mapping.
float4 SampleNearFogPrefix(Texture3D<float4> accum,float2 uv,float viewDepth,float nearDepth,float farDepth)
{
    if(viewDepth<=nearDepth) return float4(0,0,0,1);
    uint w,h,d;accum.GetDimensions(w,h,d);
    float index=saturate(log(viewDepth/nearDepth)/log(farDepth/nearDepth))*d;
    float3 q=float3(uv.x,1.f-uv.y,0.f);
    if(index<1.f)
    {
        q.z=.5f/d;
        return lerp(float4(0,0,0,1),accum.SampleLevel(g_LinearClampSampler,q,0),index);
    }
    q.z=(index-.5f)/d;
    return accum.SampleLevel(g_LinearClampSampler,q,0);
}
// Non-M4 path: exact same near prefix followed once by the far height fog.
// The far source is intentionally a low-frequency approximation.
float4 AppendAnalyticHeightFog(float4 nearFog,float2 uv,float viewDepth)
{
    if(!HybridHeightFogEnabled() || viewDepth<=_volumetric_fog_far ||
       _HeightFogParams.z<=_volumetric_fog_far) return nearFog;
    float3 ray=CloudAirRay(uv);
    float cosine=max(mul(_MatrixV,float4(ray,0)).z,.001f);
    float3 origin=_CameraPos.xyz;
    float a=_volumetric_fog_far/cosine;
    float b=min(viewDepth,_HeightFogParams.z)/cosine;
    if(HeightFogUsesPlanetAltitude())
    {
        origin=AtmosphereObserver(origin);
        AtmosphereRayDomain domain=AtmosphereDomain(origin,ray);
        a=max(a,domain.start_m);b=min(b,domain.end_m);
    }
    if(b<=a) return nearFog;
    float tau=HeightFogFarTau(origin,ray,a,b);
    float t=exp(-tau);
    float3 l=HeightFogFarLighting(origin+ray*((a+b)*.5f),ray,1.f)*HeightFogOneMinusExp(tau);
    return float4(nearFog.rgb+nearFog.a*l,nearFog.a*t);
}
#endif
