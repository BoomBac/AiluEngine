#ifndef AILU_SNOW_TEXTURE_CRYSTAL_HLSLI
#define AILU_SNOW_TEXTURE_CRYSTAL_HLSLI
// One prefiltered BC7 moments sample. Material chart is metre-calibrated via
// the same normal UV convention used by the validated T1 candidate.
static const float kSnowTextureTileM = 0.256f;
static const float kSnowTextureSlopeRadius = 0.24f;
float2 SnowTextureRotate(float2 v,uint r)
{
    return r==0u?v:(r==1u?float2(-v.y,v.x):(r==2u?-v:float2(v.y,-v.x)));
}
void EvaluateSnowCrystalMaterial(StandardPSInput input, SurfaceData surface,
    out float3 crystal_normal,out float crystal_area)
{
    [branch] if (_SnowCrystalTextureMode < 0.5f) {
        EvaluateSnowCrystalPatch(input,surface,crystal_normal,crystal_area);
        return;
    }
    crystal_normal=surface.wnormal;
    crystal_area=0.0f;
    const float2 meters=ResolveMaterialUV(input.uv0,_NormalTexUV,_TextureUVTransformMask,1u)*0.512f;
    const float2 q=meters/(kSnowTextureTileM*max(_SnowCrystalGrainScale,0.25f));
    const float2 dx=ddx(q),dy=ddy(q);
    const uint seed=SnowCrystalHash(asuint(int2(floor(q))));
    const uint rot=seed&3u;
    const float2 offset=float2((seed>>3u)&1023u,(seed>>13u)&1023u)/1024.0f;
    const float2 uv=SnowTextureRotate(frac(q)-0.5f.xx,rot)+0.5f.xx+offset;
    const float4 moments=_SnowCrystalTex.SampleGrad(g_material_samplers[_SnowCrystalTexSamplerIndex],
        uv,SnowTextureRotate(dx,rot),SnowTextureRotate(dy,rot));
    [branch] if(!UseSnowCrystalOptics(surface) || _SnowCrystalStrength<=0.0f || moments.b<=1.0e-4f) return;
    const float coverage=saturate(moments.b);
    const float inv=rcp(max(coverage,1.0f/255.0f));
    float2 slope=clamp(moments.rg*inv*2.0f-1.0f,-1.0f.xx,1.0f.xx);
    slope=SnowTextureRotate(slope,(4u-rot)&3u)*kSnowTextureSlopeRadius;
    // Alpha is the normalized second moment, not opacity. The T1 validated
    // resolved-area policy uses its variance to fade the polished lobe, rather
    // than modifying GGX alpha. Hence only resolved area/normal need GBuffer.
    const float radius2=kSnowTextureSlopeRadius*kSnowTextureSlopeRadius;
    const float variance=max(0.0f,saturate(moments.a*inv)*radius2-dot(slope,slope));
    const float resolved=saturate(1.0f-variance/(0.5f*radius2));
    float3 t=input.btn[0]; t-=surface.wnormal*dot(surface.wnormal,t);
    float3 b;
    if(dot(t,t)<1e-6f) OrthonormalBasis(surface.wnormal,t,b);
    else {t=normalize(t);b=normalize(cross(surface.wnormal,t));}
    crystal_normal=normalize(surface.wnormal+t*slope.x+b*slope.y);
    crystal_area=0.24829917f*coverage*clamp(_SnowCrystalStrength,0.0f,1.5f)*resolved;
}
#endif
