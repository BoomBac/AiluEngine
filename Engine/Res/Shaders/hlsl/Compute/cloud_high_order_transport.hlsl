#include "cs_common.hlsli"
#pragma kernel Photons
#pragma kernel Init
#pragma kernel Prepare
#pragma kernel Smooth
#pragma kernel Restrict
#pragma kernel Prolong
#pragma kernel Leaf
#pragma kernel Dot
#pragma kernel UpdateP
#pragma kernel Mat
#pragma kernel UpdateXR
#pragma kernel Pack
#pragma kernel DensePack
#pragma kernel HOStats
#pragma kernel HOMajor
#pragma kernel HOClear
#pragma kernel HOVerify

Texture3D<float> _HODensity; Texture3D<float> _HOMajor;
struct Node {int adj[6];float cond[6];float diag;float mass;int parent;int pad;int child[8];};
StructuredBuffer<Node> _HONodes;
StructuredBuffer<int> _HOMap;
RWStructuredBuffer<int> _HOCounts; RWStructuredBuffer<float> _HOWork;
RWStructuredBuffer<float> _HOCache; 

CBUFFER_START(HOParams)
 float4 _HOLo,_HOSz,_HOSun,_HOSunU,_HOSunV,_HOBounds,_HOProj;
 float4 _HODim,_HOMacroDim,_HOGrid,_HOP,_HOQ;
CBUFFER_END
#define Lo _HOLo
#define Sz _HOSz
#define Sun _HOSun
#define U _HOSunU
#define V _HOSunV
#define Bounds _HOBounds
#define Proj _HOProj
#define Dim uint4(_HODim)
#define MacroDim uint4(_HOMacroDim)
#define Grid uint4(_HOGrid)
#define P uint4(_HOP)
#define Q uint4(_HOQ)
#define Lin g_LinearClampSampler

static const float G=.45*.9+.2395*.51-.1705*.19+.14*.94;
static const float G2=.45*.81+.2395*.2601+.1705*.0361+.14*.8836;
float rand01(inout uint s){s^=s<<13;s^=s>>17;s^=s<<5;return (float(s>>8)+.5)/16777216.;}
uint hash(uint n){n^=n>>16;n*=0x7feb352d;n^=n>>15;n*=0x846ca68b;n^=n>>16;return n|1;}
bool box(float3 p,float3 d,out float a,out float b){
 float3 sd=sign(d)*max(abs(d),1e-9);sd=float3(abs(d.x)<1e-9?1e-9:sd.x,abs(d.y)<1e-9?1e-9:sd.y,abs(d.z)<1e-9?1e-9:sd.z);float3 x=(Lo.xyz-p)/sd,y=(Lo.xyz+Sz.xyz-p)/sd;
 a=max(0,max(min(x.x,y.x),max(min(x.y,y.y),min(x.z,y.z))));
 b=min(max(x.x,y.x),min(max(x.y,y.y),max(x.z,y.z)));return b>a;
}
float den(float3 p){return _HODensity.SampleLevel(Lin,(p-Lo.xyz)/Sz.xyz,0);}
float track(float3 p,float3 d,inout uint rng){
 float a,b;if(!box(p,d,a,b))return -1;float t=a;
 // conservative macro bounds include interpolation stencil. World epsilon scales with cell size.
 float3 ds=Sz.xyz/Dim.xyz;
 [loop]for(uint mc=0;mc<256&&t<b;mc++){
   float3 pos=p+d*min(t+min(ds.x,min(ds.y,ds.z))*1e-4,b);
   int3 c=clamp(int3(floor((pos-Lo.xyz)/(8*ds))),0,int3(MacroDim.xyz)-1);
   float3 edge=Lo.xyz+8*ds*(float3(c)+step(0,d));
   float3 s=float3(abs(d.x)>1e-9?(edge.x-p.x)/d.x:1e30,abs(d.y)>1e-9?(edge.y-p.y)/d.y:1e30,abs(d.z)>1e-9?(edge.z-p.z)/d.z:1e30);
   s=float3(s.x<=t+1e-5?1e30:s.x,s.y<=t+1e-5?1e30:s.y,s.z<=t+1e-5?1e30:s.z);
   float end=min(b,min(s.x,min(s.y,s.z)));
   float maj=_HOMajor.Load(int4(c,0));
   if(maj>0){
     [loop]for(uint k=0;k<1024;k++){t+=-log(rand01(rng))/maj;if(t>=end)break;float ratio=den(p+d*t)/maj;if(ratio>1.0001)InterlockedAdd(_HOCounts[Grid.w+3],1);if(rand01(rng)<ratio)return t;}
   }
   t=end;
 }
 return -1;
}
float3 scatter(float3 d,inout uint r){
 float u=rand01(r),g=u<.45?.9:u<.6895?.51:u<.86?-.19:.94;
 float q=(1-g*g)/(1-g+2*g*rand01(r)),m=clamp((1+g*g-q*q)/(2*g),-1,1),a=2*PI*rand01(r),s=sqrt(max(0,1-m*m));
 float3 t=normalize(cross(abs(d.y)<.99?float3(0,1,0):float3(0,0,1),d)),b=cross(d,t);
 return normalize(d*m+t*(s*cos(a))+b*(s*sin(a)));
}
int lookup(int3 c){return _HOMap[(c.z*Grid.y+c.y)*Grid.x+c.x];}
void splat(float3 p,float3 inDir,bool early,bool source){
 float3 q=clamp((p-Lo.xyz)/Sz.xyz*Grid.xyz-.5,0,float3(Grid.xyz)-1);int3 i=int3(q);float3 f=q-i;
 [unroll]for(int z=0;z<2;z++)[unroll]for(int y=0;y<2;y++)[unroll]for(int x=0;x<2;x++){
  int3 c=min(i+int3(x,y,z),int3(Grid.xyz)-1);int j=lookup(c);if(j<0)continue;
  float w=(x?f.x:1-f.x)*(y?f.y:1-f.y)*(z?f.z:1-f.z)*1024.;
  if(source)InterlockedAdd(_HOCounts[j*10+9],int(round(w)));
  if(early){
   float a[9]={1,inDir.x,inDir.y,inDir.z,inDir.x*inDir.x-1./3.,inDir.y*inDir.y-1./3.,inDir.x*inDir.y,inDir.x*inDir.z,inDir.y*inDir.z};
   [unroll]for(uint k=0;k<9;k++)InterlockedAdd(_HOCounts[j*10+k],int(round(w*a[k])));
  }
 }
}
[numthreads(64,1,1)]
void Photons(uint3 tid:SV_DispatchThreadID){
 if(tid.x>=P.y)return;uint r=hash((tid.x+P.x)*747796405u+Q.y*2891336453u);
 float a=lerp(Bounds.x,Bounds.y,rand01(r)),b=lerp(Bounds.z,Bounds.w,rand01(r));
 float3 p=U.xyz*a+V.xyz*b+Sun.xyz*Proj.x,d=-Sun.xyz;
 [loop]for(uint k=0;k<P.w;k++){
   float t=track(p,d,r);if(t<0)break;p+=d*t;
   if(k==0)InterlockedAdd(_HOCounts[Grid.w],1);
   if(k==1)InterlockedAdd(_HOCounts[Grid.w+1],1);
   if(k>=2)InterlockedAdd(_HOCounts[Grid.w+2],1);
   if(k>=2||k==P.w-1)splat(p,-d,k>=2,k==P.w-1);
   d=scatter(d,r);
 }
}
uint IX(uint i){return 3*P.z+i;} uint IR(uint i){return 3*P.z+P.w+i;} uint IP(uint i){return 3*P.z+2*P.w+i;} uint IA(uint i){return 3*P.z+3*P.w+i;}
uint S(uint k){return 3*P.z+4*P.w+k;}
float row(uint i,uint base){Node n=_HONodes[i];float a=_HOWork[base+i],v=asfloat(n.pad)*a;[unroll]for(int k=0;k<6;k++)if(n.adj[k]>=0)v+=n.cond[k]*(a-_HOWork[base+n.adj[k]]);return v;}
[numthreads(64,1,1)]void Init(uint3 t:SV_DispatchThreadID){if(t.x<P.w){uint i=t.x;float r=_HOCounts[10*i+9]*Proj.w/(Q.y*1024.);_HOWork[IR(i)]=r;_HOWork[IX(i)]=0;_HOWork[IP(i)]=0;}if(t.x==0){_HOWork[S(0)]=0;_HOWork[S(1)]=0;_HOWork[S(2)]=0;}}
[numthreads(64,1,1)]void Prepare(uint3 t:SV_DispatchThreadID){uint i=t.x;if(i>=P.w)return;_HOWork[i]=_HOWork[IR(i)];_HOWork[P.z+i]=0;}
[numthreads(64,1,1)]void Smooth(uint3 t:SV_DispatchThreadID){if(t.x>=P.y)return;uint i=P.x+t.x,b=Q.x?2*P.z:P.z,o=Q.x?P.z:2*P.z;_HOWork[o+i]=_HOWork[b+i]+(2./3.)*(_HOWork[i]-row(i,b))/_HONodes[i].diag;}
[numthreads(64,1,1)]void Restrict(uint3 t:SV_DispatchThreadID){if(t.x>=P.y)return;uint i=P.x+t.x;Node n=_HONodes[i];float q=0;[unroll]for(int k=0;k<8;k++)if(n.child[k]>=0){uint j=n.child[k];q+=_HOWork[j]-row(j,P.z);}_HOWork[i]=q;_HOWork[P.z+i]=0;}
[numthreads(64,1,1)]void Prolong(uint3 t:SV_DispatchThreadID){if(t.x>=P.y)return;uint i=P.x+t.x;_HOWork[P.z+i]+=_HOWork[P.z+_HONodes[i].parent];}
groupshared float leafA[32],leafB[32];
[numthreads(32,1,1)]void Leaf(uint3 t:SV_GroupThreadID){uint j=t.x,i=P.x+j;leafA[j]=0;GroupMemoryBarrierWithGroupSync();
 [loop]for(int it=0;it<48;it++){float v=0;if(j<P.y){Node n=_HONodes[i];v=asfloat(n.pad)*leafA[j];[unroll]for(int k=0;k<6;k++)if(n.adj[k]>=0)v+=n.cond[k]*(leafA[j]-leafA[n.adj[k]-P.x]);v=leafA[j]+(2./3.)*(_HOWork[i]-v)/n.diag;}leafB[j]=v;GroupMemoryBarrierWithGroupSync();leafA[j]=leafB[j];GroupMemoryBarrierWithGroupSync();}
 if(j<P.y)_HOWork[P.z+i]=leafA[j];}
groupshared float sum[256];
[numthreads(256,1,1)]void Dot(uint3 t:SV_GroupThreadID){uint j=t.x;float v=0;for(uint i=j;i<P.w;i+=256){if(Q.x==0)v+=_HOWork[IR(i)]*_HOWork[P.z+i];else{Node n=_HONodes[i];float a=_HOWork[IP(i)];v+=asfloat(n.pad)*a*a;[unroll]for(int k=0;k<6;k++)if(n.adj[k]>=0){float d=a-_HOWork[IP(n.adj[k])];v+=.5*n.cond[k]*d*d;}}}sum[j]=v;GroupMemoryBarrierWithGroupSync();[unroll]for(uint k=128;k;k>>=1){if(j<k)sum[j]+=sum[j+k];GroupMemoryBarrierWithGroupSync();}if(j==0){if(Q.x==0){float prev=_HOWork[S(0)];_HOWork[S(1)]=prev>0?sum[0]/prev:0;_HOWork[S(0)]=sum[0];}else _HOWork[S(2)]=sum[0]>0?_HOWork[S(0)]/sum[0]:0;}}
[numthreads(64,1,1)]void UpdateP(uint3 t:SV_DispatchThreadID){uint i=t.x;if(i<P.w)_HOWork[IP(i)]=_HOWork[P.z+i]+_HOWork[S(1)]*_HOWork[IP(i)];}
[numthreads(64,1,1)]void Mat(uint3 t:SV_DispatchThreadID){uint i=t.x;if(i<P.w)_HOWork[IA(i)]=row(i,IP(0));}
[numthreads(64,1,1)]void UpdateXR(uint3 t:SV_DispatchThreadID){uint i=t.x;if(i<P.w){float a=_HOWork[S(2)];_HOWork[IX(i)]+=a*_HOWork[IP(i)];_HOWork[IR(i)]-=a*_HOWork[IA(i)];}}
[numthreads(64,1,1)]void Pack(uint3 t:SV_DispatchThreadID){uint i=t.x;if(i>=P.w)return;Node n=_HONodes[i];float m=n.mass;float k=Proj.w/(Q.y*1024.);[unroll]for(uint j=0;j<9;j++)_HOCache[i*13+j]=_HOCounts[i*10+j]*k;float ph=max(0,_HOWork[IX(i)]);_HOCache[i*13+9]=ph*m;float3 h=Sz.xyz/Grid.xyz;float vol=h.x*h.y*h.z;float3 flux=0;[unroll]for(int j=0;j<6;j++){int a=j/2;float v=n.cond[j]*(_HOWork[IX(i)]-(n.adj[j]>=0?_HOWork[IX(n.adj[j])]:0))/(vol/h[a]);flux[a]+=.5*(j%2?1:-1)*v;}[unroll]for(uint j=0;j<3;j++)_HOCache[i*13+10+j]=flux[j]*m;}
RWTexture3D<float4> _HOTexA;RWTexture3D<float4> _HOTexB;RWTexture3D<float4> _HOTexC;RWTexture3D<float4> _HOTexD;
[numthreads(4,4,4)]void DensePack(uint3 t:SV_DispatchThreadID){
 if(any(t>=Grid.xyz))return;int i=lookup(int3(t));float4 a=0,b=0,c=0,d=0;
 if(i>=0){uint j=i*13;float3 h=Sz.xyz/Grid.xyz;float s=1/(h.x*h.y*h.z*_HOQ.y);
 a=float4(_HOCache[j],_HOCache[j+1],_HOCache[j+2],_HOCache[j+3])*s;b=float4(_HOCache[j+4],_HOCache[j+5],_HOCache[j+6],_HOCache[j+7])*s;c=float4(_HOCache[j+8],_HOCache[j+9],_HOCache[j+10],_HOCache[j+11])*s;d=float4(_HOCache[j+12],_HONodes[i].mass,0,0)*s;}
 _HOTexA[t]=a;_HOTexB[t]=b;_HOTexC[t]=c;_HOTexD[t]=d;
}



// Snapshot has exactly twice the cache resolution. The mass gather matches
// centre-splat triangle weights, including clamp-to-edge.
RWStructuredBuffer<float2> _HOCellStats;
StructuredBuffer<float2> _HOCellStatsIn;
RWTexture3D<float> _HOMajorOut;
uint HOFlat(int3 p,uint3 d) { return (p.z*d.y+p.y)*d.x+p.x; }
[numthreads(4,4,4)]
void HOStats(uint3 tid:SV_DispatchThreadID) {
 if(any(tid>=Grid.xyz))return;
 int3 t=int3(tid);float mass=0,m=0;
 [unroll]for(int z=0;z<4;z++)[unroll]for(int y=0;y<4;y++)[unroll]for(int x=0;x<4;x++){
   int3 p=2*t+int3(x,y,z)-1;
   if(any(p<0)||any(p>=int3(Dim.xyz)))continue;
   float v=_HODensity.Load(int4(p,0));
   float3 q=clamp((float3(p)+.5)*.5-.5,0,float3(Grid.xyz)-1.);
   float3 w=max(0,1-abs(q-t));
   mass+=v*w.x*w.y*w.z;
   if(x>0&&x<3&&y>0&&y<3&&z>0&&z<3)m=max(m,v);
 }
 float3 h=Sz.xyz/Dim.xyz;
 _HOCellStats[HOFlat(t,Grid.xyz)]=float2(mass*h.x*h.y*h.z,m);
}
// Macro width eight fine texels; the two-texel halo covers hardware
// trilinear filtering and float boundary rounding.
[numthreads(4,4,4)]
void HOMajor(uint3 tid:SV_DispatchThreadID) {
 if(any(tid>=MacroDim.xyz))return;
 float m=0;int3 p=4*int3(tid)-1;
 [loop]for(int z=0;z<6;z++)[loop]for(int y=0;y<6;y++)[loop]for(int x=0;x<6;x++){
  int3 q=clamp(p+int3(x,y,z),0,int3(Grid.xyz)-1);
  m=max(m,_HOCellStatsIn[HOFlat(q,Grid.xyz)].y);
 }
 _HOMajorOut[tid]=m*1.00001;
}
[numthreads(64,1,1)]void HOClear(uint3 t:SV_DispatchThreadID) {
 if(t.x<P.y)_HOCounts[t.x]=0;
}

RWStructuredBuffer<uint> _HOValidation;
[numthreads(64,1,1)]void HOVerify(uint3 t:SV_DispatchThreadID) {
    uint i=t.x;if(i>=P.w)return;
    if(i==0&&_HOCounts[Grid.w+3]!=0)InterlockedAdd(_HOValidation[0],1);
    float3 h=Sz.xyz/Grid.xyz;
    float s=1/(h.x*h.y*h.z*max(_HOQ.y,1e-20));
    [unroll]for(uint k=0;k<13;k++){
        float v=_HOCache[i*13+k]*s;
        if(!isfinite(v)||abs(v)>65504.)InterlockedAdd(_HOValidation[1],1);
    }
    if(!isfinite(_HONodes[i].mass*s)||_HONodes[i].mass<=0)InterlockedAdd(_HOValidation[2],1);
}
