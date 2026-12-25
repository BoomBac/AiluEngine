#ifndef AILU_CLOUD_IBL_PROBE_AIR
#define AILU_CLOUD_IBL_PROBE_AIR
// Verification path; no per-view fog froxel, depth, post, view history, or view-centered atlas.
// Integrates real direct solar visibility at each quadrature point from the same cloud density.
// Clear atmosphere higher-order multiple-scattering LUT is unchanged (not a cloudy multiple-scatter solver).
void CloudProbeAirPrefixes(float3 origin,float3 ray,AtmosphereRayDomain domain,float dc,
                          out float3 lf,out float3 tf,out float3 le,out float3 te)
{
    lf=0;tf=1;le=0;te=1;
    const float end=domain.end_m;
    float a=max(0.,domain.start_m);
    if(end<=a)return;
    float split=clamp(dc,a,end);
    const float3 ar=AtmospherePlanetPositionMM(AtmosphereObserver(origin));
    float3 sun;bool hasSun=TrialCloudSun(sun);
    float pr=getRayleighPhase(-dot(ray,sun)),pm=getMiePhaseWithG(dot(ray,sun),_AtmosphereDensity.w);
    // Hold integration nodes fixed across clear/cloud and T=1. Insert the opacity centroid
    // inside a cell analytically, using its same source and extinction (no step-grid jump).
    const uint n=64u;
    const float nearEnd=min(a+30000.,end);
    [loop] for(uint i=0;i<n;++i){
        float u0=float(i%32u)/32.,u1=float(i%32u+1u)/32.;
        float aa=i<32?lerp(a,nearEnd,u0):lerp(nearEnd,end,u0*u0);
        float bb=i<32?lerp(a,nearEnd,u1):lerp(nearEnd,end,u1*u1);
        if(bb<=aa)continue;
        float dm=(aa+bb)*.5,ds=(bb-aa)*1e-6;
        float3 pos=ar+ray*(dm*1e-6),beta,ext;float mie;
        getScatteringValuesWithMedium(pos,_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);
        float3 j=0;
        if(hasSun){
            float3 vis=1;
            if(_CloudProbeControls.x>0 && _CloudProbeControls.y>0 && sun.y>0){
                const float len=IntegrateTrialCloudSolarDensity(origin+ray*dm,sun,8u,false);
                vis=exp(-TrialCloudExtinction()*len);
            }
            float3 st=getValFromTLUT(tLUTRes,pos,sun);
            float3 ms=AtmosphereMultiScatterRay(pos,sun,ray,beta,mie,_AtmosphereDensity.w,false);
            j=((beta*pr+mie*pm)*st*vis+(beta+mie)*ms)*max(_MainlightColor,0);
        }
        const float frontDs=clamp(split-aa,0.,bb-aa)*1e-6;
        if(frontDs>0){lf+=tf*j*AtmosphereSegmentIntegral(ext,frontDs);tf*=exp(-ext*frontDs);}
        le+=te*j*AtmosphereSegmentIntegral(ext,ds);
        te*=exp(-ext*ds);
    }
}
#endif
