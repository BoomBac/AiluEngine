#include "Weather/SnowfallLattice.h"
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
using namespace Ailu::Snowfall;
namespace
{
    unsigned checks=0;
    void Check(bool ok,const char *what) { ++checks; if(!ok) throw std::runtime_error(what); }
    bool Near(double a,double b,double e=1e-6) { return std::abs(a-b)<e; }
}
int main()
{
    try
    {
        Check(Near(DensityMultiplier(std::numeric_limits<float>::quiet_NaN()),1),"nonfinite density");
        Check(DensityMultiplier(-1)==0 && DensityMultiplier(99)==16,"bounded density");
        Check(Near(SizeMeters(-1),.005)&&Near(SizeMeters(std::numeric_limits<float>::infinity()),.022),"size sanitize");
        Check(Near(FallSpeedMps(99),5)&&Near(FlutterMeters(-1),0),"motion sanitize");
        Check(Near(DensityLayers(.4f,.25f,8),.8),"effective precipitation once");
        Check(Near(NominalParticlesPerCubicMeter(16),512.0/27.0),"density units");
        Check(SlotsForLayers(0)==0 && SlotsForLayers(.01f)==32 && SlotsForLayers(1)==32 &&
              SlotsForLayers(1.01f)==64 && SlotsForLayers(8)==256 && SlotsForLayers(16)==512,"layer allocation");
        for(unsigned slot=0;slot<512;++slot)
        {
            for(unsigned n=0;n<16;++n)
            {
                const float h=static_cast<float>(n)/16.0f;
                float last=0;
                for(unsigned i=0;i<=128;++i)
                {
                    const float density=16.0f*static_cast<float>(i)/128.0f;
                    const float a=LayerOpacity(slot,h,density);
                    Check(a>=last && a>=0 && a<=1,"monotone opacity");
                    if(slot>=SlotsForLayers(density)) Check(a==0,"undispatched slot not visible");
                    if(density>=static_cast<float>(slot/32u+1u)) Check(a==1,"full prefix independent of capacity");
                    last=a;
                }
            }
        }
        for(unsigned l=1;l<16;++l)
        {
            const unsigned old_slot=(l-1u)*32u+31u,new_slot=l*32u;
            Check(LayerOpacity(old_slot,.99f,static_cast<float>(l))==1 &&
                  LayerOpacity(new_slot,0.0f,static_cast<float>(l))==0 &&
                  LayerOpacity(new_slot,0.0f,static_cast<float>(l)+1e-6f)<.001f,"continuous layer boundary");
        }
        double displacement=0;
        Check(IntegrateFall(displacement,30,1.0/60.0,1.2f)&&Near(displacement,.6),"first speed");
        const double before=displacement;
        Check(IntegrateFall(displacement,0,1.0/60.0,5.0f)&&displacement==before,"speed edit no displacement");
        Check(IntegrateFall(displacement,30,1.0/60.0,2.4f)&&Near(displacement,1.8),"second speed integrated");
        Check(!IntegrateFall(displacement,1,1.0/60.0,std::numeric_limits<float>::quiet_NaN())&&Near(displacement,1.8),"invalid motion");
        // Every selected cell cube is contained in this larger sphere by its
        // center radius + cube radius, independently of grid alignment.
        for(unsigned slots:{32u,128u,256u,288u,512u})
        {
            const double c=kCellSizeMeters;
            const double r=DomainRadiusCap(slots)+c*std::sqrt(3.0)+kMaxFlutterMeters+std::sqrt(.5)*kMaxSizeMeters;
            const double max_cells=(4.0/3.0)*3.14159265358979323846*r*r*r/(c*c*c);
            Check(max_cells*slots<kSceneDomainParticleBudget,"conservative quota");
        }
        std::printf("SnowfallLatticeSmoke PASS checks=%u\n",checks);
        return 0;
    }
    catch(const std::exception &e)
    {
        std::fprintf(stderr,"SnowfallLatticeSmoke FAIL (%u): %s\n",checks,e.what());
        return 1;
    }
}
