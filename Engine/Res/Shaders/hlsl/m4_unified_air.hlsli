#ifndef M4_UNIFIED_AIR
#define M4_UNIFIED_AIR
#include "atmosphere_geometry.hlsli"
// Prefix coordinates begin at actual atmosphere entry. The range is a bound on
// the length of any unoccluded atmospheric chord for this camera, not eye-to-planet distance.
float M4AirFar()
{
    float R=AtmosphereGroundRadius(),H=AtmosphereTopHeight();
    float tangent=sqrt(H*(2.*R+H));
    float h=clamp(AtmosphereHeight(AtmosphereObserver(_CameraPos.xyz)),0.,H);
    float cameraTangent=sqrt(h*(2.*R+h));
    return max(1300000.,tangent+cameraTangent);
}
// Entry-relative radial prefix coordinates: near logarithmic, middle quadratic, far logarithmic.
// Fog cutoff never changes the physical atmosphere or storage coordinates.
float M4AirSlice(uint k,uint n,float farDistance)
{
    uint last=n-1, fine=(uint)round(last*.25), mid=(uint)round(last*.75);
    if(k<=fine) return (pow(101.0,float(k)/max(fine,1u))-1.0);
    if(k<=mid){ float u=float(k-fine)/max(mid-fine,1u); return lerp(100.,30000.,u*u); }
    return 30000.*pow(farDistance/30000.,float(k-mid)/max(last-mid,1u));
}
float M4AirIndex(float d,uint n,float farDistance)
{
    uint last=n-1,fine=(uint)round(last*.25),mid=(uint)round(last*.75);
    if(d<=100.)return fine*log(1+max(d,0.))/log(101.);
    if(d<=30000.)return fine+(mid-fine)*sqrt(saturate((d-100.)/29900.));
    return mid+(last-mid)*saturate(log(d/30000.)/log(farDistance/30000.));
}
#endif
