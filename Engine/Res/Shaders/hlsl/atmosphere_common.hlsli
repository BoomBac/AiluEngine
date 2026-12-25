#ifndef __ATMOSPHERE_COMMON_H__
#define __ATMOSPHERE_COMMON_H__

#include "common.hlsli"
//const static float PI = 3.14159265358;

#define PI 3.14159265358f

#include "atmosphere_geometry.hlsli"


const static float2 tLUTRes = float2(256.0, 64.0);
const static float2 msLUTRes = float2(32.0, 32.0);
// Doubled the vertical skyLUT res from the paper, looks way
// better for sunrise.
const static float2 skyLUTRes = float2(192.0, 192.0);

const static float3 groundAlbedo = float3(0.4,0.4,0.4);

// These are per megameter.
const static float3 rayleighScatteringBase = float3(5.802, 13.558, 33.1);
const static float rayleighAbsorptionBase = 0.0;

const static float mieScatteringBase = 3.996;
const static float mieAbsorptionBase = 0.444;

const static float3 ozoneAbsorptionBase = float3(0.650, 1.881, .085);

/*
 * Animates the sun movement.
 */
// float getSunAltitude(float time)
// {
//     const static float periodSec = 120.0;
//     const static float halfPeriod = periodSec / 2.0;
//     const static float sunriseShift = 0.1;
//     float cyclePoint = (1.0 - abs((mod(time,periodSec)-halfPeriod)/halfPeriod));
//     cyclePoint = (cyclePoint*(1.0+sunriseShift))-sunriseShift;
//     return (0.5*PI)*cyclePoint;
// }

float getMiePhaseWithG(float cosTheta,float g) {
    g=clamp(g,-.95,.95);
    const static float scale = 3.0/(8.0*PI);
    
    float num = (1.0-g*g)*(1.0+cosTheta*cosTheta);
    float denom = (2.0+g*g)*pow(max(1.0 + g*g - 2.0*g*clamp(cosTheta,-1.,1.),1e-6), 1.5);
    
    return scale*num/denom;
}

float getMiePhase(float cosTheta) { return getMiePhaseWithG(cosTheta,.8); }

// Stable integral of unit source over a constant-extinction segment (including vacuum).
float3 AtmosphereSegmentIntegral(float3 extinction,float distanceMM)
{
    float3 tau=max(extinction,0)*max(distanceMM,0);
    float3 exact=(1-exp(-tau))/max(tau,1e-12);
    float3 approx=1-.5*tau+tau*tau/6;
    return max(distanceMM,0)*float3(tau.x<.001?approx.x:exact.x,tau.y<.001?approx.y:exact.y,tau.z<.001?approx.z:exact.z);
}

// Common clear/perturbed atmospheric source per megametre.  SkyView and
// camera-distance prefix differ only in quadrature, never in the RTE source.
float3 AtmosphereScatteringSource(float3 rayleigh,float mie,float pr,float pm,
                                 float3 solarT,float visibility,float3 multipleL)
{
    return (rayleigh*pr+mie*pm)*solarT*visibility+(rayleigh+mie)*multipleL;
}

// Complete, non-uniform interval partition. Clustering at both ends
// resolves near-surface density on upward and ground-bound rays.
void AtmosphereQuadratureSegment(float i,float count,float distanceMM,out float sampleT,out float ds)
{
    float2 u=float2(i,i+1.)/count;
    float2 edge=(.5-.5*cos(PI*u))*distanceMM;
    sampleT=.5*(edge.x+edge.y);
    ds=edge.y-edge.x;
}

float getRayleighPhase(float cosTheta) {
    const static float k = 3.0/(16.0*PI);
    return k*(1.0+cosTheta*cosTheta);
}

void getScatteringValuesWithMedium(float3 pos, float2 mieCoefficients, float4 density, float4 ozone, 
                         out float3 rayleighScattering, 
                         out float mieScattering,
                         out float3 extinction) {
    float altitudeKM = max((length(pos)-groundRadiusMM)*1000.0,0.0);
    // Note: Paper gets these switched up.
    float rayleighDensity = density.x * exp(-altitudeKM/max(density.y,.01));
    float mieDensity = exp(-altitudeKM/max(density.z,.01));
    
    rayleighScattering = rayleighScatteringBase*rayleighDensity;
    float rayleighAbsorption = rayleighAbsorptionBase*rayleighDensity;
    
    mieScattering = mieCoefficients.x*mieDensity;
    float mieAbsorption = mieCoefficients.y*mieDensity;
    
    float3 ozoneAbsorption = ozoneAbsorptionBase*ozone.x*max(0.0, 1.0 - abs(altitudeKM-ozone.y)/max(ozone.z,.01));
    
    extinction = rayleighScattering + rayleighAbsorption + mieScattering + mieAbsorption + ozoneAbsorption;
}

void getScatteringValuesWithMie(float3 pos,float2 mie,out float3 rayleigh,out float scatter,out float3 extinction)
{
    getScatteringValuesWithMedium(pos,mie,float4(1,8,1.2,.8),float4(1,25,15,.4),rayleigh,scatter,extinction);
}

void getScatteringValues(float3 pos, out float3 rayleighScattering, out float mieScattering, out float3 extinction)
{
    getScatteringValuesWithMie(pos, float2(mieScatteringBase,mieAbsorptionBase),
                               rayleighScattering,mieScattering,extinction);
}

float safeacos(const float x) {
    return acos(clamp(x, -1.0, 1.0));
}

// From https://gamedev.stackexchange.com/questions/96459/fast-ray-sphere-collision-code.
float rayIntersectSphere(float3 ro, float3 rd, float rad) {
    float b = dot(ro, rd);
    float c = dot(ro, ro) - rad*rad;
    if (c > 0.0f && b > 0.0) return -1.0;
    float discr = b*b - c;
    if (discr < 0.0) return -1.0;
    // Special case: inside sphere, use far discriminant
    if (discr > b*b) return (-b + sqrt(discr));
    return -b - sqrt(discr);
}

TEXTURE2D(_TexTransmittanceLUT)
TEXTURE2D(_TexMultScatterLUT)

// Texture2D<float4> _TexTransmittanceLUT;
// SamplerState sampler_TexTransmittanceLUT;

// Texture2D<float4> _TexMultScatterLUT;
// SamplerState sampler_TexMultScatterLUT;

/*
 * Same parameterization here.
 */
// Distance-to-atmosphere and tangent height parameterization. Only rays
// that escape the atmosphere are stored; planet occlusion is evaluated analytically.
float AtmosphereRadiusSpanSquared()
{
    return (atmosphereRadiusMM-groundRadiusMM)*(atmosphereRadiusMM+groundRadiusMM);
}
void AtmosphereTransmittanceFromUV(float2 uv,out float radius,out float mu,out float distanceMM)
{
    float H=sqrt(AtmosphereRadiusSpanSquared());
    float rho=H*saturate(uv.y);
    radius=sqrt(groundRadiusMM*groundRadiusMM+rho*rho);
    float dmin=max(atmosphereRadiusMM-radius,0.);
    distanceMM=lerp(dmin,rho+H,saturate(uv.x));
    mu=distanceMM>1e-8?clamp((H*H-rho*rho-distanceMM*distanceMM)/(2.*radius*distanceMM),-1.,1.):1.;
}
bool AtmosphereTransmittanceUV(float3 pos,float3 sunDir,out float2 uv,out float3 boundaryT)
{
    uv=0; boundaryT=1;
    float radius=length(pos);
    if(radius<1e-6){boundaryT=0;return false;}
    float mu=clamp(dot(pos,sunDir)/radius,-1.,1.);
    // An observer above the atmosphere may look along a ray which enters it.
    if(radius>atmosphereRadiusMM)
    {
        float b=radius*mu;
        float c=(radius-atmosphereRadiusMM)*(radius+atmosphereRadiusMM);
        float disc=b*b-c;
        if(b>=0.||disc<=0.)return false;
        float entry=c/max(-b+sqrt(disc),1e-8);
        pos+=sunDir*entry;
        radius=atmosphereRadiusMM;
        mu=clamp(dot(pos,sunDir)/radius,-1.,1.);
    }
    if(radius>=atmosphereRadiusMM&&mu>=0.)return false;
    radius=max(radius,groundRadiusMM);
    float rho=sqrt(max(0.,(radius-groundRadiusMM)*(radius+groundRadiusMM)));
    if(mu<-rho/radius){boundaryT=0;return false;}
    float H=sqrt(AtmosphereRadiusSpanSquared());
    float b=radius*mu;
    float c=max(0.,(atmosphereRadiusMM-radius)*(atmosphereRadiusMM+radius));
    float root=sqrt(max(b*b+c,0.));
    float d=b>=0.?c/max(root+b,1e-8):root-b;
    float dmin=atmosphereRadiusMM-radius;
    uv=saturate(float2((d-dmin)/max(rho+H-dmin,1e-8),rho/H));
    return true;
}
bool IsPackedAtmosphereTransmittanceLUT(uint2 extent)
{
    return all(extent==uint2(2u*(uint)tLUTRes.x,(uint)tLUTRes.y));
}
// Clamp to the logical tile texel centers: no bilinear blending with the
// adjacent representation at either edge. Old 256x64 and dummy textures
// retain their original sampler contract.
float2 AtmosphereTransmittanceTileUV(float2 uv,uint2 extent,bool incident)
{
    float2 pixel=clamp(uv*tLUTRes,.5,tLUTRes-.5);
    if(incident)pixel.x+=tLUTRes.x;
    return pixel/float2(extent);
}
float3 getValFromTLUT(float2 bufferRes, float3 pos, float3 sunDir)
{
    float2 uv;float3 boundaryT;
    if(!AtmosphereTransmittanceUV(pos,sunDir,uv,boundaryT))return boundaryT;
    uint w,h;_TexTransmittanceLUT.GetDimensions(w,h);
    const uint2 extent=uint2(w,h);
    if(IsPackedAtmosphereTransmittanceLUT(extent))
        uv=AtmosphereTransmittanceTileUV(uv,extent,false);
    else uv*=tLUTRes/bufferRes;
    return SAMPLE_TEXTURE2D_LOD(_TexTransmittanceLUT,g_LinearClampSampler,uv,0).rgb;
}
// Lambertian analytic boundary at the true ground sphere, per unit solar irradiance.
// This is only a sky boundary, not a replacement for authored terrain/material lighting.
float3 AtmosphereGroundBoundary(float3 planetPos,float3 sunDir)
{
    float3 normal=normalize(planetPos);
    return AtmosphereGroundAlbedo()*saturate(dot(normal,sunDir))/PI*
        getValFromTLUT(tLUTRes,normal*groundRadiusMM,sunDir);
}
// Shared, opt-in incident sunlight for scene receivers; independent of the view transport mode.
float3 AtmosphereIncidentSunTransmission(float3 worldPos, float3 sunDir)
{
    if (_atmosphere_sun_lut_plus_one == 0u) return 1.0.xxx;
    float3 pos = AtmospherePlanetPositionMM(AtmosphereObserver(worldPos));
    float2 uv;float3 boundaryT;
    if(!AtmosphereTransmittanceUV(pos,sunDir,uv,boundaryT))return boundaryT;
    const uint index=NonUniformResourceIndex(_atmosphere_sun_lut_plus_one - 1u);
    uint w,h;g_bindless_texture2d[index].GetDimensions(w,h);
    const uint2 extent=uint2(w,h);
    if(IsPackedAtmosphereTransmittanceLUT(extent))
        uv=AtmosphereTransmittanceTileUV(uv,extent,true);
    return g_bindless_texture2d[index].SampleLevel(g_LinearClampSampler,uv,0).rgb;
}
float3 AtmosphereMainSunTransmission(float3 worldPos)
{
    float3 v = -_MainlightWorldPosition.xyz;
    float l2 = dot(v,v);
    if (_ActiveLightCount.x < 1 || !isfinite(l2) || l2 < 1e-12) return 1.0.xxx;
    return AtmosphereIncidentSunTransmission(worldPos,v*rsqrt(l2));
}
// The two adjacent logical tiles have matching coordinates. Clamp to
// their own texel centres so bilinear filtering cannot cross the seam.
// A legacy 32x32 allocation remains readable (no separate ground tile).
float2 AtmosphereMultiScattUV(float2 bufferRes, float3 pos, float3 sunDir)
{
    float height=length(pos);
    return float2(msLUTRes.x*saturate(.5+.5*dot(sunDir,pos/height)),
        msLUTRes.y*saturate((height-groundRadiusMM)/(atmosphereRadiusMM-groundRadiusMM)))/bufferRes;
}
float3 SampleAtmosphereMultiScattTile(float2 uv, uint2 extent, bool ground)
{
    const bool packed=extent.x>=2u*(uint)msLUTRes.x;
    if(ground && !packed) return 0;
    if(!packed) return SAMPLE_TEXTURE2D_LOD(_TexMultScatterLUT,g_LinearClampSampler,uv,0).rgb;
    float2 pixel=clamp(uv*msLUTRes,.5,msLUTRes-.5);
    if(ground) pixel.x+=msLUTRes.x;
    return SAMPLE_TEXTURE2D_LOD(_TexMultScatterLUT,g_LinearClampSampler,pixel/float2(extent),0).rgb;
}

float2 AtmosphereMSMomentPixel(float3 pos,float3 sun)
{
    float r=length(pos);
    return float2(.5+31.*saturate(.5+.5*dot(pos/r,sun)),
        .5+31.*sqrt(saturate((r-groundRadiusMM)/max(atmosphereRadiusMM-groundRadiusMM,1e-7))));
}
float3 AtmosphereMSLocalDirection(float3 pos,float3 sun,float3 ray)
{
    float3 up=normalize(pos),x=sun-up*dot(sun,up);
    if(dot(x,x)<1e-10)x=cross(up,abs(up.z)<.9?float3(0,0,1):float3(1,0,0));
    x=normalize(x);
    return float3(dot(ray,x),dot(ray,up),dot(ray,cross(x,up)));
}
float2 AtmosphereMSMieMoments(float g)
{
    g=clamp(g,-.95,.95);
    float g2=g*g,c=3./(2.*(2.+g2));
    return c*float2(1.6*g+.4*g*g2,4./3.*g2+2./3.*(.2+2./7.*g2+18./35.*g2*g2));
}
float3 AtmosphereMSMoment(float2 pixel,uint tile)
{
    return SAMPLE_TEXTURE2D_LOD(_TexMultScatterLUT,g_LinearClampSampler,
        (pixel+float2(32*tile,0))/float2(416,32),0).rgb;
}
// Legacy scalar closure and successive-order directional field share a texture slot.
// Returns an effective radiance so the existing transport equation retains its units.
float3 AtmosphereMultiScatterRay(float3 pos,float3 sun,float3 ray,float3 beta,float mie,float g,bool ground)
{
    uint w,h;_TexMultScatterLUT.GetDimensions(w,h);
    if(w!=416u||h!=32u)
        return SampleAtmosphereMultiScattTile(AtmosphereMultiScattUV(msLUTRes,pos,sun),uint2(w,h),ground);
    float2 pixel=AtmosphereMSMomentPixel(pos,sun);
    float3 d=AtmosphereMSLocalDirection(pos,sun,ray);
    uint off=ground?8:2;
    float3 avg=AtmosphereMSMoment(pixel,ground?1:0);
    float3 m=3.*(AtmosphereMSMoment(pixel,off)*d.x+AtmosphereMSMoment(pixel,off+1)*d.y);
    float3 q=7.5*(AtmosphereMSMoment(pixel,off+2)*(d.x*d.x-d.z*d.z)+
        AtmosphereMSMoment(pixel,off+3)*(d.y*d.y-d.z*d.z)+2.*AtmosphereMSMoment(pixel,off+4)*d.x*d.y);
    float2 ph=AtmosphereMSMieMoments(g);
    return (beta*max(0.,avg+.1*q)+mie*max(0.,avg+ph.x*m+ph.y*q))/max(beta+mie,1e-12);
}
bool AtmosphereMSIsIterated()
{
    uint w,h;_TexMultScatterLUT.GetDimensions(w,h);return w==416u&&h==32u;
}
float3 AtmosphereGroundBoundaryFull(float3 pos,float3 sun)
{
    float3 L=AtmosphereGroundBoundary(pos,sun);
    if(AtmosphereMSIsIterated())L+=AtmosphereMSMoment(float2(AtmosphereMSMomentPixel(pos,sun).x,.5),7);
    return L;
}


float3 getValFromMultiScattLUT(float2 bufferRes, float3 pos, float3 sunDir)
{
    uint w,h;_TexMultScatterLUT.GetDimensions(w,h);
    if(w==416u&&h==32u)return AtmosphereMSMoment(AtmosphereMSMomentPixel(pos,sunDir),0);
    return SampleAtmosphereMultiScattTile(AtmosphereMultiScattUV(bufferRes,pos,sunDir),uint2(w,h),false);
}


TEXTURE2D(_TexSkyViewLUT)
//返回最终的大气散射颜色

float AtmosphereSkyHorizonElevation(float3 observer){return -AtmosphereHorizonDip(observer);}
float AtmosphereSkyElevationFromV(float v,float3 observer)
{
    float horizon=AtmosphereSkyHorizonElevation(observer);
    float q=2.*saturate(v)-1.;
    return q>=0.?horizon+q*q*(.5*PI-horizon):horizon-q*q*(.5*PI+horizon);
}
float AtmosphereSkyVFromElevation(float elevation,float3 observer)
{
    float horizon=AtmosphereSkyHorizonElevation(observer);
    float v=elevation>=horizon
        ?.5+.5*sqrt(saturate((elevation-horizon)/(.5*PI-horizon)))
        :.5-.5*sqrt(saturate((horizon-elevation)/(.5*PI+horizon)));
    // Do not interpolate between sky rays and rays terminated by the planet.
    float halfTexel=.5/skyLUTRes.y;
    return elevation>=horizon?clamp(v,.5+halfTexel,1.-halfTexel):clamp(v,halfTexel,.5-halfTexel);
}
float3 getValFromSkyLUT(float3 rayDir,float3 sunDir,float3 observer)
{
    float3 up=AtmosphereLocalUp(observer);
    float elevation=asin(clamp(dot(rayDir,up),-1.,1.));
    float3 projectedDir=rayDir-up*dot(rayDir,up);
    float3 right=cross(sunDir,up);
    float azimuth=0.;
    if(dot(projectedDir,projectedDir)>1e-10&&dot(right,right)>1e-10)
        azimuth=atan2(dot(projectedDir,right),dot(projectedDir,cross(up,right)));
    float2 uv=float2((azimuth+PI)/(2.*PI),AtmosphereSkyVFromElevation(elevation,observer));
    return SAMPLE_TEXTURE2D_LOD(_TexSkyViewLUT,g_LinearClampSampler,uv,0).rgb;
}

// Fixed reference LUT for legacy cloud ambient and IBL consumers.
float3 getValFromSkyLUT(float3 rayDir,float3 sunDir)
{
    return getValFromSkyLUT(rayDir,sunDir,AtmosphereReferenceObserver());
}
#endif//__ATMOSPHERE_COMMON_H__