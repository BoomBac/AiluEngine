
// Experimental successive-order atmosphere transport, per unit solar irradiance.
// Two fields: previous order and cumulative moments. Each field has 13 horizontal tiles:
// 0,1 total/ground-tag L0; 2..6 total Mx,My,Qxx,Qyy,Qxy; 7 Lambert diffuse boundary;
// 8..12 ground-tag moments. Mirror symmetry removes all odd-Z coefficients.
Texture2D<float4> _MSPrevious;
RWTexture2D<float4> _MSNext;
groupshared float3 msShared[13][192];

float3 MSPrev(float2 pixel,uint tile)
{
    return _MSPrevious.SampleLevel(g_LinearClampSampler,(pixel+float2(32*tile,0))/float2(832,32),0).rgb;
}
float3 MSPreviousSource(float3 pos,float3 sun,float3 d,float3 beta,float mie,bool ground)
{
    float2 pixel=AtmosphereMSMomentPixel(pos,sun);
    float3 local=AtmosphereMSLocalDirection(pos,sun,d);
    uint off=ground?8:2;
    float3 avg=MSPrev(pixel,ground?1:0);
    float3 m=3.*(MSPrev(pixel,off)*local.x+MSPrev(pixel,off+1)*local.y);
    float3 q=7.5*(MSPrev(pixel,off+2)*(local.x*local.x-local.z*local.z)+
        MSPrev(pixel,off+3)*(local.y*local.y-local.z*local.z)+2.*MSPrev(pixel,off+4)*local.x*local.y);
    float2 ph=AtmosphereMSMieMoments(_AtmosphereDensity.w);
    return beta*max(0.,avg+.1*q)+mie*max(0.,avg+ph.x*m+ph.y*q);
}
void MSOrderRun(CSInput input,bool first)
{
    // High-quality orders can be generated a disjoint row stripe at a time.
    // Read only the fully finished previous order; do not publish partial rows.
    const uint2 id=input.GroupID.xy+uint2(0u,(uint)_AtmosphereMSWork.x);
    const uint lane=input.GroupIndex;
    const float mu=2.*id.x/31.-1.;
    const float hh=pow(id.y/31.,2.)*AtmosphereTopHeight();
    const float3 pos=float3(0.,groundRadiusMM+hh*1e-6,0.);
    const float3 sun=float3(sqrt(max(0.,1.-mu*mu)),mu,0.);
    const float dy=2.*(input.GroupThreadID.y+.5)/12.-1.;
    const float phi=2.*PI*(input.GroupThreadID.x+.5)/16.;
    const float3 d=float3(sqrt(1.-dy*dy)*cos(phi),dy,sqrt(1.-dy*dy)*sin(phi));
    const AtmosphereRayDomain domain=AtmosphereDomain(float3(0,max(hh,.02),0),d);
    const float span=max(domain.end_m-domain.start_m,0.)*1e-6;
    float3 L=0,G=0,T=1;
    float pr=getRayleighPhase(dot(d,sun)),pm=getMiePhaseWithG(dot(d,sun),_AtmosphereDensity.w);
    [loop] for(uint k=0;k<32;k++)
    {
        float t,ds;AtmosphereQuadratureSegment(k,32.,span,t,ds);
        float3 q=pos+d*t,beta,ext;float mie;
        getScatteringValuesWithMedium(q,_AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);
        float3 j=0,jg=0;
        if(first) j=(beta*pr+mie*pm)*getValFromTLUT(tLUTRes,q,sun);
        else {j=MSPreviousSource(q,sun,d,beta,mie,false);jg=min(j,MSPreviousSource(q,sun,d,beta,mie,true));}
        float3 integral=T*AtmosphereSegmentIntegral(ext,ds);
        L+=integral*j;G+=integral*jg;T*=exp(-ext*ds);
    }
    if(domain.ground)
    {
        float3 q=normalize(pos+d*span)*groundRadiusMM;
        float3 bounce=first?AtmosphereGroundBoundary(q,sun):MSPrev(AtmosphereMSMomentPixel(q,sun),7);
        L+=T*bounce;G+=T*bounce;
    }
    float b[5]={d.x,d.y,d.x*d.x-1./3.,d.y*d.y-1./3.,d.x*d.y};
    msShared[0][lane]=L;msShared[1][lane]=G;msShared[7][lane]=id.y==0?L*(4.*AtmosphereGroundAlbedo()*max(d.y,0.)):0.;
    [unroll]for(uint k=0;k<5;k++){msShared[2+k][lane]=L*b[k];msShared[8+k][lane]=G*b[k];}
    GroupMemoryBarrierWithGroupSync();
    // 192 lanes = 3*64, then ordinary power-of-two reduction.
    if(lane<64){[unroll]for(uint k=0;k<13;k++)msShared[k][lane]+=msShared[k][lane+64]+msShared[k][lane+128];}
    GroupMemoryBarrierWithGroupSync();
    [unroll]for(uint n=32;n>0;n>>=1)
    {
        if(lane<n){[unroll]for(uint k=0;k<13;k++)msShared[k][lane]+=msShared[k][lane+n];}
        GroupMemoryBarrierWithGroupSync();
    }
    if(lane<13)
    {
        uint2 at=id+uint2(32*lane,0);
        float3 value=msShared[lane][0]/192.;
        _MSNext[at]=float4(value,1.);
        float3 accum=first?value:value+_MSPrevious.Load(int3(at+uint2(416,0),0)).rgb;
        _MSNext[at+uint2(416,0)]=float4(accum,1.);
    }
}
[numthreads(16,12,1)]
void MSOrderFirst(CSInput input){MSOrderRun(input,true);}
[numthreads(16,12,1)]
void MSOrderNext(CSInput input){MSOrderRun(input,false);}
[numthreads(16,16,1)]
void MSFinalize(CSInput input)
{
    uint2 at=input.DispatchThreadID.xy;
    if(at.x<416&&at.y<32)_MultScatterLUT[at]=_MSPrevious.Load(int3(at+uint2(416,0),0));
}

