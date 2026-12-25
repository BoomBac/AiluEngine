#ifndef AILU_M4_CLOUD_TRANSPORT_TRIAL
#define AILU_M4_CLOUD_TRANSPORT_TRIAL
// Opt-in trial: low-frequency cloud density, solar/ground light transport and
// preconvolved incident radiance. Atmosphere itself is intentionally unchanged.
static const uint3 kM4TDims=uint3(64,32,64);
static const uint kM4TG=20u,kM4TGround=48u,kM4TF=32u,kM4TH=4u,kM4TDirs=48u,kM4TO=8u;
Texture3D<float4> _M4TransportDensity;
Texture3D<float4> _M4TransportSolar;
Texture3D<float4> _M4TransportGroundSource;
Texture2D<float4> _M4TransportGroundCloud;
Texture3D<float4> _M4TransportIncident;
Texture2D<float4> _M4TransportWeights;
RWTexture2D<float4> _M4TransportWeightsOut;
Texture3D<float4> _M4CloudTransportField;
RWTexture3D<float4> _M4TransportDensityOut;
RWTexture3D<float4> _M4TransportSolarOut;
RWTexture3D<float4> _M4TransportGroundSourceOut;
RWTexture2D<float4> _M4TransportGroundCloudOut;
RWTexture3D<float4> _M4TransportIncidentOut;
RWTexture3D<float4> _M4CloudTransportFieldOut;
float2 M4TXZLo(){return float2(-_M4SolarU.w/_M4SolarU.x,-_M4SolarV.w/_M4SolarV.z);}
float2 M4TXZExtent(){return 1./abs(float2(_M4SolarU.x,_M4SolarV.z));}
float3 M4TLo(){float2 q=M4TXZLo();return float3(q.x,max(0.,_height-200.),q.y);}
float3 M4THi(){float2 q=M4TXZLo()+M4TXZExtent();return float3(q.x,_height+_thickness+200.,q.y);}
float3 M4TCoeff(){return max(TrialCloudExtinction(),1e-8);}
float3 M4TAlbedo(){return saturate(max(_Scattering,0.)*kTrialCloudCoefficientToPerMeter/M4TCoeff());}
float2 M4TBox(float3 p,float3 d){
    float3 safe=lerp(-1.,1.,step(0.,d))*max(abs(d),1e-7);
    float3 a=(M4TLo()-p)/safe,b=(M4THi()-p)/safe,l=min(a,b),h=max(a,b);
    return float2(max(0.,max(l.x,max(l.y,l.z))),min(h.x,min(h.y,h.z)));
}
float3 M4TUVW(float3 p){return (p-M4TLo())/max(M4THi()-M4TLo(),1.);}
float M4TDensity(float3 p){float3 u=M4TUVW(p);return any(u<0.)||any(u>1.)?0.:max(0.,_M4TransportDensity.SampleLevel(g_LinearClampSampler,u,0).x);}
float M4TDensityLength(float3 p,float3 d,float tEnd){
    float2 b=M4TBox(p,d);float t=b.x,hi=min(tEnd,b.y),sum=0;
    if(hi<=t)return 0;
    float3 lo=M4TLo(),cell=(M4THi()-lo)/float3(kM4TDims),safe=lerp(-1.,1.,step(0.,d))*max(abs(d),1e-7);
    [loop]for(uint k=0;k<164u&&t<hi-.001&&dot(M4TCoeff(),kTrialCloudLuminance)*sum<24.;k++){
        int3 c=clamp((int3)floor((p+d*(t+.004)-lo)/cell),0,int3(kM4TDims)-1);
        float3 edge=lo+(float3(c)+step(0.,d))*cell;
        float3 nx=(edge-p)/safe;nx=lerp(nx,1e20,1.-step(1e-7,abs(d)));
        float q=min(hi,min(nx.x,min(nx.y,nx.z)));
        if(q<=t+.0001){t+=.02;continue;}
        sum+=max(0.,_M4TransportDensity.Load(int4(c,0)).x)*(q-t);t=q;
    }
    return sum;
}
float3 M4TPlanet(float3 p){return AtmospherePlanetPositionMM(AtmosphereObserver(p));}
float3 M4TAirExt(float3 p){float3 beta,ext;float mie;getScatteringValuesWithMedium(M4TPlanet(p),_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,beta,mie,ext);return ext*1e-6;}
float3 M4TAirT(float3 p,float3 d,float t){
    float3 sigma=0;
    [unroll]for(uint j=0;j<3;j++)sigma+=M4TAirExt(p+d*(t*(j+.5)/3.));
    return exp(-sigma*(t/3.));
}
float3 M4TSunT(float3 p,float3 sun){return getValFromTLUT(tLUTRes,M4TPlanet(p),sun);}
float3 M4TDirection(uint j,uint n,int hemi){
    float y=hemi==0?1.-2.*(j+.5)/n:hemi*(j+.5)/n;
    float a=j*2.39996323+.17,r=sqrt(max(0.,1.-y*y));return float3(r*cos(a),y,r*sin(a));
}
float M4TCloudPhase(float mu){return .45*Phase(.90,mu)+.2395*Phase(.51,mu)+.1705*Phase(-.19,mu)+.14*Phase(.94,mu);}
float3 M4TGroundCoeff(float3 p,uint band){
    float3 u=saturate(M4TUVW(p));float3 q=u*(kM4TG-1.)+.5;
    q.z+=band*kM4TG;
    return _M4TransportGroundSource.SampleLevel(g_LinearClampSampler,q/float3(kM4TG,kM4TG,kM4TG*3),0).rgb;
}
float4 M4TCloudRay(float3 p,float3 d,bool bounce,float3 sun){
    float2 b=M4TBox(p,d);if(b.y<=b.x)return float4(0,0,0,1);
    const uint steps=24u;float ds=(b.y-b.x)/steps,mu=clamp(dot(d,sun),-1.,1.);
    float pc=M4TCloudPhase(mu),p1=Phase(.75,mu),gp=0,gp1=0;
    if(bounce){[unroll]for(uint i=0;i<8;i++){float m=dot(d,M4TDirection(i,8,-1));gp+=M4TCloudPhase(m)/8.;gp1+=Phase(.75,m)/8.;}}
    float3 tr=M4TAirT(p,d,b.x),L=0,ct=1,coeff=M4TCoeff(),albedo=M4TAlbedo();
    [loop]for(uint i=0;i<steps;i++){
        float3 q=p+d*(b.x+(i+.5)*ds),ce=M4TDensity(q)*coeff;
        float3 ae=M4TAirExt(q),e=ce+ae,stepT=exp(-e*ds);
        if(any(ce>0.)){
            float3 tau=_M4TransportSolar.SampleLevel(g_LinearClampSampler,saturate(M4TUVW(q)),0).x*coeff;
            float3 o1=.46229775*albedo*(1-exp(-ce*300.));
            float3 o2=1.79482106*albedo*albedo*(1-exp(-ce*100.))/(4*PI);
            float3 Li=M4TSunT(q,sun)*(pc*exp(-tau)+o1*p1*exp(-tau*.25)+o2*exp(-tau*.035));
            if(bounce)Li+=gp*M4TGroundCoeff(q,0)+o1*gp1*M4TGroundCoeff(q,1)+o2*M4TGroundCoeff(q,2);
            L+=tr*(1-stepT)*ce/max(e,1e-12)*albedo*Li;
        }
        tr*=stepT;ct*=exp(-ce*ds);
        if(max(ct.x,max(ct.y,ct.z))<1e-4)break;
    }
    return float4(max(L,0),saturate(dot(ct,kTrialCloudLuminance)));
}
[numthreads(4,4,4)]
void M4TransportDensityBake(uint3 id:SV_DispatchThreadID){
    if(any(id>=kM4TDims))return;
    float3 p=lerp(M4TLo(),M4THi(),(float3(id)+.5)/float3(kM4TDims));
    float3 cell=(M4THi()-M4TLo())/float3(kM4TDims);
    float d=EvalTrialDensity(p,TrialCloudHeight(p),max(cell.x,max(cell.y,cell.z))*.5,false);
    _M4TransportDensityOut[id]=float4(isfinite(d)?max(0.,d):0.,0,0,0);
}
[numthreads(4,4,4)]
void M4TransportSolarBake(uint3 id:SV_DispatchThreadID){
    if(any(id>=kM4TDims))return;float3 sun;if(!TrialCloudSun(sun)){_M4TransportSolarOut[id]=0;return;}
    float3 p=lerp(M4TLo(),M4THi(),(float3(id)+.5)/float3(kM4TDims));
    _M4TransportSolarOut[id]=float4(M4TDensityLength(p,sun,1e9),0,0,0);
}
[numthreads(4,4,4)]
void M4TransportGroundSourceBake(uint3 id:SV_DispatchThreadID){
    if(any(id>=kM4TG))return;float3 sun;if(!TrialCloudSun(sun))sun=float3(0,1,0);
    float3 p=lerp(M4TLo(),M4THi(),(float3(id)+.5)/kM4TG),a=0,b=0,c=0;
    [loop]for(uint j=0;j<12u;j++){
        float3 d=M4TDirection(j,12,-1);float len=p.y/max(-d.y,1e-4);float3 q=p+d*len;
        float vis=SampleCloudSolarVisibility(_M4SolarAtlas,q,_M4SolarU,_M4SolarV,_M4SolarBounds.y);
        float3 L=(_AtmosphereOzone.w*max(sun.y,0.)/PI)*(2*PI/12.)*M4TSunT(q,sun)*vis*M4TAirT(p,d,len);
        float3 tau=M4TDensityLength(p,d,len)*M4TCoeff();
        a+=L*exp(-tau);b+=L*exp(-tau*.25);c+=L*exp(-tau*.035);
    }
    _M4TransportGroundSourceOut[id]=float4(a,0);
    _M4TransportGroundSourceOut[id+uint3(0,0,kM4TG)]=float4(b,0);
    _M4TransportGroundSourceOut[id+uint3(0,0,kM4TG*2)]=float4(c,0);
}
[numthreads(8,8,1)]
void M4TransportGroundCloudBake(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=kM4TGround))return;
    float3 sun;if(!TrialCloudSun(sun)){_M4TransportGroundCloudOut[id.xy]=0;return;}
    float2 q=M4TXZLo()+(float2(id.xy)+.5)*M4TXZExtent()/kM4TGround;
    float3 p=float3(q.x,0,q.y),L=0;
    [loop]for(uint j=0;j<24u;j++){float3 d=M4TDirection(j,24,1);L+=d.y*M4TCloudRay(p,d,false,sun).rgb;}
    _M4TransportGroundCloudOut[id.xy]=float4(L*(2*_AtmosphereOzone.w/24.),0);
}
[numthreads(4,4,4)]
void M4TransportIncidentBake(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=kM4TF)||id.z>=kM4TH*kM4TDirs)return;
    float3 sun;if(!TrialCloudSun(sun)){_M4TransportIncidentOut[id]=0;return;}
    uint h=id.z/kM4TDirs,j=id.z%kM4TDirs;
    float2 xz=M4TXZLo()+float2(id.xy)*M4TXZExtent()/(kM4TF-1.);
    float3 p=float3(xz.x,_M4SolarBounds.y*h/(kM4TH-1.),xz.y),d=M4TDirection(j,kM4TDirs,0);
    float4 result=M4TCloudRay(p,d,true,sun);
    if(d.y<-.0001){
        float len=p.y/max(-d.y,1e-4);
        float2 uv=((p+d*len).xz-M4TXZLo())/M4TXZExtent();
        if(all(uv>=0.)&&all(uv<=1.))result.rgb+=M4TAirT(p,d,len)*_M4TransportGroundCloud.SampleLevel(g_LinearClampSampler,uv,0).rgb;
    }
    _M4TransportIncidentOut[id]=result;
}
[numthreads(8,8,1)]
void M4TransportWeightsBake(uint3 id:SV_DispatchThreadID){
    if(id.x>=kM4TDirs||id.y>=kM4TO*kM4TO)return;
    uint o=id.y;float az=(o%kM4TO)*2*PI/kM4TO-PI,el=(o/kM4TO)*PI/(kM4TO-1.)-PI*.5;
    float3 v=float3(sin(az)*cos(el),sin(el),cos(az)*cos(el));
    _M4TransportWeightsOut[id.xy]=float4(getMiePhaseWithG(dot(v,M4TDirection(id.x,kM4TDirs,0)),_AtmosphereDensity.w),0,0,0);
}
[numthreads(4,4,4)]
void M4TransportConvolve(uint3 id:SV_DispatchThreadID){
    if(any(id.xy>=kM4TF)||id.z>=kM4TH*(kM4TO*kM4TO+1u))return;
    uint o=id.z/kM4TH,h=id.z%kM4TH;
    float3 L=0;float w=0,sky=0,skyW=0;
    if(o==kM4TO*kM4TO){
        [loop]for(uint j=0;j<kM4TDirs;j++){
            float4 v=_M4TransportIncident.Load(int4(id.xy,h*kM4TDirs+j,0));L+=v.rgb;w+=1.;
            float3 d=M4TDirection(j,kM4TDirs,0);if(d.y>0){sky+=v.a;skyW+=1.;}
        }
        _M4CloudTransportFieldOut[id]=float4(L/max(w,1e-8),saturate(sky/max(skyW,1e-8)));return;
    }
    float az=(o%kM4TO)*2*PI/kM4TO-PI,el=(o/kM4TO)*PI/(kM4TO-1.)-PI*.5;
    float3 v=float3(sin(az)*cos(el),sin(el),cos(az)*cos(el));
    [loop]for(uint j=0;j<kM4TDirs;j++){
        float weight=_M4TransportWeights.Load(int3(j,o,0)).x;
        L+=weight*_M4TransportIncident.Load(int4(id.xy,h*kM4TDirs+j,0)).rgb;w+=weight;
    }
    _M4CloudTransportFieldOut[id]=float4(max(L/max(w,1e-8),0.),1);
}
float4 M4TSampleField(float3 q,uint f){
    float3 tex=float3((q.x*(kM4TF-1.)+.5)/kM4TF,(q.z*(kM4TF-1.)+.5)/kM4TF,
        (f*kM4TH+q.y*(kM4TH-1.)+.5)/(kM4TH*(kM4TO*kM4TO+1u)));
    return _M4CloudTransportField.SampleLevel(g_LinearClampSampler,tex,0);
}
void M4TLookup(float3 p,float3 ray,out float3 mieL,out float3 rayleighL,out float skyVis,out float fade){
    mieL=0;rayleighL=0;skyVis=1;fade=0;
    float2 xz=(p.xz-M4TXZLo())/M4TXZExtent();
    float3 q=float3(xz.x,p.y/max(_M4SolarBounds.y,1.),xz.y);
    if(any(q<0.)||any(q>1.)||!all(isfinite(q)))return;
    float edge=min(min(q.x,1.-q.x),min(q.z,1.-q.z));
    fade=smoothstep(0.,.06,edge)*smoothstep(0.,.15,1.-q.y);
    if(fade<=0.)return;
    float2 uv=float2((atan2(ray.x,ray.z)+PI)/(2*PI)*kM4TO,clamp((asin(clamp(ray.y,-1.,1.))+PI*.5)/PI*(kM4TO-1.),0.,kM4TO-1.001));
    uint2 b=(uint2)uv;float2 f=frac(uv);uint o=b.y*kM4TO+b.x%kM4TO,o2=b.y*kM4TO+(b.x+1)%kM4TO;
    mieL=lerp(lerp(M4TSampleField(q,o).rgb,M4TSampleField(q,o2).rgb,f.x),lerp(M4TSampleField(q,o+kM4TO).rgb,M4TSampleField(q,o2+kM4TO).rgb,f.x),f.y);
    float4 r=M4TSampleField(q,kM4TO*kM4TO);rayleighL=r.rgb;skyVis=saturate(r.a);
}
#endif
