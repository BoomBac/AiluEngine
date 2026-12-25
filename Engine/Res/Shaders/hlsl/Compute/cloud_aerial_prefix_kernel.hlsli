#include "../cloud_aerial_prefix.hlsli"
#include "../height_fog_common.hlsli"

RWTexture3D<float4> _CloudAerialLOut;
RWTexture3D<float4> _CloudAerialTOut;
RWTexture2D<float4> _M4SkyDeltaLOut;
RWTexture2D<float4> _M4SkyDeltaTOut;
Texture2D<float4> _M4SolarAtlas;
Texture2D<float4> _M4GroundVisibility;
RWTexture2D<float4> _M4GroundVisibilityOutput;
#include "../cloud_solar_visibility.hlsli"
#include "m4_cloud_transport_trial.hlsli"
#include "m4_cloud_approx_transport.hlsli"

// Ground diffuse comes from a hemisphere of ground locations, not the
// single direct solar ray at the receiver. Bake this broad low-frequency
// visibility once per view instead of tracing 12 rays at every air step.
// Local north-pole tangent atlas. Lift sampling locations to their radial
// planet height, instead of pretending that all ground lies on world Y=0.
float3 M4PlanetSurfaceAtXZ(float2 xz,float altitude)
{
    float3 anchor=AtmosphereAnchor();
    float r=AtmosphereGroundRadius()+altitude;
    float q=dot(xz-anchor.xz,xz-anchor.xz);
    float y=anchor.y+altitude-q/max(r+sqrt(max(r*r-q,0.)),1.);
    return float3(xz.x,y,xz.y);
}
float M4GroundVisibilityAtHeight(float2 xz,float y)
{
    float sum=0,weight=0;
    float3 beta,ext;float mie;
    getScatteringValuesWithMedium(AtmospherePlanetPositionMM(AtmosphereObserver(M4PlanetSurfaceAtXZ(xz,y))),
        _M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);
    const float sigma=dot(ext,float3(.2126,.7152,.0722))*1e-6;
    [unroll] for(uint i=0;i<12;i++)
    {
        const float mu=(float(i)+.5)/12.;
        const float a=float(i)*2.39996323;
        const float dist=y/mu;
        const float2 offset=float2(cos(a),sin(a))*sqrt(max(1.-mu*mu,0.))*dist;
        const float w=exp(-sigma*dist);
        const float3 ground=M4PlanetSurfaceAtXZ(xz+offset,0.);
        sum+=w*SampleCloudSolarVisibility(_M4SolarAtlas,ground,_M4SolarU,_M4SolarV,_M4SolarBounds.y);
        weight+=w;
    }
    return sum/max(weight,1e-6);
}

[numthreads(8,8,1)]
void M4GroundIndirectBake(uint3 id:SV_DispatchThreadID)
{
    uint w,h;_M4GroundVisibilityOutput.GetDimensions(w,h);
    if(id.x>=w||id.y>=h)return;
    if(_M4SolarBounds.x<=0||_M4SolarBounds.y<=0||abs(_M4SolarU.x)<1e-10||abs(_M4SolarV.z)<1e-10)
    {
        _M4GroundVisibilityOutput[id.xy]=1;
        return;
    }
    const float2 uv=(float2(id.xy)+.5)/float2(w,h);
    const float y0=AtmosphereAnchor().y;
    const float2 xz=float2((uv.x-_M4SolarU.w-y0*_M4SolarU.y)/_M4SolarU.x,(uv.y-_M4SolarV.w-y0*_M4SolarV.y)/_M4SolarV.z);
    const float top=_M4SolarBounds.y;
    float4 v;
    v.x=SampleCloudSolarVisibility(_M4SolarAtlas,M4PlanetSurfaceAtXZ(xz,0.),_M4SolarU,_M4SolarV,top);
    v.y=M4GroundVisibilityAtHeight(xz,top*.25);
    v.z=M4GroundVisibilityAtHeight(xz,top*.5);
    v.w=M4GroundVisibilityAtHeight(xz,top);
    _M4GroundVisibilityOutput[id.xy]=saturate(v);
}

float SampleM4GroundVisibility(float3 p)
{
    const float y0=AtmosphereAnchor().y;
    const float2 uv=float2(p.x*_M4SolarU.x+_M4SolarU.w+y0*_M4SolarU.y,p.z*_M4SolarV.z+_M4SolarV.w+y0*_M4SolarV.y);
    if(any(uv<0)||any(uv>1)||!all(isfinite(uv)))return 1;
    const float4 v=_M4GroundVisibility.SampleLevel(g_LinearClampSampler,uv,0);
    const float h=saturate(AtmosphereHeight(p)/max(_M4SolarBounds.y,1.));
    const float a=h<.25?lerp(v.x,v.y,h*4.):h<.5?lerp(v.y,v.z,(h-.25)*4.):lerp(v.z,v.w,(h-.5)*2.);
    // Fade to the unoccluded solution near/outside the finite ground atlas.
    const float2 margin=min(uv,1.-uv)/max(abs(float2(_M4SolarU.x,_M4SolarV.z)),1e-10);
    return lerp(1.,saturate(a),smoothstep(0.,450.,min(margin.x,margin.y)));
}


[numthreads(8,8,1)]
void CloudAerialPrefix(uint3 id : SV_DispatchThreadID)
{
    uint w,h,n;
    _CloudAerialLOut.GetDimensions(w,h,n);
    if (id.x>=w || id.y>=h) return;
    float2 uv=(float2(id.xy)+0.5)/float2(w,h);
    float3 ray=CloudAirRay(uv);
    float cosine=max(mul(_MatrixV,float4(ray,0)).z,0.001);
    float start_z=CloudAirStartZ(_CloudAerialHasFog>0.5);
    float3 observer=AtmosphereObserver(_CameraPos.xyz);
    AtmosphereRayDomain domain=AtmosphereDomain(observer,ray);
    float3 origin=AtmospherePlanetPositionMM(observer);
    float t_atmos=domain.end_m*1e-6;
    float3 sun;
    bool has_sun=TrialCloudSun(sun);
    float mu=dot(ray,sun), phase_r=getRayleighPhase(-mu),phase_m=getMiePhaseWithG(mu,_AtmosphereDensity.w);
    float3 L=0,T=1;
    _CloudAerialLOut[uint3(id.xy,0)]=float4(L,0);
    _CloudAerialTOut[uint3(id.xy,0)]=float4(T,1);
    float a=min(max(CloudAirSliceZ(0,start_z)/cosine,domain.start_m)*1e-6,t_atmos);
    [loop] for(uint k=1;k<n;k++)
    {
        float b=min(CloudAirSliceZ(float(k)/(n-1),start_z)*1e-6/cosine,t_atmos);
        if (b>a)
        {
            float3 p=origin+ray*((a+b)*0.5);
            float3 beta_r,ext;
            float beta_m;
            getScatteringValuesWithMedium(p,_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta_r,beta_m,ext);
            float3 j=0;
            if (has_sun)
            {
                float3 sun_t=getValFromTLUT(tLUTRes,p,sun);
                float3 ms=AtmosphereMultiScatterRay(p,sun,ray,beta_r,beta_m,_AtmosphereDensity.w,false);
                j=((beta_r*phase_r+beta_m*phase_m)*sun_t+(beta_r+beta_m)*ms)*max(_MainlightColor,0)*max(g_EnvironmentIntensity,0);
            }
            float3 step_t=exp(-ext*(b-a));
            L+=T*j*AtmosphereSegmentIntegral(ext,b-a);
            T*=step_t;
        }
        _CloudAerialLOut[uint3(id.xy,k)]=float4(L,0);
        _CloudAerialTOut[uint3(id.xy,k)]=float4(T,1);
        a=max(a,b);
    }
}

#include "../m4_unified_air.hlsli"
Texture3D<float4> _M4LocalFog; // RGB source function, A = extinction / metre.
[numthreads(8,8,1)]
void M4UnifiedAirPrefix(uint3 id:SV_DispatchThreadID)
{
    uint w,h,n;_CloudAerialLOut.GetDimensions(w,h,n);
    if(id.x>=w||id.y>=h)return;
    float2 uv=(float2(id.xy)+.5)/float2(w,h);
    float3 ray=CloudAirRay(uv);
    float cosine=max(mul(_MatrixV,float4(ray,0)).z,.001);
    float3 ro=_CameraPos.xyz,observer=AtmosphereObserver(ro),ar=AtmospherePlanetPositionMM(observer);
    AtmosphereRayDomain domain=AtmosphereDomain(observer,ray);
    float start=domain.start_m,end=domain.end_m;
    const float prefixFar=M4AirFar();
    float nearEnd=min(end,start+30000.);
    uint nnear=(uint)clamp(ceil((nearEnd-start)/125.),1.,384.);
    float tangent=clamp(-dot(AtmosphereCentreRelative(observer),ray),nearEnd,end);
    uint nfar=end>nearEnd?64u:0u;
    float3 sun;bool hasSun=TrialCloudSun(sun);
    float mu=dot(ray,sun),pm=getMiePhaseWithG(mu,_AtmosphereDensity.w),pr=getRayleighPhase(-mu);
    float2 recv=0;bool hasRecv=_M4SolarBounds.x>0&&sun.y>.05&&CloudSphereInterval(ro,ray,_M4SolarBounds.y,recv);
    uint fw,fh,fd;_M4LocalFog.GetDimensions(fw,fh,fd);
    // Local fog is ground-world content, not a planetary exterior medium.
    bool hasLocal=_CloudAerialHasFog>.5&&_volumetric_fog_far>_ProjectionParams.y&&start<=0.;
    float fogNear=_ProjectionParams.y/cosine, fogFar=_volumetric_fog_far/cosine;
    float fogRatio=hasLocal?fogFar/fogNear:1.;
    // If near Froxels are unavailable (e.g. an orbital ray enters the atmosphere
    // after the camera), the analytic medium begins at actual atmosphere entry.
    float heightStart=max(start,hasLocal?fogFar:fogNear);
    float heightEnd=min(end,_HeightFogParams.z/cosine);
    bool hasHeight=HybridHeightFogEnabled()&&heightEnd>heightStart;
    uint msW,msH;_TexMultScatterLUT.GetDimensions(msW,msH);
    const bool hasGround=_M4SolarBounds.z>0 && msW>=2u*(uint)msLUTRes.x;
    float3 L=0,T=1,clearT=1,deltaL=0;
    uint next=1,air=0,fog=0;
    float a=min(start,end);
    _CloudAerialLOut[uint3(id.xy,0)]=float4(0,0,0,0);
    _CloudAerialTOut[uint3(id.xy,0)]=float4(1,1,1,1);
    // Merge atmosphere quadrature intervals and local froxel boundaries.
    // Both media are summed in the RTE before integrating (not layered as two fogs).
    [loop]for(uint iteration=0;iteration<nnear+nfar+fd+8u && a<end; ++iteration)
    {
        float airEnd;
        if(air<nnear) airEnd=lerp(start,nearEnd,float(air+1)/nnear);
        else if(air<nnear+nfar){
            uint k=air-nnear+1;
            if(tangent>nearEnd && tangent<end)
            {
                float u=float(k<=nfar/2?k:k-nfar/2)/(nfar/2);
                float q=.5-.5*cos(PI*u);
                airEnd=k<=nfar/2?lerp(nearEnd,tangent,q):lerp(tangent,end,q);
            }
            else {float u=float(k)/nfar;float q=domain.ground?.5-.5*cos(PI*u):u*u;airEnd=lerp(nearEnd,end,q);}
        }
        else airEnd=end;
        float localEnd=end;
        bool inLocal=hasLocal&&a>=fogNear&&a<fogFar&&fog<fd;
        if(hasLocal&&a<fogNear) localEnd=fogNear;
        else if(inLocal) localEnd=fogNear*pow(fogRatio,float(fog+1)/fd);
        float b=min(end,min(airEnd,localEnd));
        // Preserve exact ownership of the near and far height fog ranges.
        if(hasHeight&&a<heightStart) b=min(b,heightStart);
        else if(hasHeight&&a<heightEnd) b=min(b,heightEnd);
        bool inHeight=hasHeight&&a>=heightStart&&a<heightEnd;
        if(b<=a){
            if(airEnd<=a)++air;
            if(inLocal&&localEnd<=a)++fog;
            continue;
        }
        float3 pos=ar+ray*((a+b)*.5e-6),beta,ext;float mie;
        getScatteringValuesWithMedium(pos,_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);
        float vis=1,shadowedFraction=0;
        float3 receiver=0;
        if(hasRecv){
            float lo=max(a,recv.x),hi=min(b,recv.y);
            if(hi>lo){
                receiver=ro+ray*((lo+hi)*.5);
                float v=SampleCloudSolarVisibility(_M4SolarAtlas,receiver,_M4SolarU,_M4SolarV,_M4SolarBounds.y);
                shadowedFraction=saturate((hi-lo)/(b-a));
                vis=lerp(1,v,shadowedFraction);
            }
        }
        float3 j=0,jClear=0,extClear=ext;
        if(hasSun){
            const float3 sunT=getValFromTLUT(tLUTRes,pos,sun);
            float3 ms=AtmosphereMultiScatterRay(pos,sun,ray,beta,mie,_AtmosphereDensity.w,false);
            const float3 sunScale=max(_MainlightColor,0)*max(g_EnvironmentIntensity,0);
            jClear=AtmosphereScatteringSource(beta,mie,pr,pm,sunT,1.,ms)*sunScale;
            // Do not subtract ground multiple scattering in default direct-only mode.
            if(hasGround && shadowedFraction>0 && _M4TransportMode>.5 && _M4TransportMode<2.5)
            {
                const float3 ground=min(ms,AtmosphereMultiScatterRay(pos,sun,ray,beta,mie,_AtmosphereDensity.w,true));
                const float groundVis=SampleM4GroundVisibility(receiver);
                ms=max(ms-ground*(1.-groundVis)*shadowedFraction,0);
            }
            float3 cloudMie=0,cloudRayleigh=0;float skyVis=1,fieldFade=0;
            if(_M4TransportMode>2.5){ M4ALookup(ro+ray*((a+b)*.5),ray,cloudMie,cloudRayleigh,fieldFade); } else if(_M4TransportMode>.5 && shadowedFraction>0){
                M4TLookup(receiver,ray,cloudMie,cloudRayleigh,skyVis,fieldFade);
                fieldFade*=shadowedFraction;
                // Experimental air-only visibility correction, never remove the separately accounted ground term.
                if(_M4TransportMode>1.5 && hasGround){
                    const float3 groundOnly=min(ms,AtmosphereMultiScatterRay(pos,sun,ray,beta,mie,_AtmosphereDensity.w,true));
                    ms=max(ms-max(ms-groundOnly,0)*(1-skyVis)*fieldFade,0);
                }
            }
            j=(AtmosphereScatteringSource(beta,mie,pr,pm,sunT,vis,ms)+
                (beta*cloudRayleigh+mie*cloudMie)*fieldFade)*sunScale;
            if(_M4TransportMode>2.5)j=max(0.,j);
        }
        if(inLocal){
            float4 local=_M4LocalFog.SampleLevel(g_LinearClampSampler,float3(uv.x,1-uv.y,(fog+.5)/fd),0);
            float sigma=max(local.a,0.)*1e6; // local per metre -> per megametre
            ext+=sigma; j+=max(local.rgb,0.)*sigma;
        }
        if(inHeight)
        {
            // Height fog optical depth is scalar; convert its average extinction
            // from per metre to per megametre for the summed RTE coefficients.
            float sigma=HeightFogSegmentTau(observer,ray,a,b)*1e6/max(b-a,1e-6);
            ext+=sigma;
            j+=HeightFogFarLighting(observer+ray*((a+b)*.5),ray,vis)*sigma;
        }
        [loop]while(next<n&&start+M4AirSlice(next,n,prefixFar)<=b){
            float ds=max(start+M4AirSlice(next,n,prefixFar)-a,0.)*1e-6;
            float3 st=exp(-ds*ext);
            float3 part=L+T*j*AtmosphereSegmentIntegral(ext,ds);
            _CloudAerialLOut[uint3(id.xy,next)]=float4(part,0);
            _CloudAerialTOut[uint3(id.xy,next)]=float4(T*st,1);
            ++next;
        }
        const float ds=(b-a)*1e-6;
        float3 st=exp(-ds*ext);
        float3 segment=T*j*AtmosphereSegmentIntegral(ext,ds);
        // Exact paired source integral, not an exposure/color fit. With no
        // cloud or local medium the signed difference is identically zero.
        if(inLocal || inHeight || any(clearT!=T))
        {
            deltaL+=segment-clearT*jClear*AtmosphereSegmentIntegral(extClear,ds);
            clearT*=exp(-ds*extClear);
        }
        else
        {
            deltaL+=T*(j-jClear)*AtmosphereSegmentIntegral(ext,ds);
            clearT*=st;
        }
        L+=segment;T*=st;
        if(b>=airEnd)++air;
        if(inLocal&&b>=localEnd)++fog;
        a=b;
    }
    [loop]while(next<n){_CloudAerialLOut[uint3(id.xy,next)]=float4(L,0);_CloudAerialTOut[uint3(id.xy,next)]=float4(T,1);++next;}
    _M4SkyDeltaLOut[id.xy]=float4(deltaL,0);
    _M4SkyDeltaTOut[id.xy]=float4(T-clearT,0);
}
