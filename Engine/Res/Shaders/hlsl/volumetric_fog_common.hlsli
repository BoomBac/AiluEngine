#ifndef __VOLUMETRIC_FOG_COMMON_HLSLI__
#define __VOLUMETRIC_FOG_COMMON_HLSLI__

#include "common.hlsli"

// Shared fog/atmosphere SRVs: dedicated space avoids stage-local auto-register aliases.
Texture3D<float4> _VolumetricFogAccum : register(t0, space13);
#include "cloud_aerial_prefix.hlsli"
#include "m4_unified_air.hlsli"
#include "height_fog_common.hlsli"
Texture3D<float4> _AtmosphereL : register(t1, space13);
Texture3D<float4> _AtmosphereT : register(t2, space13);
void QueryAtmosphereRadial(float2 uv,float distance_m,out float3 L,out float3 T)
{
    L=0; T=1; if(distance_m<=0)return;
    uint w,h,n;_AtmosphereT.GetDimensions(w,h,n);
    float3 observer=AtmosphereObserver(_CameraPos.xyz);
    const float prefixFar=M4AirFar();
    // At orbit the entrance depth differs between rays. Reconstruct each neighbour's
    // entry-relative prefix before blending; never mix a vacuum ray with an air path.
    if(AtmosphereHeight(observer)>=AtmosphereTopHeight())
    {
        float2 size=float2(w,h),p=uv*size-.5;
        int2 cell=(int2)floor(p);float2 f=frac(p);
        float3 lsum=0,tsum=0;float weights=0;
        [unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++)
        {
            int2 c=clamp(cell+int2(x,y),int2(0,0),int2(w,h)-1);
            float2 q=(float2(c)+.5)/size;
            AtmosphereRayDomain d=AtmosphereDomain(observer,CloudAirRay(q));
            float weight=(x?f.x:1-f.x)*(y?f.y:1-f.y);
            float relative=clamp(distance_m-d.start_m,0.,max(d.end_m-d.start_m,0.));
            float index=M4AirIndex(relative,n,prefixFar);uint lower=min((uint)index,n-2);
            float za=M4AirSlice(lower,n,prefixFar),zb=min(M4AirSlice(lower+1,n,prefixFar),d.end_m-d.start_m);
            float slice=(relative>=d.end_m-d.start_m-.001)?(n-.5)/n:(lower+saturate((relative-za)/max(zb-za,1e-5))+.5)/n;
            lsum+=weight*_AtmosphereL.SampleLevel(g_LinearClampSampler,float3(q,slice),0).rgb;
            tsum+=weight*_AtmosphereT.SampleLevel(g_LinearClampSampler,float3(q,slice),0).rgb;
            weights+=weight;
        }
        L=lsum/max(weights,1e-5);T=saturate(tsum/max(weights,1e-5));return;
    }
    float idx=M4AirIndex(distance_m,n,prefixFar); uint lo=min((uint)idx,n-2);
    float a=M4AirSlice(lo,n,prefixFar),b=M4AirSlice(lo+1,n,prefixFar);
    float3 q=float3(uv,(lo+saturate((distance_m-a)/max(b-a,1e-6))+.5)/n);
    L=_AtmosphereL.SampleLevel(g_LinearClampSampler,q,0).rgb;
    T=saturate(_AtmosphereT.SampleLevel(g_LinearClampSampler,q,0).rgb);
}

float4 SampleVolumetricFog(float2 screen_uv, float view_depth)
{
    if (_atmosphere_transport_enabled > .5)
    {
        float3 L,T;
        float cosine=max(mul(_MatrixV,float4(CloudAirRay(screen_uv),0)).z,.001);
        QueryAtmosphereRadial(screen_uv,view_depth/cosine,L,T);
        return float4(L,dot(T,float3(.2126,.7152,.0722)));
    }
    if (_volumetric_fog_enabled < 0.5f || view_depth <= _ProjectionParams.y)
        return float4(0.0f, 0.0f, 0.0f, 1.0f);

    float4 nearFog=SampleNearFogPrefix(_VolumetricFogAccum,screen_uv,view_depth,_ProjectionParams.y,_volumetric_fog_far);
    return AppendAnalyticHeightFog(nearFog,screen_uv,view_depth);
}

void QueryViewMedium(float2 uv,float view_depth,out float3 L,out float3 T)
{
    if(_atmosphere_transport_enabled>.5){
        float cosine=max(mul(_MatrixV,float4(CloudAirRay(uv),0)).z,.001);
        QueryAtmosphereRadial(uv,view_depth/cosine,L,T);
    }else{float4 f=SampleVolumetricFog(uv,view_depth);L=f.rgb;T=saturate(f.a).xxx;}
}
float3 ApplyVolumetricFogStraight(float3 color, float2 screen_uv, float view_depth)
{
    float3 L,T; QueryViewMedium(screen_uv,view_depth,L,T);
    return color*T+L;
}

float3 ApplyVolumetricFogPremultiplied(float3 color, float opacity, float2 screen_uv, float view_depth)
{
    float3 L,T; QueryViewMedium(screen_uv,view_depth,L,T);
    return color*T+saturate(opacity)*L;
}

#endif
