#include "Scene/CloudCoveragePaint.h"
#include <iostream>
#include <stdexcept>
using namespace Ailu::ECS::CloudCoveragePaint;
static void Check(bool b,const char *msg){if(!b) throw std::runtime_error(msg);}
int main()
{
    PaintDocument d;
    Stamp(d._coverage,.2f,.2f,.08f,1.f,false);
    const auto old=Encode(d._coverage);
    Check(EncodeDocument(d)==old,"legacy encoding is byte-identical");
    Check(EncodeDocument(DecodeDocument(old))==old,"legacy roundtrip");
    Stamp(d._types,.2f,.2f,.08f,.7f,false);
    ShapeObject o;
    o._u=.7f; o._v=.5f; o._rx=.15f; o._rz=.05f; o._strength=1.f; o._type=1.f;
    d._objects.push_back(o);
    auto encoded=EncodeDocument(d);
    Check(ValidPaintPayload(encoded)&&encoded.starts_with(kShapePrefix),"modern encoding");
    auto roundtrip=DecodeDocument(encoded);
    Check(EncodeDocument(roundtrip)==encoded,"modern canonical roundtrip");
    Check(roundtrip._objects.size()==1,"object persisted");
    Check(!ValidPaintPayload(encoded+"0")&&!ValidPaintPayload("CP2:")&&!ValidPaintPayload("xxxx"),"malformed payload");
    auto bad=encoded; bad.back()='z'; Check(!ValidPaintPayload(bad),"invalid hex");
    auto baked=RasterizeDocument(roundtrip);
    Check(Resolve(baked._coverage,0.f,.7f,.5f)>.99f,"stamp coverage");
    Check(Resolve(baked._types,0.f,.7f,.5f)>.99f,"stamp type");
    Check(Resolve(baked._coverage,0.f,.8f,.5f)>.5f && Resolve(baked._coverage,0.f,.7f,.6f)==0,"elliptic shape");
    const auto affine=ResolveAffine(baked._types,.7f,.5f);
    Check(affine[0]>.99f&&affine[1]<.01f,"painted affine profile");
    const auto clear=ResolveAffine(baked._types,.9f,.9f);
    Check(clear[0]==0.f&&clear[1]==1.f,"unpainted profile unchanged");
    roundtrip._objects[0]._rotation=.25f;
    auto rotated=RasterizeDocument(roundtrip);
    Check(Resolve(rotated._coverage,0.f,.8f,.5f)==0 && Resolve(rotated._coverage,0.f,.7f,.6f)>.5f,"rotation changes axes");
    roundtrip._objects[0]._u=.4f;
    auto moved=RasterizeDocument(roundtrip);
    Check(Resolve(moved._coverage,0.f,.7f,.5f)==0&&Resolve(moved._coverage,0.f,.4f,.5f)>.99f,"moving restores underlying field");
    roundtrip._objects.clear();
    auto deleted=RasterizeDocument(roundtrip);
    Check(Resolve(deleted._coverage,0.f,.4f,.5f)==0,"deletion restores brush");
    Check(EncodeDocument(DecodeDocument(encoded))==encoded,"undo-style document restoration");
    for(int i=0;i<1000;++i)
    {
        const float u=float(i%100)/99.f,v=float(i/100)/9.f,b=.37f;
        auto pair=ResolveAffine(baked._types,u,v);
        Check(std::abs((pair[0]+pair[1]*b)-Resolve(baked._types,b,u,v))<1e-6f,"affine bilinear equivalence");
    }
    std::cout<<"CloudShapePaintSmoke PASS: legacy, CP2, malformed, rotate, move, delete, undo payload, 1000 affine cases\n";
}