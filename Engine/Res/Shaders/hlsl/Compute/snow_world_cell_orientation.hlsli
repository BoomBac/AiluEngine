#ifndef AILU_SNOW_WORLD_CELL_ORIENTATION
#define AILU_SNOW_WORLD_CELL_ORIENTATION
// Snow-only ABI in VfxSnowWorldCellAbi.h. Other GpuParticleState consumers
// retain age/lifetime/angular velocity semantics; mode selected by kernel/pass.
void EncodeSnowOrientation(inout GpuParticleState p,float4 q)
{
    q=normalize(q);
    if(q.w<0.f)q=-q;
    p._age=q.x; p._lifetime=q.y; p._angular_velocity=q.z;
}
float4 DecodeSnowOrientation(GpuParticleState p)
{
    float3 v=float3(p._age,p._lifetime,p._angular_velocity);
    return normalize(float4(v,sqrt(max(1.f-dot(v,v),0.f))));
}
float4 SnowQuaternionMul(float4 a,float4 b)
{
    return float4(a.w*b.xyz+b.w*a.xyz+cross(a.xyz,b.xyz),a.w*b.w-dot(a.xyz,b.xyz));
}
float4 SnowAxisAngle(float3 axis,float angle)
{
    float s,c;sincos(angle*.5f,s,c);
    return float4(axis*s,c);
}
float3 SnowRotate(float4 q,float3 v)
{
    float3 t=2.f*cross(q.xyz,v);
    return v+q.w*t+cross(q.xyz,t);
}
#endif
