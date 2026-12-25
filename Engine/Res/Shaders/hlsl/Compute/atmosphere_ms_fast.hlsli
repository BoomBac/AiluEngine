
// Budgeted candidate: 96 directions, 24 quadrature steps, six orders.
// The first two incident fields retain L2; after that only the isotropic
// component is transported. Accumulated low-order directional terms remain.
groupshared float3 msFastShared[13][24];
groupshared uint msFastWaveCount;
void MSFastOrderRun(CSInput input,bool first,bool inDirectional,bool outDirectional)
{
    uint2 id=input.GroupID.xy;uint lane=input.GroupIndex;
    float mu=2.*id.x/31.-1.;
    float hh=pow(id.y/31.,2.)*AtmosphereTopHeight();
    float3 pos=float3(0.,groundRadiusMM+hh*1e-6,0.);
    float3 sun=float3(sqrt(max(0.,1.-mu*mu)),mu,0.);
    float dy=2.*(input.GroupThreadID.y+.5)/12.-1.;
    float phi=2.*PI*(input.GroupThreadID.x+.5)/8.;
    float3 d=float3(sqrt(1.-dy*dy)*cos(phi),dy,sqrt(1.-dy*dy)*sin(phi));
    AtmosphereRayDomain domain=AtmosphereDomain(float3(0,max(hh,.02),0),d);
    float span=max(domain.end_m-domain.start_m,0.)*1e-6;
    float3 L=0,G=0,T=1;
    float pr=getRayleighPhase(dot(d,sun)),pm=getMiePhaseWithG(dot(d,sun),_AtmosphereDensity.w);
    [loop]for(uint k=0;k<24;k++)
    {
        float t,ds;AtmosphereQuadratureSegment(k,24.,span,t,ds);
        float3 q=pos+d*t,beta,ext;float mie;
        getScatteringValuesWithMedium(q,_AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);
        float3 j=0,jg=0;
        if(first)j=(beta*pr+mie*pm)*getValFromTLUT(tLUTRes,q,sun);
        else if(inDirectional){j=MSPreviousSource(q,sun,d,beta,mie,false);jg=min(j,MSPreviousSource(q,sun,d,beta,mie,true));}
        else{
            float2 pixel=AtmosphereMSMomentPixel(q,sun);
            j=(beta+mie)*max(0.,MSPrev(pixel,0));jg=min(j,(beta+mie)*max(0.,MSPrev(pixel,1)));
        }
        float3 integral=T*AtmosphereSegmentIntegral(ext,ds);
        L+=integral*j;G+=integral*jg;T*=exp(-ext*ds);
    }
    if(domain.ground){
        float3 q=normalize(pos+d*span)*groundRadiusMM;
        float3 bounce=first?AtmosphereGroundBoundary(q,sun):MSPrev(AtmosphereMSMomentPixel(q,sun),7);
        L+=T*bounce;G+=T*bounce;
    }
    if(lane==0)msFastWaveCount=0;
    GroupMemoryBarrierWithGroupSync();
    uint wi=0;
    if(WaveIsFirstLane())InterlockedAdd(msFastWaveCount,1,wi);
    wi=WaveReadLaneFirst(wi);
    float3 sum[13];
    sum[0]=WaveActiveSum(L);sum[1]=WaveActiveSum(G);
    sum[7]=WaveActiveSum(id.y==0?L*(4.*AtmosphereGroundAlbedo()*max(d.y,0.)):0.);
    float b[5]={d.x,d.y,d.x*d.x-1./3.,d.y*d.y-1./3.,d.x*d.y};
    [unroll]for(uint k=0;k<5;k++){
        sum[2+k]=outDirectional?WaveActiveSum(L*b[k]):0.;
        sum[8+k]=outDirectional?WaveActiveSum(G*b[k]):0.;
    }
    if(WaveIsFirstLane()){[unroll]for(uint k=0;k<13;k++)msFastShared[k][wi]=sum[k];}
    GroupMemoryBarrierWithGroupSync();
    if(lane<13){
        float3 value=0;
        [loop]for(uint k=0;k<msFastWaveCount;k++)value+=msFastShared[lane][k];
        value/=96.;
        uint2 at=id+uint2(32*lane,0);
        _MSNext[at]=float4(value,1.);
        _MSNext[at+uint2(416,0)]=float4(first?value:value+_MSPrevious.Load(int3(at+uint2(416,0),0)).rgb,1.);
    }
}
[numthreads(8,12,1)] void MSFastFirst(CSInput i){MSFastOrderRun(i,true,false,true);}
[numthreads(8,12,1)] void MSFastDirectional(CSInput i){MSFastOrderRun(i,false,true,true);}
[numthreads(8,12,1)] void MSFastToScalar(CSInput i){MSFastOrderRun(i,false,true,false);}
[numthreads(8,12,1)] void MSFastScalar(CSInput i){MSFastOrderRun(i,false,false,false);}

