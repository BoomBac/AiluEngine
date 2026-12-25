
#ifndef AILU_M4_APPROX_TRANSPORT
#define AILU_M4_APPROX_TRANSPORT
// Signed, low frequency cloud/air correction. No iteration and no additional ground-MS subtraction.
// Cloud density is in authored region bounds; field covers the surrounding ground neighbourhood.
// Ground-world candidate only; original atmospheric direct sun visibility is retained.
static const uint3 kM4ADims=uint3(64,32,64);
static const uint3 kM4ACoarse=uint3(20,12,20);
static const uint kM4AProbe=9, kM4ADirs=64,kM4AHeight=2,kM4AClearH=16,kM4AClearD=88;
static const uint kM4AMie=34,kM4ABands=40;
Texture3D<float4> _M4ApproxDensity,_M4ApproxSolar,_M4ApproxCoarse,_M4ApproxAmbient,_M4ApproxIncident;
Texture2D<float4> _M4ApproxClear;
RWTexture3D<float4> _M4ApproxDensityOut,_M4ApproxSolarOut,_M4ApproxCoarseOut,_M4ApproxAmbientOut,_M4ApproxIncidentOut,_M4ApproxFieldOut;
RWTexture2D<float4> _M4ApproxClearOut;
float3 M4ALo(){return float3(_CloudSolarFootprint.x,max(0.,_height-200.),_CloudSolarFootprint.y);}
float3 M4AHi(){return float3(_CloudSolarFootprint.x+_CloudSolarFootprint.z,_height+_thickness+200.,_CloudSolarFootprint.y+_CloudSolarFootprint.w);}
float3 M4AUVW(float3 p){return (p-M4ALo())/max(M4AHi()-M4ALo(),1.);}
float M4AProbeTop(){return max(100.,_height-200.);}
float2 M4APMin(){return _CloudSolarFootprint.xy-24000.;}
float2 M4APSize(){return _CloudSolarFootprint.zw+48000.;}
float2 M4ABox(float3 p,float3 d){
 float3 safe=lerp(-1.,1.,step(0.,d))*max(abs(d),1e-8);
 float3 a=(M4ALo()-p)/safe,b=(M4AHi()-p)/safe,l=min(a,b),h=max(a,b);
 return float2(max(0.,max(l.x,max(l.y,l.z))),min(h.x,min(h.y,h.z)));
}
float M4ADensity(float3 p){float3 u=M4AUVW(p);return any(u<0)||any(u>1)?0.:max(0.,_M4ApproxDensity.SampleLevel(g_LinearClampSampler,u,0).x);}
float3 M4ADirection(uint j,uint n,bool hemi){
 float y=hemi?(j+.5)/n:1.-2.*(j+.5)/n;
 float a=j*2.39996323+.17,r=sqrt(max(0.,1.-y*y));return float3(r*cos(a),y,r*sin(a));
}
// Same 16 horizon directions as the validated prototype, two adjacent elevation rings + poles.
float3 M4AMieDir(uint o){
 if(o>=32u)return float3(0,o==32u?-1.:1.,0);
 float el=o<16u?0.:(o<24u?-.25*PI:.25*PI);
 uint n=o<16u?16u:8u,ix=o<16u?o:o<24u?o-16u:o-24u;
 float a=ix*2*PI/n;return float3(sin(a)*cos(el),sin(el),cos(a)*cos(el));
}
float3 M4AAirExt(float3 p){float3 r,e;float m;getScatteringValuesWithMedium(M4TPlanet(p),_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,r,m,e);return e*1e-6;}
float3 M4AAirT(float3 p,float3 d,float len){
 float3 s=0;[unroll]for(uint k=0;k<8;k++)s+=M4AAirExt(p+d*(len*(k+.5)/8.));
 return exp(-s*len/8.);
}
struct M4ASolarBasis{float3 u,v,w,mn,ext;};
M4ASolarBasis M4ABasis(float3 sun){
 M4ASolarBasis b;b.w=sun;b.u=normalize(cross(abs(sun.y)>.999?float3(0,0,1):float3(0,1,0),sun));b.v=cross(b.w,b.u);
 float3 lo=M4ALo(),hi=M4AHi(),mn=1e20,mx=-1e20;
 [unroll]for(uint i=0;i<8;i++){float3 p=lerp(lo,hi,float3(i&1,(i>>1)&1,(i>>2)&1));float3 q=float3(dot(p,b.u),dot(p,b.v),dot(p,b.w));mn=min(mn,q);mx=max(mx,q);}
 b.mn=mn;b.ext=max(mx-mn,1.);return b;
}
float M4ATau(float3 p,M4ASolarBasis b){
 float3 q=float3(dot(p,b.u),dot(p,b.v),dot(p,b.w));return max(0.,_M4ApproxSolar.SampleLevel(g_LinearClampSampler,saturate((q-b.mn)/b.ext),0).x);
}
float3 M4AClearAt(float y,uint dir){
 float h=saturate(y/max(M4AHi().y,1.));float2 uv=float2((dir+.5)/kM4AClearD,(h*(kM4AClearH-1.)+.5)/kM4AClearH);
 return max(0.,_M4ApproxClear.SampleLevel(g_LinearClampSampler,uv,0).rgb);
}
float3 M4AClearDirection(float3 d,uint i,float y,float3 sun){
 float3 observer=AtmosphereAnchor()+float3(0,max(y,1.),0);
 AtmosphereRayDomain domain=AtmosphereDomain(observer,d);
 float3 pos=AtmospherePlanetPositionMM(AtmosphereObserver(observer));
 float span=max(0.,domain.end_m-domain.start_m)*1e-6;
 float3 L=0,T=1;float mu=dot(d,sun),pr=getRayleighPhase(-mu),pm=getMiePhaseWithG(mu,_AtmosphereDensity.w);
 // Uses the current engine's clear-air transmittance and multiple-scatter LUTs.
 [loop]for(uint k=0;k<24;k++){
  float t,ds;AtmosphereQuadratureSegment(k,24.,span,t,ds);float3 q=pos+d*(domain.start_m*1e-6+t),r,e;float m;
  getScatteringValuesWithMedium(q,_M4AtmosphereMie.xy,_AtmosphereDensity,_AtmosphereOzone,r,m,e);
  float3 j=(r*pr+m*pm)*getValFromTLUT(tLUTRes,q,sun)+(r+m)*AtmosphereMultiScatterRay(q,sun,d,r,m,_AtmosphereDensity.w,false);
  L+=T*j*AtmosphereSegmentIntegral(e,ds);T*=exp(-e*ds);
 }
 if(domain.ground){
  float3 ground=pos+d*domain.end_m*1e-6;
  float3 bounced=AtmosphereGroundBoundaryFull(ground,sun);
  // Broad diffuse ground irradiance from the existing fixed reference sky LUT.
  float3 sky=0;[unroll]for(uint k=0;k<8;k++){float3 u=M4ADirection(k,8,true);sky+=getValFromSkyLUT(u,sun)*u.y;}
  if(!AtmosphereMSIsIterated())bounced+=2.*AtmosphereGroundAlbedo()*sky/8.;
  L+=T*bounced;
 }
 return L;
}
[numthreads(4,4,4)]
void M4ApproxDensityBake(uint3 id:SV_DispatchThreadID){
 if(any(id>=kM4ADims))return;
 float3 p=lerp(M4ALo(),M4AHi(),(float3(id)+.5)/kM4ADims);
 float3 cell=(M4AHi()-M4ALo())/kM4ADims;
 float density=EvalTrialDensity(p,TrialCloudHeight(p),max(cell.x,max(cell.y,cell.z))*.5,false);
 _M4ApproxDensityOut[id]=float4(isfinite(density)?max(0.,density):0.,0,0,0);
}
[numthreads(8,8,1)]
void M4ApproxSolarSweep(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=64u))return;float3 sun;if(!TrialCloudSun(sun))sun=float3(0,1,0);
 M4ASolarBasis b=M4ABasis(sun);float3 p=b.u*(b.mn.x+(id.x+.5)*b.ext.x/64.)+b.v*(b.mn.y+(id.y+.5)*b.ext.y/64.)+b.w*b.mn.z;
 float ds=b.ext.z/64.,sum=0.;
 [loop]for(int k=63;k>=0;k--){
  float a=M4ADensity(p+b.w*((k+.25)*ds)),c=M4ADensity(p+b.w*((k+.75)*ds));
  _M4ApproxSolarOut[uint3(id.xy,k)]=float4(sum+c*ds*.5,0,0,0);sum+=(a+c)*ds*.5;
 }
}
[numthreads(4,4,4)]
void M4ApproxCoarseBake(uint3 id:SV_DispatchThreadID){
 if(any(id>=kM4ACoarse))return;float sum=0.;
 [loop]for(uint b=0;b<64;b++){float3 q=(float3(id)+(float3(b%4,(b/4)%4,b/16)+.5)/4.)/kM4ACoarse;sum+=_M4ApproxDensity.SampleLevel(g_LinearClampSampler,q,0).x;}
 _M4ApproxCoarseOut[id]=float4(sum/64.,0,0,0);
}
[numthreads(8,8,1)]
void M4ApproxClearBake(uint3 id:SV_DispatchThreadID){
 if(id.x>=kM4AClearD||id.y>=kM4AClearH)return;float3 sun;if(!TrialCloudSun(sun))sun=float3(0,1,0);
 bool hemi=id.x>=24u;float3 d=hemi?M4ADirection(id.x-24u,64,true):M4ADirection(id.x,24,false);
 float h=max(1.,M4AHi().y*id.y/(kM4AClearH-1.));
 _M4ApproxClearOut[id.xy]=float4(M4AClearDirection(d,id.x,h,sun),1.);
}
[numthreads(4,4,4)]
void M4ApproxAmbientBake(uint3 id:SV_DispatchThreadID){
 if(any(id>=kM4ACoarse))return;float3 size=(M4AHi()-M4ALo())/kM4ACoarse;
 float3 p=lerp(M4ALo(),M4AHi(),(float3(id)+.5)/kM4ACoarse);float rho=_M4ApproxCoarse.Load(int4(id,0)).x;
 float a[6]={rho*size.x*.5,rho*size.x*.5,rho*size.y*.5,rho*size.y*.5,rho*size.z*.5,rho*size.z*.5};
 [loop]for(int i=int(id.x)+1;i<20;i++)a[0]+=_M4ApproxCoarse.Load(int4(i,id.y,id.z,0)).x*size.x;
 [loop]for(int i=int(id.x)-1;i>=0;i--)a[1]+=_M4ApproxCoarse.Load(int4(i,id.y,id.z,0)).x*size.x;
 [loop]for(int i=int(id.y)+1;i<12;i++)a[2]+=_M4ApproxCoarse.Load(int4(id.x,i,id.z,0)).x*size.y;
 [loop]for(int i=int(id.y)-1;i>=0;i--)a[3]+=_M4ApproxCoarse.Load(int4(id.x,i,id.z,0)).x*size.y;
 [loop]for(int i=int(id.z)+1;i<20;i++)a[4]+=_M4ApproxCoarse.Load(int4(id.x,id.y,i,0)).x*size.z;
 [loop]for(int i=int(id.z)-1;i>=0;i--)a[5]+=_M4ApproxCoarse.Load(int4(id.x,id.y,i,0)).x*size.z;
 float3 coeff=TrialCloudExtinction(),S0=0,S1=0,S2=0;float3 sun;if(!TrialCloudSun(sun))sun=float3(0,1,0);
 [loop]for(uint j=0;j<24;j++){
  float3 d=M4ADirection(j,24,false),L=M4AClearAt(p.y,j);
  if(d.y<-.0001){float len=p.y/max(-d.y,.0001);float3 q=p+d*len;q.y=0;
   float vis=SampleCloudSolarVisibility(_M4SolarAtlas,q,_M4SolarU,_M4SolarV,_M4SolarBounds.y);
   L=max(0.,L+(vis-1.)*AtmosphereGroundAlbedo()*max(sun.y,0.)/PI*M4TSunT(q,sun)*M4AAirT(p,d,len));
  }
  float optical=min(a[d.x>=0?0:1]/max(abs(d.x),1e-6),min(a[d.y>=0?2:3]/max(abs(d.y),1e-6),a[d.z>=0?4:5]/max(abs(d.z),1e-6)));
  float3 tau=optical*coeff;L*=4*PI/24.;
  S0+=L*exp(-tau);S1+=L*exp(-tau*.25);S2+=L*exp(-tau*.035);
 }
 _M4ApproxAmbientOut[id]=float4(S0,0);_M4ApproxAmbientOut[id+uint3(0,0,20)]=float4(S1,0);_M4ApproxAmbientOut[id+uint3(0,0,40)]=float4(S2,0);
}
float3 M4AAmb(float3 uv,uint band){float z=clamp(uv.z,.5/20.,1-.5/20.);return _M4ApproxAmbient.SampleLevel(g_LinearClampSampler,float3(uv.xy,(z+band)/3.),0).rgb;}
[numthreads(4,4,4)]
void M4ApproxIncidentBake(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=kM4AProbe)||id.z>=128u)return;uint h=id.z/64u,o=id.z%64u;
 float2 xz=M4APMin()+float2(id.xy)*M4APSize()/(kM4AProbe-1.);
 float3 p=float3(xz.x,lerp(1.,M4AProbeTop(),h),xz.y),d=M4ADirection(o,64,true);float2 b=M4ABox(p,d);
 if(b.y<=b.x){_M4ApproxIncidentOut[id]=float4(0,0,0,1);return;}
 float3 sun;if(!TrialCloudSun(sun)){_M4ApproxIncidentOut[id]=float4(0,0,0,1);return;}
 M4ASolarBasis basis=M4ABasis(sun);float3 coeff=TrialCloudExtinction(),albedo=M4TAlbedo();
 float ds=(b.y-b.x)/24.,mu=dot(d,sun),pc=M4TCloudPhase(mu),p1=Phase(.75,mu),tauSum=0;
 uint n=(uint)clamp(ceil((b.y-b.x)/75.),1.,512.);float dt=(b.y-b.x)/n;
 [loop]for(uint i=0;i<n;i++)tauSum+=M4ADensity(p+d*(b.x+(i+.5)*dt))*dt;
 float3 T=exp(-tauSum*coeff),air=M4AAirT(p,d,b.x),L=0,tr=air;
 float3 blocked=(T-1.)*M4AClearAt(p.y+d.y*b.x,24u+o)*air;
 [loop]for(uint j=0;j<24;j++){
  float3 q=p+d*(b.x+(j+.5)*ds),u=M4AUVW(q),ce=M4ADensity(q)*coeff,e=ce+M4AAirExt(q),stepT=exp(-e*ds);
  if(any(ce>0.)){
   float3 tau=M4ATau(q,basis)*coeff,o1=.46229775*albedo*(1-exp(-ce*300.)),o2=1.79482106*albedo*albedo*(1-exp(-ce*100.))/(4*PI);
   float3 Li=M4TSunT(q,sun)*(pc*exp(-tau)+o1*p1*exp(-tau*.25)+o2*exp(-tau*.035));
   Li+=M4AAmb(u,0)/(4*PI)+o1*M4AAmb(u,1)/(4*PI)+o2*M4AAmb(u,2);
   L+=tr*(1-stepT)*ce/max(e,1e-12)*albedo*Li;
  }
  tr*=stepT;if(max(tr.x,max(tr.y,tr.z))<1e-5)break;
 }
 _M4ApproxIncidentOut[id]=float4(L+blocked,dot(T,kTrialCloudLuminance));
}
[numthreads(4,4,4)]
void M4ApproxConvolve(uint3 id:SV_DispatchThreadID){
 if(any(id.xy>=kM4AProbe)||id.z>=kM4ABands*kM4AHeight)return;uint o=id.z/2u,h=id.z%2u;float3 L=0;
 [loop]for(uint j=0;j<64;j++){
  float3 d=M4ADirection(j,64,true);float w=1.;
  if(o==1)w=d.x*d.x-1./3.;else if(o==2)w=d.y*d.y-1./3.;else if(o==3)w=d.x*d.y;else if(o==4)w=d.x*d.z;else if(o==5)w=d.y*d.z;
  else if(o>=6)w=4*PI*getMiePhaseWithG(dot(d,M4AMieDir(o-6)),_AtmosphereDensity.w);
  L+=w*_M4ApproxIncident.Load(int4(id.xy,h*64+j,0)).rgb*(.5/64.);
 }
 _M4ApproxFieldOut[id]=float4(L,0.);
}
float3 M4ASample(float3 q,uint band){
 float3 uv=float3((q.xz*(kM4AProbe-1.)+.5)/kM4AProbe,(band*2+q.y+.5)/(kM4ABands*2));
 return _M4CloudTransportField.SampleLevel(g_LinearClampSampler,uv,0).rgb;
}
float3 M4AMieRing(float3 q,float angle,uint base,uint n){
 float o=frac(angle/(2*PI)+1.)*n;uint i=(uint)o;return lerp(M4ASample(q,base+i%n),M4ASample(q,base+(i+1)%n),frac(o));
}
void M4ALookup(float3 p,float3 ray,out float3 mieL,out float3 rayleighL,out float fade){
 mieL=0;rayleighL=0;fade=0;
 // The local cloud/air approximation is never extrapolated to orbit.
 if(abs(AtmosphereAnchor().y)>1e-3)return;
 float2 xz=(p.xz-M4APMin())/max(M4APSize(),1.);
 float3 q=float3(xz.x,p.y/max(M4AProbeTop(),1.),xz.y);
 if(any(q<0.)||any(q>1.)||!all(isfinite(q)))return;
 float edge=min(min(q.x,1.-q.x),min(q.z,1.-q.z));
 fade=smoothstep(0.,.0625,edge)*smoothstep(0.,.1,1.-q.y);
 if(fade<=0)return;
 float3 M=M4ASample(q,0),xx=M4ASample(q,1),yy=M4ASample(q,2),xy=M4ASample(q,3),xzv=M4ASample(q,4),yz=M4ASample(q,5);
 rayleighL=M+.75*((ray.x*ray.x-ray.z*ray.z)*xx+(ray.y*ray.y-ray.z*ray.z)*yy+2*ray.x*ray.y*xy+2*ray.x*ray.z*xzv+2*ray.y*ray.z*yz);
 float az=atan2(ray.x,ray.z),el=asin(clamp(ray.y,-1.,1.)),u=abs(el)/(.25*PI);
 float3 axis=M4AMieRing(q,az,6,16),ring=M4AMieRing(q,az,el<0?22:30,8),pole=M4ASample(q,el<0?38:39);
 mieL=u<=1.?lerp(axis,ring,u):lerp(ring,pole,saturate(u-1.));
}
#endif

