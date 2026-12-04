#include "Vfx/VfxCodec.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>

namespace Ailu
{
    namespace
    {
        using Value = rapidjson::Value;
        using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
        constexpr u32 kMaxEmitters = 256, kMaxCapacity = 65536, kMaxBursts = 4096, kMaxKeys = 256;
        constexpr u64 kMaxEffectCapacity = 262144;
        constexpr f32 kMaxScalarMagnitude = 1000000.0f;

        bool Error(VfxCodecResult *out, const char *code, String path, String message, String expected = {}, String actual = {})
        {
            if (out)
            {
                out->_success = false;
                out->_error_code = code;
                out->_message = message;
                out->_diagnostics.push_back({code, std::move(path), std::move(message), std::move(expected), std::move(actual)});
            }
            return false;
        }

        const Value *Get(const Value &v, const char *key) { return v.IsObject() && v.HasMember(key) ? &v[key] : nullptr; }

        bool Object(const Value &v, std::initializer_list<const char *> names, const String &path, VfxCodecResult *out)
        {
            if (!v.IsObject()) return Error(out, "invalid_type", path, "Expected an object", "object", "invalid");
            std::set<String> seen;
            for (auto i = v.MemberBegin(); i != v.MemberEnd(); ++i)
            {
                String name(i->name.GetString(), i->name.GetStringLength());
                if (!seen.insert(name).second) return Error(out, "duplicate_field", path + "." + name, "Duplicate object key is not allowed");
                bool found = false;
                for (const char *candidate: names)
                    if (name == candidate)
                    {
                        found = true;
                        break;
                    }
                if (!found) return Error(out, "unknown_field", path + "." + name, "Unknown field");
            }
            return true;
        }

        bool Float(const Value &v, f32 &out, const String &path, VfxCodecResult *result)
        {
            if (!v.IsNumber() || !std::isfinite(v.GetDouble()) || std::abs(v.GetDouble()) > std::numeric_limits<f32>::max())
                return Error(result, "invalid_number", path, "Expected a finite 32-bit number", "finite number", "invalid");
            out = static_cast<f32>(v.GetDouble());
            return true;
        }

        bool GetFloat(const Value &v, const char *key, f32 &out, const String &path, VfxCodecResult *result)
        {
            const Value *x = Get(v, key);
            return !x || Float(*x, out, path + "." + key, result);
        }

        bool GetBool(const Value &v, const char *key, bool &out, const String &path, VfxCodecResult *result)
        {
            const Value *x = Get(v, key);
            if (!x) return true;
            if (!x->IsBool()) return Error(result, "invalid_type", path + "." + key, "Expected boolean");
            out = x->GetBool();
            return true;
        }

        bool GetUInt(const Value &v, const char *key, u32 &out, const String &path, VfxCodecResult *result)
        {
            const Value *x = Get(v, key);
            if (!x) return true;
            if (!x->IsUint()) return Error(result, "invalid_integer", path + "." + key, "Expected unsigned integer");
            out = x->GetUint();
            return true;
        }

        bool GetString(const Value &v, const char *key, String &out, const String &path, VfxCodecResult *result)
        {
            const Value *x = Get(v, key);
            if (!x) return true;
            if (!x->IsString()) return Error(result, "invalid_type", path + "." + key, "Expected string");
            out.assign(x->GetString(), x->GetStringLength());
            return true;
        }

        template<size_t N>
        bool Vec(const Value &v, f32 (&out)[N], const String &path, VfxCodecResult *result)
        {
            if (!v.IsArray() || v.Size() != N) return Error(result, "invalid_vector", path, "Unexpected vector size", std::to_string(N), "invalid");
            for (u32 i = 0; i < N; ++i)
                if (!Float(v[i], out[i], path + "[" + std::to_string(i) + "]", result)) return false;
            return true;
        }

        bool GuidField(const Value &v, const char *key, Guid &out, const String &path, VfxCodecResult *result)
        {
            String text;
            if (!GetString(v, key, text, path, result)) return false;
            if (!Get(v, key)) return true;
            if (text.empty())
            {
                out = Guid::EmptyGuid();
                return true;
            }
            Guid id(text);
            bool valid = text.size() == 36 && id.IsValid();
            for (size_t i = 0; valid && i < text.size(); ++i)
            {
                const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
                valid = dash ? text[i] == '-' : std::isxdigit(static_cast<unsigned char>(text[i])) != 0;
            }
            if (!valid) return Error(result, "invalid_guid", path + "." + key, "Invalid GUID", "36-character hexadecimal GUID", text);
            out = id;
            return true;
        }

        bool GuidTextValid(const Guid &id)
        {
            const String &text = id.ToString();
            if (text.size() != 36 || !id.IsValid()) return false;
            for (size_t i = 0; i < text.size(); ++i)
            {
                const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
                if (dash ? text[i] != '-' : !std::isxdigit(static_cast<unsigned char>(text[i]))) return false;
            }
            return true;
        }

        bool Scalar(const Value &v, VfxScalar &out, const String &path, VfxCodecResult *result)
        {
            if (v.IsNumber())
            {
                if (!Float(v, out._min, path, result)) return false;
                out._max = out._min;
                return true;
            }
            if (!Object(v, {"range"}, path, result)) return false;
            const Value *range = Get(v, "range");
            if (!range || !range->IsArray() || range->Size() != 2) return Error(result, "invalid_range", path, "Expected [min,max] range");
            if (!Float((*range)[0], out._min, path + ".range[0]", result) || !Float((*range)[1], out._max, path + ".range[1]", result)) return false;
            return out._min <= out._max || Error(result, "invalid_range", path, "Range minimum exceeds maximum");
        }

        bool Curve(const Value &v, VfxCurve &out, const String &path, VfxCodecResult *result)
        {
            if (!v.IsArray() || !v.Size() || v.Size() > kMaxKeys) return Error(result, "invalid_curve", path, "Expected bounded non-empty key array");
            out._keys.clear();
            for (u32 i = 0; i < v.Size(); ++i)
            {
                String p = path + "[" + std::to_string(i) + "]";
                if (!Object(v[i], {"t", "value"}, p, result) || !Get(v[i], "t") || !Get(v[i], "value"))
                    return Error(result, "missing_field", p, "Curve key requires t and value");
                VfxCurveKey k;
                if (!GetFloat(v[i], "t", k._time, p, result) || !GetFloat(v[i], "value", k._value, p, result)) return false;
                out._keys.push_back(k);
            }
            return true;
        }

        bool Gradient(const Value &v, VfxGradient &out, const String &path, VfxCodecResult *result)
        {
            if (!v.IsArray() || !v.Size() || v.Size() > kMaxKeys) return Error(result, "invalid_gradient", path, "Expected bounded non-empty key array");
            out._keys.clear();
            for (u32 i = 0; i < v.Size(); ++i)
            {
                String p = path + "[" + std::to_string(i) + "]";
                if (!Object(v[i], {"t", "color"}, p, result) || !Get(v[i], "t") || !Get(v[i], "color"))
                    return Error(result, "missing_field", p, "Gradient key requires t and color");
                VfxColorKey k;
                f32 c[4]{};
                const Value *color = Get(v[i], "color");
                if (!GetFloat(v[i], "t", k._time, p, result) || !color || !Vec(*color, c, p + ".color", result)) return false;
                k._color = Vector4f(c[0], c[1], c[2], c[3]);
                out._keys.push_back(k);
            }
            return true;
        }

        bool ParseEmitter(const Value &v, VfxEmitterDesc &e, const String &p, VfxCodecResult *r)
        {
            if (!Object(v,
                        {"id", "name", "enabled", "backend", "space", "capacity", "start_delay", "duration", "loop", "emission", "initialize", "update",
                         "renderers"},
                        p, r))
                return false;
            if (!GuidField(v, "id", e._id, p, r) || !GetString(v, "name", e._name, p, r) || !GetBool(v, "enabled", e._enabled, p, r) ||
                !GetUInt(v, "capacity", e._capacity, p, r) || !GetFloat(v, "start_delay", e._start_delay, p, r) ||
                !GetFloat(v, "duration", e._duration, p, r) || !GetBool(v, "loop", e._loop, p, r))
                return false;
            String backend = "cpu", space = "local";
            if (!GetString(v, "backend", backend, p, r) || !GetString(v, "space", space, p, r)) return false;
            if (backend == "gpu") return Error(r, "unsupported_backend", p + ".backend", "GPU simulation is not implemented", "cpu", backend);
            if (backend != "cpu") return Error(r, "invalid_enum", p + ".backend", "Unknown backend", "cpu", backend);
            if (space == "local") e._space = EVfxSimulationSpace::kLocal;
            else if (space == "world")
                e._space = EVfxSimulationSpace::kWorld;
            else
                return Error(r, "invalid_enum", p + ".space", "Unknown space", "local/world", space);
            if (const Value *em = Get(v, "emission"))
            {
                if (!Object(*em, {"rate", "bursts"}, p + ".emission", r) || !GetFloat(*em, "rate", e._emission._rate, p + ".emission", r)) return false;
                if (const Value *bs = Get(*em, "bursts"))
                {
                    if (!bs->IsArray() || bs->Size() > kMaxBursts) return Error(r, "burst_limit", p + ".emission.bursts", "Burst count exceeds limit");
                    e._emission._bursts.clear();
                    for (u32 i = 0; i < bs->Size(); ++i)
                    {
                        String q = p + ".emission.bursts[" + std::to_string(i) + "]";
                        VfxBurstDesc b;
                        if (!Object((*bs)[i], {"time", "count"}, q, r)) return false;
                        if (!Get((*bs)[i], "time") || !Get((*bs)[i], "count")) return Error(r, "missing_field", q, "Burst requires time and count");
                        if (!GetFloat((*bs)[i], "time", b._time, q, r) || !GetUInt((*bs)[i], "count", b._count, q, r)) return false;
                        e._emission._bursts.push_back(b);
                    }
                }
            }
            if (const Value *in = Get(v, "initialize"))
            {
                if (!Object(*in, {"shape", "lifetime", "speed", "size", "rotation", "color", "direction"}, p + ".initialize", r)) return false;
                if (const Value *s = Get(*in, "shape"))
                {
                    if (!Object(*s, {"type", "distribution", "size", "radius", "angle_degrees"}, p + ".initialize.shape", r)) return false;
                    String t = "point", d = "volume";
                    if (!GetString(*s, "type", t, p + ".initialize.shape", r) || !GetString(*s, "distribution", d, p + ".initialize.shape", r)) return false;
                    if (t == "point") e._initialize._shape._type = EVfxShape::kPoint;
                    else if (t == "sphere")
                        e._initialize._shape._type = EVfxShape::kSphere;
                    else if (t == "box")
                        e._initialize._shape._type = EVfxShape::kBox;
                    else if (t == "cone")
                        e._initialize._shape._type = EVfxShape::kCone;
                    else if (t == "circle")
                        e._initialize._shape._type = EVfxShape::kCircle;
                    else
                        return Error(r, "invalid_enum", p + ".initialize.shape.type", "Unknown shape", "point/sphere/box/cone/circle", t);
                    if (d == "volume") e._initialize._shape._distribution = EVfxDistribution::kVolume;
                    else if (d == "surface")
                        e._initialize._shape._distribution = EVfxDistribution::kSurface;
                    else
                        return Error(r, "invalid_enum", p + ".initialize.shape.distribution", "Unknown distribution", "volume/surface", d);
                    if (const Value *size = Get(*s, "size"))
                    {
                        f32 x[3]{};
                        if (!Vec(*size, x, p + ".initialize.shape.size", r)) return false;
                        e._initialize._shape._size = Vector3f(x[0], x[1], x[2]);
                    }
                    if (!GetFloat(*s, "radius", e._initialize._shape._radius, p + ".initialize.shape", r) ||
                        !GetFloat(*s, "angle_degrees", e._initialize._shape._angle_degrees, p + ".initialize.shape", r))
                        return false;
                }
                auto scalar = [&](const char *k, VfxScalar &x)
                {
                    const Value *f = Get(*in, k);
                    return !f || Scalar(*f, x, p + ".initialize." + k, r);
                };
                if (!scalar("lifetime", e._initialize._lifetime) || !scalar("speed", e._initialize._speed) ||
                    !scalar("rotation", e._initialize._rotation_degrees))
                    return false;
                if (const Value *size = Get(*in, "size"))
                {
                    if (!size->IsArray() || size->Size() != 2) return Error(r, "invalid_size", p + ".initialize.size", "Expected two scalar sizes");
                    if (!Scalar((*size)[0], e._initialize._size_x, p + ".initialize.size[0]", r) ||
                        !Scalar((*size)[1], e._initialize._size_y, p + ".initialize.size[1]", r))
                        return false;
                }
                if (const Value *c = Get(*in, "color"))
                {
                    f32 x[4]{};
                    if (!Vec(*c, x, p + ".initialize.color", r)) return false;
                    e._initialize._color = Vector4f(x[0], x[1], x[2], x[3]);
                }
                if (const Value *d = Get(*in, "direction"))
                {
                    f32 x[3]{};
                    if (!Vec(*d, x, p + ".initialize.direction", r)) return false;
                    e._initialize._direction = Vector3f(x[0], x[1], x[2]);
                }
            }
            if (const Value *u = Get(v, "update"))
            {
                if (!Object(*u, {"gravity", "acceleration", "drag", "angular_velocity_degrees", "size_over_lifetime", "color_over_lifetime"}, p + ".update",
                            r) ||
                    !GetFloat(*u, "drag", e._update._drag, p + ".update", r) ||
                    !GetFloat(*u, "angular_velocity_degrees", e._update._angular_velocity_degrees, p + ".update", r))
                    return false;
                if (const Value *g = Get(*u, "gravity"))
                {
                    f32 x[3]{};
                    if (!Vec(*g, x, p + ".update.gravity", r)) return false;
                    e._update._gravity = Vector3f(x[0], x[1], x[2]);
                }
                if (const Value *a = Get(*u, "acceleration"))
                {
                    f32 x[3]{};
                    if (!Vec(*a, x, p + ".update.acceleration", r)) return false;
                    e._update._acceleration = Vector3f(x[0], x[1], x[2]);
                }
                if (const Value *c = Get(*u, "size_over_lifetime"))
                    if (!Curve(*c, e._update._size_over_lifetime, p + ".update.size_over_lifetime", r)) return false;
                if (const Value *g = Get(*u, "color_over_lifetime"))
                    if (!Gradient(*g, e._update._color_over_lifetime, p + ".update.color_over_lifetime", r)) return false;
            }
            if (const Value *rs = Get(v, "renderers"))
            {
                if (!rs->IsArray() || rs->Size() > 16) return Error(r, "renderer_limit", p + ".renderers", "Renderer count exceeds limit");
                e._renderers.clear();
                for (u32 i = 0; i < rs->Size(); ++i)
                {
                    const Value &x = (*rs)[i];
                    String q = p + ".renderers[" + std::to_string(i) + "]";
                    if (!Object(x,
                                {"id", "type", "blend", "sort", "material_guid", "texture_guid", "flipbook_columns", "flipbook_rows", "soft_particle_distance"},
                                q, r))
                        return false;
                    VfxRendererDesc d;
                    String t = "billboard", b = "alpha", s = "back_to_front";
                    if (!GuidField(x, "id", d._id, q, r) || !GetString(x, "type", t, q, r) || !GetString(x, "blend", b, q, r) ||
                        !GetString(x, "sort", s, q, r) || !GuidField(x, "material_guid", d._material_guid, q, r) ||
                        !GuidField(x, "texture_guid", d._texture_guid, q, r) || !GetUInt(x, "flipbook_columns", d._flipbook_columns, q, r) ||
                        !GetUInt(x, "flipbook_rows", d._flipbook_rows, q, r) || !GetFloat(x, "soft_particle_distance", d._soft_particle_distance, q, r))
                        return false;
                    if (t == "billboard") d._type = EVfxRendererType::kBillboard;
                    else if (t == "stretched_billboard")
                        d._type = EVfxRendererType::kStretchedBillboard;
                    else if (t == "flipbook")
                        d._type = EVfxRendererType::kFlipbook;
                    else if (t == "mesh" || t == "trail")
                        return Error(r, "unsupported_renderer", q + ".type", "Reserved renderer is not implemented");
                    else
                        return Error(r, "invalid_enum", q + ".type", "Unknown renderer type");
                    if (b == "alpha") d._blend = EVfxBlendMode::kAlpha;
                    else if (b == "additive")
                        d._blend = EVfxBlendMode::kAdditive;
                    else if (b == "premultiplied")
                        d._blend = EVfxBlendMode::kPremultiplied;
                    else
                        return Error(r, "invalid_enum", q + ".blend", "Unknown blend mode");
                    if (s == "none") d._sort = EVfxSortMode::kNone;
                    else if (s == "back_to_front")
                        d._sort = EVfxSortMode::kBackToFront;
                    else if (s == "front_to_back")
                        d._sort = EVfxSortMode::kFrontToBack;
                    else
                        return Error(r, "invalid_enum", q + ".sort", "Unknown sort mode");
                    e._renderers.push_back(std::move(d));
                }
            }
            return true;
        }
    }// namespace

    bool ValidateVfxEffect(const VfxEffectDesc &desc, VfxCodecResult *result)
    {
        if (result) *result = {};
        if (desc._emitters.size() > kMaxEmitters) return Error(result, "emitter_limit", "emitters", "Emitter count exceeds 256");
        u64 total = 0;
        std::set<Guid> ids;
        for (size_t i = 0; i < desc._emitters.size(); ++i)
        {
            const auto &e = desc._emitters[i];
            String p = "emitters[" + std::to_string(i) + "]";
            if (!GuidTextValid(e._id) || !ids.insert(e._id).second)
                return Error(result, "invalid_emitter_id", p + ".id", "Emitter ID must be valid and unique");
            if (e._backend != EVfxBackend::kCpu)
                return Error(result, "unsupported_backend", p + ".backend", "Only CPU simulation is implemented", "cpu", "gpu");
            if (!e._capacity || e._capacity > kMaxCapacity) return Error(result, "capacity_limit", p + ".capacity", "Capacity must be in [1,65536]");
            total += e._capacity;
            if (total > kMaxEffectCapacity) return Error(result, "effect_capacity_limit", p + ".capacity", "Effect capacity exceeds 262144");
            const f32 nums[] = {e._start_delay,
                                e._duration,
                                e._emission._rate,
                                e._initialize._lifetime._min,
                                e._initialize._lifetime._max,
                                e._initialize._speed._min,
                                e._initialize._speed._max,
                                e._initialize._size_x._min,
                                e._initialize._size_x._max,
                                e._initialize._size_y._min,
                                e._initialize._size_y._max,
                                e._initialize._rotation_degrees._min,
                                e._initialize._rotation_degrees._max,
                                e._update._drag,
                                e._update._angular_velocity_degrees,
                                e._initialize._shape._radius,
                                e._initialize._shape._angle_degrees};
            for (f32 n: nums)
                if (!std::isfinite(n)) return Error(result, "non_finite", p, "Numeric values must be finite");
                else if (std::abs(n) > kMaxScalarMagnitude)
                    return Error(result, "numeric_limit", p, "Numeric magnitude exceeds 1,000,000");
            const f32 vecs[] = {e._initialize._shape._size.x, e._initialize._shape._size.y, e._initialize._shape._size.z, e._initialize._direction.x,
                                e._initialize._direction.y,   e._initialize._direction.z,   e._initialize._color.r,       e._initialize._color.g,
                                e._initialize._color.b,       e._initialize._color.a,       e._update._gravity.x,         e._update._gravity.y,
                                e._update._gravity.z,         e._update._acceleration.x,    e._update._acceleration.y,    e._update._acceleration.z};
            for (f32 n: vecs)
                if (!std::isfinite(n)) return Error(result, "non_finite", p, "Vector/color values must be finite");
                else if (std::abs(n) > kMaxScalarMagnitude)
                    return Error(result, "numeric_limit", p, "Vector/color magnitude exceeds 1,000,000");
            if (e._start_delay < 0 || e._duration <= 0 || e._emission._rate < 0 || e._emission._rate > 1000000.0f || e._update._drag < 0 ||
                e._initialize._lifetime._min <= 0 || e._initialize._lifetime._max < e._initialize._lifetime._min ||
                e._initialize._speed._max < e._initialize._speed._min || e._initialize._size_x._min < 0 ||
                e._initialize._size_x._max < e._initialize._size_x._min || e._initialize._size_y._min < 0 ||
                e._initialize._size_y._max < e._initialize._size_y._min || e._initialize._rotation_degrees._max < e._initialize._rotation_degrees._min ||
                e._initialize._size_x._min < 0 || e._initialize._size_y._min < 0 || e._initialize._speed._min < 0 || e._initialize._shape._radius < 0 ||
                e._initialize._shape._angle_degrees < 0 || e._initialize._shape._angle_degrees > 90 || e._initialize._color.r < 0 ||
                e._initialize._color.g < 0 || e._initialize._color.b < 0 || e._initialize._color.a < 0 || e._initialize._color.a > 1 ||
                e._initialize._shape._size.x < 0 || e._initialize._shape._size.y < 0 || e._initialize._shape._size.z < 0 ||
                e._initialize._lifetime._max < e._initialize._lifetime._min || e._initialize._speed._max < e._initialize._speed._min ||
                e._initialize._size_x._max < e._initialize._size_x._min || e._initialize._size_y._max < e._initialize._size_y._min ||
                e._initialize._rotation_degrees._max < e._initialize._rotation_degrees._min)
                return Error(result, "out_of_range", p, "Emitter value is outside the supported range");
            if (e._emission._bursts.size() > kMaxBursts || e._update._size_over_lifetime._keys.size() > kMaxKeys ||
                e._update._color_over_lifetime._keys.size() > kMaxKeys || e._renderers.size() > 16)
                return Error(result, "list_limit", p, "Burst, curve, gradient, or renderer list exceeds its limit");
            if (e._space != EVfxSimulationSpace::kLocal && e._space != EVfxSimulationSpace::kWorld)
                return Error(result, "invalid_enum", p + ".space", "Unknown simulation space");
            if (e._initialize._shape._type > EVfxShape::kCircle || e._initialize._shape._distribution > EVfxDistribution::kSurface)
                return Error(result, "invalid_enum", p + ".initialize.shape", "Unknown shape or distribution");
            if (!std::isfinite(e._initialize._color.a) || e._initialize._color.a < 0 || e._initialize._color.a > 1)
                return Error(result, "invalid_color", p + ".initialize.color", "Color alpha must be in [0,1]");
            for (const auto &b: e._emission._bursts)
                if (!std::isfinite(b._time) || b._time < 0 || b._time >= e._duration || !b._count || b._count > kMaxEffectCapacity)
                    return Error(result, "invalid_burst", p + ".emission.bursts", "Burst time must be in [0,duration), count in [1,262144]");
            if (e._update._size_over_lifetime._keys.empty() || e._update._color_over_lifetime._keys.empty())
                return Error(result, "invalid_curve", "update", "Curve and gradient require at least one key");
            for (size_t j = 0; j < e._update._size_over_lifetime._keys.size(); ++j)
            {
                const auto &k = e._update._size_over_lifetime._keys[j];
                if (!std::isfinite(k._time) || !std::isfinite(k._value) || k._value < 0 || k._value > kMaxScalarMagnitude || k._time < 0 || k._time > 1 ||
                    (j && k._time <= e._update._size_over_lifetime._keys[j - 1]._time))
                    return Error(result, "invalid_curve", p + ".update.size_over_lifetime", "Curve times must increase in [0,1] and values be finite");
            }
            for (size_t j = 0; j < e._update._color_over_lifetime._keys.size(); ++j)
            {
                const auto &k = e._update._color_over_lifetime._keys[j];
                if (!std::isfinite(k._time) || k._time < 0 || k._time > 1 || (j && k._time <= e._update._color_over_lifetime._keys[j - 1]._time) ||
                    !std::isfinite(k._color.r) || !std::isfinite(k._color.g) || !std::isfinite(k._color.b) || !std::isfinite(k._color.a) || k._color.r < 0 ||
                    k._color.g < 0 || k._color.b < 0 || k._color.r > kMaxScalarMagnitude || k._color.g > kMaxScalarMagnitude ||
                    k._color.b > kMaxScalarMagnitude || k._color.a < 0 || k._color.a > 1)
                    return Error(result, "invalid_gradient", p + ".update.color_over_lifetime", "Gradient times must increase; alpha must be in [0,1]");
            }
            std::set<Guid> renderer_ids;
            for (const auto &r: e._renderers)
            {
                if (!GuidTextValid(r._id) || !renderer_ids.insert(r._id).second)
                    return Error(result, "invalid_renderer_id", p + ".renderers.id", "Renderer IDs must be valid and unique within emitter");
                if (r._type > EVfxRendererType::kTrail || r._blend > EVfxBlendMode::kPremultiplied || r._sort > EVfxSortMode::kFrontToBack)
                    return Error(result, "invalid_enum", p + ".renderers", "Unknown renderer, blend, or sort enum");
                if (r._type == EVfxRendererType::kMesh || r._type == EVfxRendererType::kTrail)
                    return Error(result, "unsupported_renderer", p + ".renderers.type", "Renderer is not implemented");
                if (!r._material_guid.IsEmpty() && !GuidTextValid(r._material_guid))
                    return Error(result, "invalid_guid", p + ".renderers.material_guid", "Invalid material GUID");
                if (!r._texture_guid.IsEmpty() && !GuidTextValid(r._texture_guid))
                    return Error(result, "invalid_guid", p + ".renderers.texture_guid", "Invalid texture GUID");
                if (!r._flipbook_columns || !r._flipbook_rows || r._flipbook_columns > 4096 || r._flipbook_rows > 4096 ||
                    !std::isfinite(r._soft_particle_distance) || r._soft_particle_distance < 0 || r._soft_particle_distance > kMaxScalarMagnitude)
                    return Error(result, "invalid_renderer", p + ".renderers", "Invalid renderer parameters");
            }
        }
        if (result) result->_success = true;
        return true;
    }

    bool DecodeVfxEffect(StringView json, VfxEffectDesc &description, VfxCodecResult *result)
    {
        if (result) *result = {};
        if (json.empty() || json.size() > 4u * 1024u * 1024u) return Error(result, "invalid_document_size", "$", "VFX JSON empty or over 4 MiB");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(json.data(), json.size());
        if (doc.HasParseError()) return Error(result, "invalid_json", "$", "Invalid JSON");
        if (!Object(doc, {"seed", "emitters"}, "$", result)) return false;
        VfxEffectDesc candidate;
        if (const Value *seed = Get(doc, "seed"))
        {
            if (!seed->IsUint64()) return Error(result, "invalid_integer", "$.seed", "Expected u64 seed");
            candidate._seed = seed->GetUint64();
        }
        if (const Value *arr = Get(doc, "emitters"))
        {
            if (!arr->IsArray() || arr->Size() > kMaxEmitters) return Error(result, "emitter_limit", "$.emitters", "Emitter list must have at most 256 items");
            candidate._emitters.clear();
            for (u32 i = 0; i < arr->Size(); ++i)
            {
                VfxEmitterDesc e;
                if (!ParseEmitter((*arr)[i], e, "$.emitters[" + std::to_string(i) + "]", result)) return false;
                candidate._emitters.push_back(std::move(e));
            }
        }
        if (!ValidateVfxEffect(candidate, result)) return false;
        description = std::move(candidate);
        if (result) result->_success = true;
        return true;
    }

    namespace
    {
        void VecOut(Writer &w, const f32 *v, u32 n)
        {
            w.StartArray();
            for (u32 i = 0; i < n; ++i) w.Double(v[i]);
            w.EndArray();
        }
        void IdOut(Writer &w, const char *key, const Guid &id)
        {
            w.Key(key);
            const auto &s = id.ToString();
            w.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
        }
        void ScalarOut(Writer &w, const char *key, const VfxScalar &s)
        {
            w.Key(key);
            if (s._min == s._max) w.Double(s._min);
            else
            {
                w.StartObject();
                w.Key("range");
                w.StartArray();
                w.Double(s._min);
                w.Double(s._max);
                w.EndArray();
                w.EndObject();
            }
        }
        void ScalarValueOut(Writer &w, const VfxScalar &s)
        {
            if (s._min == s._max) w.Double(s._min);
            else
            {
                w.StartObject();
                w.Key("range");
                w.StartArray();
                w.Double(s._min);
                w.Double(s._max);
                w.EndArray();
                w.EndObject();
            }
        }
        const char *ShapeName(EVfxShape x)
        {
            switch (x)
            {
                case EVfxShape::kSphere:
                    return "sphere";
                case EVfxShape::kBox:
                    return "box";
                case EVfxShape::kCone:
                    return "cone";
                case EVfxShape::kCircle:
                    return "circle";
                default:
                    return "point";
            }
        }
        const char *RendererName(EVfxRendererType x)
        {
            switch (x)
            {
                case EVfxRendererType::kStretchedBillboard:
                    return "stretched_billboard";
                case EVfxRendererType::kFlipbook:
                    return "flipbook";
                case EVfxRendererType::kMesh:
                    return "mesh";
                case EVfxRendererType::kTrail:
                    return "trail";
                default:
                    return "billboard";
            }
        }
    }// namespace

    String EncodeVfxEffect(const VfxEffectDesc &d)
    {
        if (!ValidateVfxEffect(d)) return {};
        rapidjson::StringBuffer b;
        Writer w(b);
        w.StartObject();
        w.Key("seed");
        w.Uint64(d._seed);
        w.Key("emitters");
        w.StartArray();
        for (const auto &e: d._emitters)
        {
            w.StartObject();
            IdOut(w, "id", e._id);
            w.Key("name");
            w.String(e._name.data(), static_cast<rapidjson::SizeType>(e._name.size()));
            w.Key("enabled");
            w.Bool(e._enabled);
            w.Key("backend");
            w.String("cpu");
            w.Key("space");
            w.String(e._space == EVfxSimulationSpace::kLocal ? "local" : "world");
            w.Key("capacity");
            w.Uint(e._capacity);
            w.Key("start_delay");
            w.Double(e._start_delay);
            w.Key("duration");
            w.Double(e._duration);
            w.Key("loop");
            w.Bool(e._loop);
            w.Key("emission");
            w.StartObject();
            w.Key("rate");
            w.Double(e._emission._rate);
            w.Key("bursts");
            w.StartArray();
            for (const auto &x: e._emission._bursts)
            {
                w.StartObject();
                w.Key("time");
                w.Double(x._time);
                w.Key("count");
                w.Uint(x._count);
                w.EndObject();
            }
            w.EndArray();
            w.EndObject();
            const auto &i = e._initialize;
            w.Key("initialize");
            w.StartObject();
            w.Key("shape");
            w.StartObject();
            w.Key("type");
            w.String(ShapeName(i._shape._type));
            w.Key("distribution");
            w.String(i._shape._distribution == EVfxDistribution::kVolume ? "volume" : "surface");
            w.Key("size");
            VecOut(w, i._shape._size.Data(), 3);
            w.Key("radius");
            w.Double(i._shape._radius);
            w.Key("angle_degrees");
            w.Double(i._shape._angle_degrees);
            w.EndObject();
            ScalarOut(w, "lifetime", i._lifetime);
            ScalarOut(w, "speed", i._speed);
            w.Key("size");
            w.StartArray();
            ScalarValueOut(w, i._size_x);
            ScalarValueOut(w, i._size_y);
            w.EndArray();
            ScalarOut(w, "rotation", i._rotation_degrees);
            w.Key("color");
            VecOut(w, i._color.Data(), 4);
            w.Key("direction");
            VecOut(w, i._direction.Data(), 3);
            w.EndObject();
            const auto &u = e._update;
            w.Key("update");
            w.StartObject();
            w.Key("gravity");
            VecOut(w, u._gravity.Data(), 3);
            w.Key("acceleration");
            VecOut(w, u._acceleration.Data(), 3);
            w.Key("drag");
            w.Double(u._drag);
            w.Key("angular_velocity_degrees");
            w.Double(u._angular_velocity_degrees);
            w.Key("size_over_lifetime");
            w.StartArray();
            for (const auto &k: u._size_over_lifetime._keys)
            {
                w.StartObject();
                w.Key("t");
                w.Double(k._time);
                w.Key("value");
                w.Double(k._value);
                w.EndObject();
            }
            w.EndArray();
            w.Key("color_over_lifetime");
            w.StartArray();
            for (const auto &k: u._color_over_lifetime._keys)
            {
                w.StartObject();
                w.Key("t");
                w.Double(k._time);
                w.Key("color");
                VecOut(w, k._color.Data(), 4);
                w.EndObject();
            }
            w.EndArray();
            w.EndObject();
            w.Key("renderers");
            w.StartArray();
            for (const auto &r: e._renderers)
            {
                w.StartObject();
                IdOut(w, "id", r._id);
                w.Key("type");
                w.String(RendererName(r._type));
                w.Key("blend");
                w.String(r._blend == EVfxBlendMode::kAdditive ? "additive" : r._blend == EVfxBlendMode::kPremultiplied ? "premultiplied" : "alpha");
                w.Key("sort");
                w.String(r._sort == EVfxSortMode::kNone ? "none" : r._sort == EVfxSortMode::kFrontToBack ? "front_to_back" : "back_to_front");
                IdOut(w, "material_guid", r._material_guid);
                IdOut(w, "texture_guid", r._texture_guid);
                w.Key("flipbook_columns");
                w.Uint(r._flipbook_columns);
                w.Key("flipbook_rows");
                w.Uint(r._flipbook_rows);
                w.Key("soft_particle_distance");
                w.Double(r._soft_particle_distance);
                w.EndObject();
            }
            w.EndArray();
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
        return String(b.GetString(), b.GetSize());
    }

    String DescribeVfxSchema()
    {
        return R"json({
  "schema_version": 1,
  "canonical_type": "VfxEffectDesc",
  "units": {
    "time": "seconds",
    "position": "engine world units",
    "angle": "degrees",
    "emission_rate": "particles/second",
    "curve_time": "normalized [0,1]",
    "color": "linear RGBA, HDR RGB, alpha [0,1]"
  },
  "supported_backends": [
    "cpu"
  ],
  "authorable_renderers": [
    "billboard",
    "stretched_billboard",
    "flipbook"
  ],
  "executable_renderers": [
    "billboard",
    "stretched_billboard",
    "flipbook"
  ],
  "limits": {
    "emitters": 256,
    "capacity_per_emitter": 65536,
    "capacity_per_effect": 262144,
    "bursts_per_emitter": 4096,
    "curve_keys": 256,
    "renderer_count": 16,
    "emission_rate_per_second": 1000000,
    "numeric_magnitude": 1000000,
    "duration_seconds": 1000000,
    "flipbook_axis": 4096
  },
  "reserved_renderers": [
    "mesh",
    "trail"
  ],
  "schema": {
    "type": "object",
    "additionalProperties": false,
    "properties": {
      "seed": {
        "type": "integer",
        "minimum": 0,
        "default": 1,
        "maximum": 18446744073709551615
      },
      "emitters": {
        "type": "array",
        "maxItems": 256,
        "default": "one default emitter",
        "items": {
          "type": "object",
          "additionalProperties": false,
          "properties": {
            "id": {
              "type": "string",
              "format": "uuid",
              "description": "Stable emitter GUID; generated when omitted during creation.",
              "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "name": {
              "type": "string",
              "default": "Emitter"
            },
            "enabled": {
              "type": "boolean",
              "default": true
            },
            "backend": {
              "type": "string",
              "enum": [
                "cpu",
                "gpu"
              ],
              "default": "cpu",
              "description": "gpu is rejected as unsupported_backend."
            },
            "space": {
              "type": "string",
              "enum": [
                "local",
                "world"
              ],
              "default": "local"
            },
            "capacity": {
              "type": "integer",
              "minimum": 1,
              "maximum": 65536,
              "default": 1024
            },
            "start_delay": {
              "type": "number",
              "minimum": 0,
              "unit": "seconds",
              "default": 0,
              "maximum": 1000000
            },
            "duration": {
              "type": "number",
              "exclusiveMinimum": true,
              "unit": "seconds",
              "default": 1,
              "maximum": 1000000,
              "minimum": 0
            },
            "loop": {
              "type": "boolean",
              "default": false
            },
            "emission": {
              "type": "object",
              "additionalProperties": false,
              "properties": {
                "rate": {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1000000,
                  "unit": "particles/second",
                  "default": 0
                },
                "bursts": {
                  "type": "array",
                  "maxItems": 4096,
                  "items": {
                    "type": "object",
                    "additionalProperties": false,
                    "required": [
                      "time",
                      "count"
                    ],
                    "properties": {
                      "time": {
                        "type": "number",
                        "minimum": 0,
                        "description": "strictly less than emitter duration",
                        "unit": "seconds"
                      },
     )json"
               R"json(                 "count": {
                        "type": "integer",
                        "minimum": 1,
                        "maximum": 262144
                      }
                    }
                  },
                  "default": []
                }
              },
              "default": {
                "rate": 0,
                "bursts": []
              }
            },
            "initialize": {
              "type": "object",
              "additionalProperties": false,
              "properties": {
                "shape": {
                  "type": "object",
                  "additionalProperties": false,
                  "properties": {
                    "type": {
                      "type": "string",
                      "enum": [
                        "point",
                        "sphere",
                        "box",
                        "cone",
                        "circle"
                      ],
                      "default": "point"
                    },
                    "distribution": {
                      "type": "string",
                      "enum": [
                        "volume",
                        "surface"
                      ],
                      "default": "volume"
                    },
                    "size": {
                      "type": "array",
                      "items": {
                        "type": "number",
                        "minimum": 0,
                        "maximum": 1000000
                      },
                      "minItems": 3,
                      "maxItems": 3,
                      "default": [
                        0,
                        0,
                        0
                      ]
                    },
                    "radius": {
                      "type": "number",
                      "minimum": 0,
                      "default": 0,
                      "maximum": 1000000
                    },
                    "angle_degrees": {
                      "type": "number",
                      "minimum": 0,
                      "maximum": 90,
                      "default": 25,
                      "description": "Cone half-angle."
                    }
                  },
                  "default": {
                    "type": "point",
                    "distribution": "volume",
                    "size": [
                      0,
                      0,
                      0
                    ],
                    "radius": 0,
                    "angle_degrees": 25
                  }
                },
                "lifetime": {
                  "$ref": "#/definitions/positive_scalar",
                  "unit": "seconds",
                  "default": 1
                },
                "speed": {
                  "$ref": "#/definitions/nonnegative_scalar",
                  "unit": "world units/second",
                  "default": 1
                },
                "size": {
                  "type": "array",
                  "items": {
                    "$ref": "#/definitions/nonnegative_scalar"
                  },
                  "minItems": 2,
                  "maxItems": 2,
                  "default": [
                    1,
                    1
                  ]
                },
                "rotation": {
                  "$ref": "#/definitions/scalar",
                  "unit": "degrees",
                  "default": 0
                },
                "color": {
                  "type": "array",
                  "items": [
                    {
                      "type": "number",
                      "minimum": 0,
                      "maximum": 1000000
                    },
                    {
                      "type": "number",
                      "minimum": 0,
                      "maximum": 1000000
                    },
                    {
                      "type": "number",
 )json"
               R"json(                     "minimum": 0,
                      "maximum": 1000000
                    },
                    {
                      "type": "number",
                      "minimum": 0,
                      "maximum": 1
                    }
                  ],
                  "minItems": 4,
                  "maxItems": 4,
                  "default": [
                    1,
                    1,
                    1,
                    1
                  ],
                  "description": "Linear RGBA; RGB in [0,1000000], alpha in [0,1]",
                  "additionalItems": false
                },
                "direction": {
                  "type": "array",
                  "items": {
                    "type": "number",
                    "minimum": -1000000,
                    "maximum": 1000000
                  },
                  "minItems": 3,
                  "maxItems": 3,
                  "default": [
                    0,
                    1,
                    0
                  ]
                }
              },
              "default": {}
            },
            "update": {
              "type": "object",
              "additionalProperties": false,
              "properties": {
                "gravity": {
                  "type": "array",
                  "items": {
                    "type": "number",
                    "minimum": -1000000,
                    "maximum": 1000000
                  },
                  "minItems": 3,
                  "maxItems": 3,
                  "default": [
                    0,
                    0,
                    0
                  ],
                  "unit": "world units/second^2"
                },
                "acceleration": {
                  "type": "array",
                  "items": {
                    "type": "number",
                    "minimum": -1000000,
                    "maximum": 1000000
                  },
                  "minItems": 3,
                  "maxItems": 3,
                  "default": [
                    0,
                    0,
                    0
                  ],
                  "unit": "world units/second^2"
                },
                "drag": {
                  "type": "number",
                  "minimum": 0,
                  "default": 0,
                  "maximum": 1000000
                },
                "angular_velocity_degrees": {
                  "type": "number",
                  "unit": "degrees/second",
                  "default": 0,
                  "minimum": -1000000,
                  "maximum": 1000000
                },
                "size_over_lifetime": {
                  "$ref": "#/definitions/curve",
                  "description": "Curve values in [0,1000000]; normalized time keys must be strictly increasing."
                },
                "color_over_lifetime": {
                  "$ref": "#/definitions/gradient",
                  "description": "Linear RGBA; RGB in [0,1000000], alpha in [0,1]."
                }
              },
              "default": {}
            },
            "renderers": {
              "type": "array",
              "maxItems": 16,
              "items": {
                "type": "object",
                "additionalProperties": false,
                "properties": {
                  "id": {
                    "type": "string",
                    "format": "uuid",
                    "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                  },
                  "type": {
                    "type": "string",
                    "enum": [
                      "billboard",
                      "stretched_billboard",
                      "flipbook"
                    ],
                    "default": "billboard"
                  },
                  "blend": {
                    "type": "string",
                    "enum": [
)json"
               R"json(                      "alpha",
                      "additive",
                      "premultiplied"
                    ],
                    "default": "alpha"
                  },
                  "sort": {
                    "type": "string",
                    "enum": [
                      "none",
                      "back_to_front",
                      "front_to_back"
                    ],
                    "default": "back_to_front"
                  },
                  "material_guid": {
                    "oneOf": [
                      {
                        "type": "string",
                        "format": "uuid",
                        "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                      },
                      {
                        "enum": [
                          ""
                        ]
                      }
                    ],
                    "default": ""
                  },
                  "texture_guid": {
                    "oneOf": [
                      {
                        "type": "string",
                        "format": "uuid",
                        "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                      },
                      {
                        "enum": [
                          ""
                        ]
                      }
                    ],
                    "default": ""
                  },
                  "flipbook_columns": {
                    "type": "integer",
                    "minimum": 1,
                    "default": 1,
                    "maximum": 4096
                  },
                  "flipbook_rows": {
                    "type": "integer",
                    "minimum": 1,
                    "default": 1,
                    "maximum": 4096
                  },
                  "soft_particle_distance": {
                    "type": "number",
                    "minimum": 0,
                    "unit": "world units",
                    "default": 0,
                    "maximum": 1000000
                  }
                },
                "default": {}
              },
              "default": [
                {
                  "type": "billboard",
                  "blend": "alpha",
                  "sort": "back_to_front"
                }
              ]
            }
          },
          "default": [
            {
              "name": "Emitter",
              "backend": "cpu",
              "space": "local",
              "capacity": 1024
            }
          ]
        }
      }
    },
    "definitions": {
      "scalar": {
        "oneOf": [
          {
            "type": "number",
            "maximum": 1000000,
            "minimum": -1000000
          },
          {
            "type": "object",
            "additionalProperties": false,
            "required": [
              "range"
            ],
            "properties": {
              "range": {
                "type": "array",
                "items": {
                  "type": "number",
                  "minimum": -1000000,
                  "maximum": 1000000
                },
                "minItems": 2,
                "maxItems": 2,
                "description": "finite values; min <= max; field-specific nonnegative/range constraints also apply"
              }
            }
          }
        ]
      },
      "curve": {
        "type": "array",
        "minItems": 1,
        "maxItems": 256,
        "items": {
          "type": "object",
          "additionalProperties": false,
          "required": [
            "t",
            "value"
          ],
          "properties": {
            "t": {
              "type": "number",
              "minimum": 0,
              "maximum": 1
            },
            "value": {
              "type": "number",
              "minimum": 0,
     )json"
               R"json(         "maximum": 1000000
            }
          }
        }
      },
      "gradient": {
        "type": "array",
        "minItems": 1,
        "maxItems": 256,
        "items": {
          "type": "object",
          "additionalProperties": false,
          "required": [
            "t",
            "color"
          ],
          "properties": {
            "t": {
              "type": "number",
              "minimum": 0,
              "maximum": 1
            },
            "color": {
              "type": "array",
              "items": [
                {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1000000
                },
                {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1000000
                },
                {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1000000
                },
                {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1
                }
              ],
              "minItems": 4,
              "maxItems": 4,
              "description": "alpha must be [0,1]; RGB may be HDR",
              "additionalItems": false
            }
          }
        }
      },
      "nonnegative_scalar": {
        "oneOf": [
          {
            "type": "number",
            "minimum": 0,
            "maximum": 1000000
          },
          {
            "type": "object",
            "additionalProperties": false,
            "required": [
              "range"
            ],
            "properties": {
              "range": {
                "type": "array",
                "items": {
                  "type": "number",
                  "minimum": 0,
                  "maximum": 1000000
                },
                "minItems": 2,
                "maxItems": 2,
                "description": "min must be <= max"
              }
            }
          }
        ]
      },
      "positive_scalar": {
        "oneOf": [
          {
            "type": "number",
            "maximum": 1000000,
            "exclusiveMinimum": true,
            "minimum": 0
          },
          {
            "type": "object",
            "additionalProperties": false,
            "required": [
              "range"
            ],
            "properties": {
              "range": {
                "type": "array",
                "items": {
                  "type": "number",
                  "maximum": 1000000,
                  "exclusiveMinimum": true,
                  "minimum": 0
                },
                "minItems": 2,
                "maxItems": 2,
                "description": "min must be <= max and min > 0"
              }
            }
          }
        ]
      }
    },
    "$schema": "http://json-schema.org/draft-04/schema#"
  },
  "unsupported_modules": [
    "update.speed_over_lifetime",
    "update.wind",
    "update.noise",
    "between_curves"
  ],
  "cross_domain_transactions": false,
  "simulation_semantics": {
    "birth_timing": "rate crossing times and exact burst times; remaining birth substep only",
    "force_space": "simulation space",
    "circle_normal": "+Y; XZ disk",
    "cone": "XZ base disk and uniform solid angle around +Y",
    "world_velocity": "linear emitter matrix transforms direction, then normalize to preserve authored speed; nonuniform scale can turn oblique directions",
    "local_size": "world sample x uses max(abs(scale.x),abs(scale.z)); y uses abs(scale.y)",
    "world_size": "birth size remains fixed after spawn"
  },
  "simulation_limits": {
    "fixed_step_seconds": [
      1e-06,
      0.25
    ],
    "max_steps_per_advance": 4096,
    "max_spawn_per_emitter_step": 65536,
    "max_prewarm_steps": 65536,
    "max_transform_component_magnitude": 1000000000000.0,
    "allocated_bytes": "reserved particle payload only; excludes descri)json"
               R"json(ption and emitter bookkeeping",
    "emitter_transform": "finite affine row-vector matrix, final column [0,0,0,1]"
  },
  "rendering": {
    "phase": "pre-TAA transparent pass at order 485; before CopyColor",
    "view_support": "camera purpose: Scene/Game/Preview/Capture; deferred and path-tracing overlay; excludes probe and forward purpose",
    "sorting": "view-depth emitter representative then renderer-local particle depth; stable birth ID ties; no global mesh/emitter transparency guarantee",
    "shader_contract": {
      "passes": [
        "vfx_alpha",
        "vfx_additive",
        "vfx_premultiplied"
      ],
      "instance_buffer": "g_vfx_instances",
      "gpu_instance_stride": 64,
      "texture": "_MainTex",
      "depth_copy": "_VfxSceneDepth",
      "material_constants": [
        "_VfxBaseInstance",
        "_VfxRendererType",
        "_VfxColumns",
        "_VfxRows",
        "_VfxSoftDistance",
        "_VfxBlendMode"
      ]
    },
    "stretch_seconds": 1,
    "max_stretch_extension": 100,
    "flipbook": "normalized age clamped; row-major from top left; half-texel inset",
    "soft_depth_missing": "disable soft fade and report unavailable",
    "taa": "existing pre-TAA policy; no motion vectors or reactive mask"
  }
})json";
    }
}// namespace Ailu
