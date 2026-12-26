#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <vector>

namespace Ailu
{
    inline constexpr unsigned kIesBakeWidth = 361, kIesBakeHeight = 722;
    // LM-63 Type C, complete standard vertical/horizontal coverage, TILT=NONE. Values in measured candela.
    inline bool DecodeIesLightProfile(const std::filesystem::path &path, std::vector<float> &pixels, std::string &error)
    {
        pixels.clear(); error.clear();
        const auto fail = [&](const char *message) { error = message; return false; };
        std::error_code ec;
        const auto size = std::filesystem::file_size(path, ec);
        if (ec || size == 0 || size > 64u*1024u*1024u) return fail("invalid IES file size");
        std::ifstream in(path, std::ios::binary);
        if (!in) return fail("cannot open IES");
        std::string line;
        bool tilt = false;
        while (std::getline(in, line))
        {
            const auto a = line.find_first_not_of(" \t\r"), b = line.find_last_not_of(" \t\r");
            if (a == std::string::npos) continue;
            line = line.substr(a, b-a+1);
            std::transform(line.begin(),line.end(),line.begin(),[](unsigned char c){return static_cast<char>(std::toupper(c));});
            if (line.rfind("TILT=",0) == 0)
            {
                if (line != "TILT=NONE") return fail("only TILT=NONE supported");
                tilt = true; break;
            }
        }
        if (!tilt) return fail("missing TILT=NONE");
        std::string rest((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>{});
        std::replace(rest.begin(), rest.end(), ',', ' ');
        std::istringstream s(rest); s.imbue(std::locale::classic());
        const auto read = [&](double &x) { return bool(s >> x) && std::isfinite(x); };
        std::array<double,13> h{};
        for (double &v : h) if (!read(v)) return fail("invalid LM63 header");
        const auto integer = [](double v) { return std::trunc(v) == v; };
        if (!integer(h[0]) || h[0]<1 || !(h[1]==-1 || h[1]>0) || h[2]<=0 || !integer(h[3]) || !integer(h[4]) ||
            h[3]<2 || h[4]<1 || h[3]>1000000 || h[4]>1000000 || h[3]*h[4]>1000000 || h[5]!=1 ||
            (h[6]!=1 && h[6]!=2) || h[10]!=1 || h[11]!=1 || h[12]<0)
            return fail("unsupported LM63 header (Type C, feet/metres, ballast/future=1, positive counts/multiplier)");
        const size_t nv=static_cast<size_t>(h[3]), nh=static_cast<size_t>(h[4]);
        std::vector<double> v(nv), p(nh), cd(nv*nh);
        const auto angles=[&](std::vector<double>& a,double max_angle)
        {
            for(size_t i=0;i<a.size();++i)
                if(!read(a[i])||a[i]<0||a[i]>max_angle||(i&&a[i]<=a[i-1])) return false;
            return true;
        };
        if (!angles(v,180)||!angles(p,360)||(v.front()!=0&&v.front()!=90)||(v.back()!=90&&v.back()!=180)||
            p.front()!=0||(nh>1&&p.back()!=90&&p.back()!=180&&p.back()!=360)) return fail("unsupported angular coverage/ordering");
        double peak=0, support=0;
        constexpr double maxf=(std::numeric_limits<float>::max)();
        for(size_t j=0;j<nh;++j) for(size_t i=0;i<nv;++i)
        {
            double q;
            if(!read(q)||q<0||q*h[2]>maxf) return fail("negative/nonfinite/overflow candela");
            const double c=q*h[2]; cd[j*nv+i]=c; peak=std::max(peak,c);
            if(c>0) support=std::max(support,v[std::min(i+1,nv-1)]);
        }
        s>>std::ws;
        if(!s.eof()) return fail("unexpected trailing candela data");
        if(peak<=0) return fail("zero flux");
        if(nh>1&&p.back()==360)
        {
            for(size_t i=0;i<nv;++i)
            {
                if(std::abs(cd[i]-cd[(nh-1)*nv+i])>1e-4*peak) return fail("nonperiodic 0/360 candela rows");
                cd[(nh-1)*nv+i]=cd[i]; // enforce exact periodic endpoint within measurement rounding tolerance
            }
        }
        peak=*std::max_element(cd.begin(),cd.end());
        constexpr double pi=3.14159265358979323846, rad=pi/180.0;
        std::vector<double> row_flux(nh,0.0);
        for(size_t j=0;j<nh;++j) for(size_t i=1;i<nv;++i)
        {
            const double a=v[i-1]*rad,b=v[i]*rad,d=b-a,c0=cd[j*nv+i-1],c1=cd[j*nv+i];
            row_flux[j]+=c0*(std::cos(a)-std::cos(b))+(c1-c0)/d*(std::sin(b)-std::sin(a)-d*std::cos(b));
        }
        double flux=0;
        if(nh==1) flux=row_flux[0]*2*pi;
        else
        {
            for(size_t j=1;j<nh;++j) flux+=(row_flux[j-1]+row_flux[j])*0.5*(p[j]-p[j-1])*rad;
            flux*=360.0/p.back();
        }
        if(!(flux>0)||!std::isfinite(flux)||flux>maxf||static_cast<float>(flux)<=0.f||static_cast<float>(peak)<=0.f)
            return fail("invalid integrated flux");
        const auto bracket=[](const std::vector<double>& a,double x)
        {
            auto hi=std::upper_bound(a.begin(),a.end(),x);
            return hi==a.begin()?size_t(0):hi==a.end()?a.size()-2:static_cast<size_t>(hi-a.begin()-1);
        };
        const auto sample=[&](double th,double ph)
        {
            if(th<v.front()||th>v.back()) return 0.0;
            if(nh==1) ph=0;
            else if(p.back()==90){ph=std::fmod(ph,180.0);ph=std::min(ph,180-ph);}
            else if(p.back()==180) ph=std::min(ph,360-ph);
            const size_t i=bracket(v,th); const double t=(th-v[i])/(v[i+1]-v[i]);
            const auto at=[&](size_t j){const double a=cd[j*nv+i],b=cd[j*nv+i+1];return a+(b-a)*t;};
            if(nh==1) return at(0);
            const size_t j=bracket(p,ph); const double a=at(j),b=at(j+1);
            return a+(b-a)*(ph-p[j])/(p[j+1]-p[j]);
        };
        const float fflux=static_cast<float>(flux), fpeak=static_cast<float>(peak);
        // Include the interpolation footprint conservatively so Spot coverage cannot truncate a nonzero lobe.
        const float fsupport=static_cast<float>(std::min(180.0,std::ceil(support*2.0)*0.5+0.5));
        pixels.resize(size_t(kIesBakeWidth)*kIesBakeHeight*4u);
        for(unsigned y=0;y<kIesBakeHeight;++y) for(unsigned x=0;x<kIesBakeWidth;++x)
        {
            const size_t i=(size_t(y)*kIesBakeWidth+x)*4u;
            pixels[i]=y==0?731249.0f:static_cast<float>(sample(x*0.5,(y-1)*0.5));
            pixels[i+1]=fflux;pixels[i+2]=fpeak;pixels[i+3]=fsupport;
        }
        return true;
    }
}
