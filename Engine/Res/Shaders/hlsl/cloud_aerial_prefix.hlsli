#ifndef AILU_CLOUD_AERIAL_PREFIX
#define AILU_CLOUD_AERIAL_PREFIX
// Construct perspective rays from the current projection and the pure view
// rotation. This bypasses cached world-space frustum corners and their
// translation/camera-snapshot dependence (especially visible at orbit).
float3 CloudAirRayVector(float2 uv)
{
    float2 ndc=float2(2.*uv.x-1.,1.-2.*uv.y);
    float px=_MatrixP[0][0],py=_MatrixP[1][1],pw=_MatrixP[3][2];
    if(abs(pw)>1e-6 && abs(px)>1e-6 && abs(py)>1e-6)
    {
        // Standard LH perspective, including off-axis projection and jitter.
        float2 v=(ndc*pw-float2(_MatrixP[0][2],_MatrixP[1][2]))/float2(px,py);
        return mul(transpose((float3x3)_MatrixV),float3(v,1.));
    }
    // Legacy orthographic/custom projection fallback.
    return lerp(lerp(_LT,_RT,uv.x),lerp(_LB,_RB,uv.x),uv.y)-_CameraPos.xyz;
}
float3 CloudAirRay(float2 uv){return normalize(CloudAirRayVector(uv));}
float CloudAirStartZ(bool fog)
{
    return fog ? _volumetric_fog_far : _ProjectionParams.y;
}
// Quadratic storage in projected metres, radial integration via view cosine.
float CloudAirSliceZ(float u, float begin_z)
{
    float far_z=max(_ProjectionParams.z,begin_z);
    float split_z=min(begin_z+30000.0,far_z);
    const float split_u=47.0/63.0;
    if(u<=split_u)
    {
        float q=u/split_u;
        return lerp(begin_z,split_z,q*q);
    }
    return split_z*pow(max(far_z/split_z,1.0),(u-split_u)/(1.0-split_u));
}
float CloudAirSliceU(float z,float begin_z)
{
    float far_z=max(_ProjectionParams.z,begin_z);
    float split_z=min(begin_z+30000.0,far_z);
    const float split_u=47.0/63.0;
    if(z<=split_z) return split_u*sqrt(saturate((z-begin_z)/max(split_z-begin_z,1e-6)));
    return split_u+(1-split_u)*saturate(log(z/split_z)/max(log(far_z/split_z),1e-6));
}
#endif

