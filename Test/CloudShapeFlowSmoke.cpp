#include "Scene/CloudCoveragePaint.h"
#include <bit>
#include <chrono>
#include <iostream>
#include <stdexcept>
using namespace Ailu::ECS::CloudCoveragePaint;
static void Check(bool b,const char *m){if(!b)throw std::runtime_error(m);}
int main()
{
    PaintDocument doc;
    Stamp(doc._coverage,.2f,.2f,.1f,1.f,false);
    const auto legacy=EncodeDocument(doc);
    Check(legacy==Encode(doc._coverage),"legacy canonical");
    Stamp(doc._types,.2f,.2f,.1f,.4f,false);
    const auto cp2=EncodeDocument(doc);
    Check(cp2.starts_with(kShapePrefix)&&EncodeDocument(DecodeDocument(cp2))==cp2,"CP2 canonical");
    doc._erosion_code=127;doc._flow_speed=40;
    doc._flow[231]={EncodeVelocity(-.8f),EncodeVelocity(.4f)};
    const auto cp3=EncodeDocument(doc);
    Check(cp3.starts_with(kFlowPrefix)&&ValidPaintPayload(cp3)&&EncodeDocument(DecodeDocument(cp3))==cp3,"CP3 canonical");
    auto malformed=cp3;malformed.back()='z';
    Check(!ValidPaintPayload(malformed)&&!ValidPaintPayload(cp3+"0")&&!ValidPaintPayload("CP3:"),"malformed CP3");
    Check(DecodeDocument(legacy)._erosion_code==0&&!HasFlow(DecodeDocument(legacy)._flow),"legacy inactive");
    const auto f=BlendFlowPixel({128,128},{-1.f,1.f},.5f);
    Check(DecodeVelocity(f._x)<-.49f&&DecodeVelocity(f._z)>.49f,"signed velocity paint");
    const auto cleared=BlendFlowPixel(f,{},1.f);Check(cleared==FlowPixel{},"restore zero field");
    for(int i=0;i<1000;++i)
    {
        const float m=(i%100)/99.f,v=(i/100)/9.f,d=(i%17)/16.f;
        const float expected=std::clamp(m*v-.17f*(1.f-d),0.f,1.f);
        Check(std::bit_cast<unsigned>(ErodeBody(m,v,d,0))==std::bit_cast<unsigned>(expected),"legacy erosion exact");
        Check(ErodeBody(m,v,d,1)==m*v,"zero boundary strength");
    }
    Check(ErodeBody(1,1,0,255)==1.f && ErodeBody(.4f,.5f,0,255)==0.f,"core protects internal density; boundary erodes");
    FlowGrid uniform;for(auto &p:uniform)p={255,128};
    DisplacementGrid field{};
    float prev=0.f;
    for(int i=0;i<100;++i)
    {
        field=AdvanceDisplacement(uniform,field,1000.f,8.f,kFlowTickSeconds);
        const auto d=SampleDisplacement(field,.5f,.5f);
        Check(d.x>=prev && std::abs(d.z)<1e-7f,"monotonic uniform flow without phase reset");
        Check(std::abs(d.x-(i+1)*.0008f)<2e-6f,"uniform analytic displacement");
        prev=d.x;
    }
    DisplacementGrid repeat{};
    for(int i=0;i<100;++i)repeat=AdvanceDisplacement(uniform,repeat,1000.f,8.f,kFlowTickSeconds);
    Check(field==repeat,"deterministic fixed update sequence");
    Check(SampleDisplacement(field,0,.5f)==FlowVector{}&&SampleDisplacement(field,1,.5f)==FlowVector{}&&SampleDisplacement(field,-.01f,.5f)==FlowVector{},"seam and outside domain");
    const auto stop=AdvanceDisplacement(FlowGrid{},field,1000.f,8.f,kFlowTickSeconds);
    Check(stop==field,"zero velocity preserves a ready deformation");
    Check(AdvanceDisplacement(uniform,field,1000.f,0.f,kFlowTickSeconds)==field,"freeze preserves deformation");
    FlowGrid vortices{};
    for(int y=0;y<kSize;++y)for(int x=0;x<kSize;++x)
    {
        const float u=(x+.5f)/kSize,v=(y+.5f)/kSize,c=u<.5f?.3f:.7f;
        const float dx=u-c,dz=v-.5f,dir=u<.5f?1.f:-1.f;
        const float q=std::max(0.f,1.f-std::hypot(dx,dz)/.19f)*6.f;
        vortices[y*kSize+x]={EncodeVelocity(-dir*dz*q),EncodeVelocity(dir*dx*q)};
    }
    DisplacementGrid swirl{};
    for(int i=0;i<50;++i)swirl=AdvanceDisplacement(vortices,swirl,1000.f,20.f,kFlowTickSeconds);
    const auto left=SampleDisplacement(swirl,.3f,.6f),right=SampleDisplacement(swirl,.7f,.6f);
    Check(left.x<-.01f&&right.x>.01f,"counterrotating vortices");
    for(int i=0;i<1000;++i)
    {
        const FlowVector a{(i%100)/50.f-1.f,(i%17)/8.f-1.f},b{-a.x,a.z*.3f};
        const auto aa=PackDisplacement(a),bb=PackDisplacement(b);
        std::array<float,4> bytes{};
        for(int j=0;j<4;++j)bytes[j]=std::lerp(float(aa[j]),float(bb[j]),.37f);
        const auto d=DecodeDisplacement(bytes);
        Check(std::abs(d.x-std::lerp(a.x,b.x,.37f))<=1.6e-5f&&std::abs(d.z-std::lerp(a.z,b.z,.37f))<=1.6e-5f,"packed bilinear affine decode");
    }
    using Clock=std::chrono::steady_clock;
    auto t=Clock::now();for(int i=0;i<200;++i)swirl=AdvanceDisplacement(vortices,swirl,1000.f,20.f,kFlowTickSeconds);
    const auto step=std::chrono::duration<double,std::milli>(Clock::now()-t).count()/200.;
    t=Clock::now();unsigned sum=0;
    for(int j=0;j<100;++j)for(int y=0;y<128;++y)for(int x=0;x<128;++x)
       sum+=PackDisplacement(SampleDisplacement(swirl,(x+.5f)/128.f,(y+.5f)/128.f))[1];
    const auto pack=std::chrono::duration<double,std::milli>(Clock::now()-t).count()/100.;
    std::cout<<"PASS: CP3, legacy, CP2, malformed, signed brush, 1000 erosion/packing, 100 fixed ticks uniform/no reset, vortex, zero/seam/freeze\n";
    std::cout<<"CPU advance ms/step="<<step<<" pack ms/128^2="<<pack<<" checksum="<<sum<<" left="<<left.x<<" right="<<right.x<<"\n";
}
