#ifndef AILU_ATMOSPHERE_SOLAR_DISK
#define AILU_ATMOSPHERE_SOLAR_DISK
// The same physical main light, angular radius and world ray for visible sky and transport compose.
bool AtmosphereMainSun(out float3 sun)
{
    float3 v=-_MainlightWorldPosition.xyz;float l2=dot(v,v);
    sun=float3(0,1,0);
    if(_ActiveLightCount.x<1||!isfinite(l2)||l2<1e-12||!any(_MainlightColor>0))return false;
    sun=v*rsqrt(l2);return true;
}
float AtmosphereDiskCoverage(float3 ray,float3 sun,float radius)
{
    float nd=clamp(dot(ray,sun),-1.,1.);
    float cr=cos(radius),edge=max(fwidth(nd),1e-6);
    return smoothstep(cr-.5*edge,cr+.5*edge,nd);
}
float3 AtmosphereSolarBoundary(float3 ray,float3 sun,float intensity)
{
    float radius=radians(max(_DirectionalLights[(uint)_ActiveLightCount.x-1u]._LightParam0,0));
    float disk=AtmosphereDiskCoverage(ray,sun,radius);
    // Keep the original small artistic aureole as a shared sky presentation term.
    float theta=acos(clamp(dot(ray,sun),-1.,1.));
    float halo=.5*exp(-pow(theta/radians(.2),2.))+.08*exp(-theta/radians(2.5));
    return (disk*PI*PI+halo*PI)*max(_MainlightColor,0)*max(intensity,0);
}
float3 AtmosphereSkyTint(float3 ray,float3 sky,float3 ground)
{
    return lerp(1.xxx,lerp(saturate(ground),saturate(sky),saturate(ray.y*.5+.5)),.15);
}
#endif
