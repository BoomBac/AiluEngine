#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Ailu::ECS::CloudCoveragePaint
{
    constexpr int kSize = 64;
    enum class ESourceRemap : std::uint32_t { kOff = 0u, kLinear = 1u, kSmoothstep = 2u };
    constexpr float kMinRemapSpan = 1e-6f;

    struct SourceRemap
    {
        ESourceRemap _mode = ESourceRemap::kOff;
        float _min = 0.0f;
        float _max = 1.0f;

        bool operator==(const SourceRemap &) const = default;

        float Apply(float coverage) const
        {
            if (_mode == ESourceRemap::kOff)
                return coverage;
            const float t = std::clamp((coverage - _min) / (_max - _min), 0.0f, 1.0f);
            return _mode == ESourceRemap::kSmoothstep ? t * t * (3.0f - 2.0f * t) : t;
        }
    };

    // Invalid pairs do not silently invert or threshold the texture. Canonical identity also keeps the bake cache stable.
    inline SourceRemap NormalizeSourceRemap(std::uint32_t mode, float lo, float hi)
    {
        if ((mode != 1u && mode != 2u) || !std::isfinite(lo) || !std::isfinite(hi))
            return {};
        lo = std::clamp(lo, 0.0f, 1.0f);
        hi = std::clamp(hi, 0.0f, 1.0f);
        if (hi - lo < kMinRemapSpan || (mode == 1u && lo == 0.0f && hi == 1.0f))
            return {};
        return {static_cast<ESourceRemap>(mode), lo, hi};
    }

    struct Pixel
    {
        std::uint8_t _target = 0;
        std::uint8_t _weight = 0;
    };
    using Grid = std::array<Pixel, kSize * kSize>;

    inline Grid Decode(std::string_view encoded)
    {
        Grid result{};
        if (encoded.size() != result.size() * 4)
            return result;
        const auto digit = [](char ch) -> int {
            if (ch >= '0' && ch <= '9') return ch - '0';
            if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
            return -1;
        };
        for (std::size_t i = 0; i < result.size(); ++i)
        {
            const int a = digit(encoded[i * 4]), b = digit(encoded[i * 4 + 1]);
            const int c = digit(encoded[i * 4 + 2]), d = digit(encoded[i * 4 + 3]);
            if (a < 0 || b < 0 || c < 0 || d < 0)
                return {};
            result[i] = {static_cast<std::uint8_t>(a * 16 + b), static_cast<std::uint8_t>(c * 16 + d)};
        }
        return result;
    }

    inline std::string Encode(const Grid &grid)
    {
        if (std::none_of(grid.begin(), grid.end(), [](Pixel p) { return p._weight != 0; }))
            return {};
        constexpr char digits[] = "0123456789abcdef";
        std::string result;
        result.reserve(grid.size() * 4);
        for (const auto &pixel : grid)
        {
            result.push_back(digits[pixel._target >> 4]);
            result.push_back(digits[pixel._target & 15]);
            result.push_back(digits[pixel._weight >> 4]);
            result.push_back(digits[pixel._weight & 15]);
        }
        return result;
    }

    inline std::uint8_t Quantize(float value)
    {
        return static_cast<std::uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    }

    // The viewport provides a world/region mask in texel space. Only the stamp bounds are traversed.
    template <typename Mask>
    inline void StampBrush(Grid &grid, float u, float v, float radius, float target, bool erase, float strength, float falloff, Mask mask)
    {
        if (!std::isfinite(u) || !std::isfinite(v) || !std::isfinite(radius) || !std::isfinite(target) ||
            !std::isfinite(strength) || !std::isfinite(falloff) || u < -0.5f || u > 1.5f || v < -0.5f || v > 1.5f)
            return;
        strength = std::clamp(strength, 0.0f, 1.0f);
        falloff = std::clamp(falloff, 0.0f, 1.0f);
        radius = std::clamp(radius, 1.0f / kSize, .5f);
        target = std::clamp(target, 0.0f, 1.0f);
        const auto first = [radius](float c) { return std::max(0, int(std::floor((c - radius) * kSize))); };
        const auto end = [radius](float c) { return std::min(kSize, int(std::ceil((c + radius) * kSize))); };
        for (int y = first(v); y < end(v); ++y)
        for (int x = first(u); x < end(u); ++x)
        {
            const float px = (x + .5f) / kSize, py = (y + .5f) / kSize;
            if (!mask(px, py))
                continue;
            const float dx = (px - u) / radius, dy = (py - v) / radius;
            const float distance = std::sqrt(dx * dx + dy * dy);
            if (distance >= 1.0f)
                continue;
            float a = falloff > 0.0f ? std::clamp((1.0f - distance) / falloff, 0.0f, 1.0f) : 1.0f;
            a = strength * a * a * (3.0f - 2.0f * a);
            if (a <= 0.0f)
                continue;
            auto &pixel = grid[y * kSize + x];
            const float old_weight = (pixel._weight / 255.0f) * (1.0f - a);
            if (erase)
                pixel._weight = Quantize(old_weight);
            else
            {
                const float weight = old_weight + a;
                pixel._target = Quantize((old_weight * (pixel._target / 255.0f) + a * target) / weight);
                pixel._weight = Quantize(weight);
            }
        }
    }

    inline void Stamp(Grid &grid, float u, float v, float radius, float target, bool erase)
    {
        StampBrush(grid, u, v, radius, target, erase, 1.0f, 1.0f / 3.0f, [](float, float) { return true; });
    }

    inline float Resolve(const Grid &grid, float base, float u, float v)
    {
        const float x = std::clamp(u * kSize - .5f, 0.0f, float(kSize - 1));
        const float y = std::clamp(v * kSize - .5f, 0.0f, float(kSize - 1));
        const int x0 = int(x), y0 = int(y);
        const int x1 = std::min(x0 + 1, kSize - 1), y1 = std::min(y0 + 1, kSize - 1);
        const auto value = [&](int ix, int iy) {
            const auto p = grid[iy * kSize + ix];
            return std::lerp(base, p._target / 255.0f, p._weight / 255.0f);
        };
        return std::lerp(std::lerp(value(x0, y0), value(x1, y0), x - x0),
                         std::lerp(value(x0, y1), value(x1, y1), x - x0), y - y0);
    }

    // CP2 stores two independently editable affine paint layers and a short
    // ordered list of editable 2D cloud stamps. Legacy 4-hex/texel coverage
    // remains valid. Stamps are rasterized on the CPU, not ray-marched.
    constexpr std::string_view kShapePrefix = "CP2:";
    constexpr std::string_view kFlowPrefix = "CP3:";
    constexpr size_t kGridHexSize = size_t(kSize) * kSize * 4;
    constexpr size_t kObjectHexSize = 40;
    constexpr size_t kFlowHexSize = kGridHexSize;
    constexpr size_t kFlowSettingsHexSize = 4;
    constexpr std::uint8_t kDefaultFlowSpeed = 32; // quarter metres per second: 8 m/s
    struct FlowPixel { std::uint8_t _x=128, _z=128; bool operator==(const FlowPixel &) const = default; };
    using FlowGrid = std::array<FlowPixel, kSize*kSize>;
    struct FlowVector { float x=0.f,z=0.f; bool operator==(const FlowVector &) const = default; };
    using DisplacementGrid = std::array<FlowVector,kSize*kSize>;
    constexpr float kFlowTickSeconds = .1f;
    inline float DecodeVelocity(std::uint8_t v) { return std::clamp((int(v)-128)/127.f,-1.f,1.f); }
    inline std::uint8_t EncodeVelocity(float v)
    { return static_cast<std::uint8_t>(128 + std::lround(std::clamp(v,-1.f,1.f)*127.f)); }
    inline bool HasFlow(const FlowGrid &g)
    { return std::any_of(g.begin(),g.end(),[](FlowPixel p){return p._x!=128 || p._z!=128;}); }
    constexpr size_t kMaxShapeObjects = 32;
    struct ShapeObject
    {
        float _u = .5f, _v = .5f, _rx = .1f, _rz = .1f, _rotation = 0.0f;
        float _falloff = .4f, _strength = .8f, _coverage = 1.0f, _type = .5f;
        std::uint16_t _channels = 3; // 1: coverage, 2: profile type
    };
    struct PaintDocument
    {
        Grid _coverage{}, _types{};
        std::vector<ShapeObject> _objects;
        FlowGrid _flow{};
        std::uint8_t _erosion_code=0; // 0 legacy, 1..255 boundary erosion strength 0..1
        std::uint8_t _flow_speed=kDefaultFlowSpeed;
    };
    inline bool HasOverrides(const Grid &g)
    {
        return std::any_of(g.begin(), g.end(), [](Pixel p) { return p._weight != 0; });
    }
    inline int HexDigit(char ch)
    {
        return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1;
    }
    inline bool IsHex(std::string_view v)
    {
        return std::all_of(v.begin(), v.end(), [](char c) { return HexDigit(c) >= 0; });
    }
    inline std::string FullGridHex(const Grid &grid)
    {
        auto result = Encode(grid);
        return result.empty() ? std::string(kGridHexSize, '0') : result;
    }
    inline void AppendHex16(std::string &s, std::uint16_t n)
    {
        constexpr char digit[] = "0123456789abcdef";
        for (int shift = 12; shift >= 0; shift -= 4) s.push_back(digit[(n >> shift) & 15]);
    }
    inline std::uint16_t ReadHex16(std::string_view s, size_t offset)
    {
        std::uint16_t n = 0;
        for (size_t i = 0; i != 4; ++i) n = static_cast<std::uint16_t>(n * 16 + HexDigit(s[offset+i]));
        return n;
    }
    inline bool IsFlowPayload(std::string_view s) { return s.starts_with(kFlowPrefix); }
    inline size_t ShapeBodyFixedSize(bool flow)
    { return 2*kGridHexSize + (flow ? kFlowHexSize+kFlowSettingsHexSize : 0); }
    inline bool PossiblePaintPayloadSize(size_t size)
    {
        if (size==0 || size==kGridHexSize) return true;
        for (bool flow : {false,true})
        {
            const size_t min_size=kShapePrefix.size()+ShapeBodyFixedSize(flow);
            if(size>=min_size && size<=min_size+kMaxShapeObjects*kObjectHexSize &&
                (size-min_size)%kObjectHexSize==0) return true;
        }
        return false;
    }
    inline bool ValidPaintPayload(std::string_view s)
    {
        if (s.empty()) return true;
        if (s.size()==kGridHexSize) return IsHex(s);
        const bool flow=IsFlowPayload(s);
        if ((!flow && !s.starts_with(kShapePrefix)) || !PossiblePaintPayloadSize(s.size())) return false;
        const size_t fixed=ShapeBodyFixedSize(flow);
        if(s.size()<kShapePrefix.size()+fixed) return false;
        const auto body=s.substr(kShapePrefix.size());
        const size_t object_bytes=body.size()-fixed;
        if(object_bytes%kObjectHexSize || object_bytes/kObjectHexSize>kMaxShapeObjects || !IsHex(body)) return false;
        for(size_t i=fixed;i<body.size();i+=kObjectHexSize)
        {
            const auto channels=ReadHex16(body,i+36);
            if(channels==0 || channels>3 || ReadHex16(body,i+8)==0 || ReadHex16(body,i+12)==0) return false;
        }
        return true;
    }
    inline std::uint8_t ReadHex8(std::string_view s,size_t i)
    {return static_cast<std::uint8_t>(HexDigit(s[i])*16+HexDigit(s[i+1]));}
    inline void AppendHex8(std::string &s,std::uint8_t v)
    {
        constexpr char digits[]="0123456789abcdef";
        s.push_back(digits[v>>4]);s.push_back(digits[v&15]);
    }
    inline PaintDocument DecodeDocument(std::string_view s)
    {
        PaintDocument result;
        if(!ValidPaintPayload(s)||s.empty())return result;
        if(s.size()==kGridHexSize){result._coverage=Decode(s);return result;}
        const bool flow=IsFlowPayload(s);
        const auto body=s.substr(kShapePrefix.size());
        result._coverage=Decode(body.substr(0,kGridHexSize));
        result._types=Decode(body.substr(kGridHexSize,kGridHexSize));
        if(flow)
        {
            for(size_t i=0;i<result._flow.size();++i)
                result._flow[i]={ReadHex8(body,2*kGridHexSize+4*i),ReadHex8(body,2*kGridHexSize+4*i+2)};
            result._erosion_code=ReadHex8(body,2*kGridHexSize+kFlowHexSize);
            result._flow_speed=ReadHex8(body,2*kGridHexSize+kFlowHexSize+2);
        }
        for(size_t i=ShapeBodyFixedSize(flow);i<body.size();i+=kObjectHexSize)
        {
            auto f=[&](size_t shift){return ReadHex16(body,i+shift)/65535.f;};
            ShapeObject o;
            o._u=f(0);o._v=f(4);o._rx=f(8);o._rz=f(12);o._rotation=f(16);
            o._falloff=f(20);o._strength=f(24);o._coverage=f(28);o._type=f(32);
            o._channels=ReadHex16(body,i+36);result._objects.push_back(o);
        }
        return result;
    }
    inline std::string EncodeDocument(const PaintDocument &doc)
    {
        const bool flow=HasFlow(doc._flow)||doc._erosion_code||doc._flow_speed!=kDefaultFlowSpeed;
        if(!flow&&!HasOverrides(doc._types)&&doc._objects.empty())return Encode(doc._coverage);
        if(doc._objects.size()>kMaxShapeObjects)return {};
        std::string s(flow?kFlowPrefix:kShapePrefix);
        s+=FullGridHex(doc._coverage);s+=FullGridHex(doc._types);
        if(flow)
        {
            for(auto v:doc._flow){AppendHex8(s,v._x);AppendHex8(s,v._z);}
            AppendHex8(s,doc._erosion_code);AppendHex8(s,doc._flow_speed);
        }
        for(const auto&o:doc._objects)
        {
            const float values[]={o._u,o._v,o._rx,o._rz,o._rotation,o._falloff,o._strength,o._coverage,o._type};
            if(o._channels==0||o._channels>3||!std::all_of(std::begin(values),std::end(values),[](float f){return std::isfinite(f);}))return {};
            for(float f:values)AppendHex16(s,static_cast<std::uint16_t>(std::lround(std::clamp(f,0.f,1.f)*65535.f)));
            AppendHex16(s,o._channels);
        }
        return ValidPaintPayload(s)?s:std::string{};
    }
    inline float ObjectDistance(const ShapeObject &o, float u, float v)
    {
        const float angle = o._rotation * 6.28318530718f;
        const float c=std::cos(angle), s=std::sin(angle);
        const float dx=u-o._u, dy=v-o._v;
        const float x=(dx*c+dy*s)/std::max(o._rx,1.f/kSize);
        const float y=(dy*c-dx*s)/std::max(o._rz,1.f/kSize);
        return std::sqrt(x*x+y*y);
    }
    inline void CompositePixel(Pixel &p, float target, float alpha)
    {
        alpha=std::clamp(alpha,0.f,1.f);
        if (alpha<=0.f) return;
        const float old=p._weight/255.f*(1.f-alpha);
        const float w=old+alpha;
        p={Quantize((old*(p._target/255.f)+alpha*target)/w), Quantize(w)};
    }
    inline PaintDocument RasterizeDocument(PaintDocument doc)
    {
        for (const auto &o : doc._objects)
            for (int y=0;y<kSize;++y) for (int x=0;x<kSize;++x)
            {
                const float d=ObjectDistance(o,(x+.5f)/kSize,(y+.5f)/kSize);
                if (d>=1.f) continue;
                const float f=o._falloff>0.f ? std::clamp((1.f-d)/o._falloff,0.f,1.f) : 1.f;
                const float a = o._strength*f*f*(3.f-2.f*f);
                if (o._channels&1) CompositePixel(doc._coverage[y*kSize+x],o._coverage,a);
                if (o._channels&2) CompositePixel(doc._types[y*kSize+x],o._type,a);
            }
        doc._objects.clear();
        return doc;
    }
    // Affine representation: filter add and retain independently, which
    // avoids interpolating a target from unpainted texels into the profile.
    inline std::array<float,2> ResolveAffine(const Grid &grid,float u,float v)
    {
        const float add=Resolve(grid,0.f,u,v);
        const float retain=std::clamp(Resolve(grid,1.f,u,v)-add,0.f,1.f);
        return {add,retain};
    }
    inline FlowPixel BlendFlowPixel(FlowPixel old,FlowVector target,float alpha)
    {
        return {EncodeVelocity(std::lerp(DecodeVelocity(old._x),target.x,alpha)),
                EncodeVelocity(std::lerp(DecodeVelocity(old._z),target.z,alpha))};
    }
    template<typename Read>
    inline FlowVector BilinearFlow(float u,float v,Read read)
    {
        if(u<0.f||v<0.f||u>1.f||v>1.f)return {};
        const float x=std::clamp(u*kSize-.5f,0.f,float(kSize-1)),y=std::clamp(v*kSize-.5f,0.f,float(kSize-1));
        const int x0=int(x),y0=int(y),x1=std::min(x0+1,kSize-1),y1=std::min(y0+1,kSize-1);
        const auto a=read(x0,y0),b=read(x1,y0),c=read(x0,y1),d=read(x1,y1);
        return {std::lerp(std::lerp(a.x,b.x,x-x0),std::lerp(c.x,d.x,x-x0),y-y0),
                std::lerp(std::lerp(a.z,b.z,x-x0),std::lerp(c.z,d.z,x-x0),y-y0)};
    }
    inline FlowVector SampleVelocity(const FlowGrid &g,float u,float v,float speed)
    {
        auto f=BilinearFlow(u,v,[&](int x,int y){const auto p=g[y*kSize+x];return FlowVector{DecodeVelocity(p._x),DecodeVelocity(p._z)};});
        // Zero velocity in the boundary texel ring, taper within 2 cells.
        const float e=std::min({u,v,1.f-u,1.f-v});
        const float w=std::clamp((e*kSize-.5f)/2.f,0.f,1.f);
        const float gain=speed*w*w*(3.f-2.f*w);
        return {f.x*gain,f.z*gain};
    }
    inline FlowVector SampleDisplacement(const DisplacementGrid &g,float u,float v)
    {return BilinearFlow(u,v,[&](int x,int y){return g[y*kSize+x];});}
    // Semi-Lagrangian backward midpoint tracing of the coordinate-displacement
    // field. The displacement is normalized by the authored weather domain.
    // A stationary flow reproduces d(t+dt)=d(t)+v*dt in the interior.
    inline DisplacementGrid AdvanceDisplacement(const FlowGrid &velocity,const DisplacementGrid &old,
                                                float extent_m,float speed_mps,float dt)
    {
        if(!std::isfinite(extent_m)||!std::isfinite(speed_mps)||!std::isfinite(dt)||
           extent_m<=0.f||speed_mps<=0.f||dt<=0.f)return old;
        DisplacementGrid next{};
        const float step=dt/extent_m;
        for(int y=0;y<kSize;++y)for(int x=0;x<kSize;++x)
        {
            // Keep the outer texel ring anchored. Outside the map the shader
            // does not sample displacement, so the bilinear seam is continuous.
            if(x==0||y==0||x==kSize-1||y==kSize-1)continue;
            const float u=(x+.5f)/kSize,v=(y+.5f)/kSize;
            auto v0=SampleVelocity(velocity,u,v,speed_mps);
            auto vm=SampleVelocity(velocity,u-.5f*step*v0.x,v-.5f*step*v0.z,speed_mps);
            const float dx=step*vm.x,dz=step*vm.z;
            const auto d=SampleDisplacement(old,u-dx,v-dz);
            next[y*kSize+x]={std::clamp(d.x+dx,-1.f,1.f),std::clamp(d.z+dz,-1.f,1.f)};
        }
        return next;
    }
    inline std::array<std::uint8_t,4> PackDisplacement(FlowVector d)
    {
        const auto pack=[](float x){return static_cast<std::uint16_t>(32768+std::lround(std::clamp(x,-1.f,1.f)*32767.f));};
        const auto x=pack(d.x),z=pack(d.z);
        return {static_cast<std::uint8_t>(x>>8),static_cast<std::uint8_t>(x&255),
                static_cast<std::uint8_t>(z>>8),static_cast<std::uint8_t>(z&255)};
    }
    inline FlowVector DecodeDisplacement(std::array<float,4> b)
    {
        return {(b[0]*256.f+b[1]-32768.f)/32767.f,(b[2]*256.f+b[3]-32768.f)/32767.f};
    }
    // Mirror shader: preserve the old fixed detail erosion unless explicitly
    // enabled. Boundary loss vanishes in a fully supported macro/height core.
    inline float ErodeBody(float macro,float vertical,float detail,std::uint8_t code)
    {
        const float body=macro*vertical;
        float loss=.17f*(1.f-detail);
        if(code)
        {
            const float edge=1.f-std::min(macro,vertical);
            loss=((code-1)/254.f)*edge*(1.f-detail);
        }
        return std::clamp(body-loss,0.f,1.f);
    }
}
