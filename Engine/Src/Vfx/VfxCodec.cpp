#include "Vfx/VfxCodec.h"

#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/memorystream.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace Ailu
{
    namespace
    {
        using Value = rapidjson::Value;
        using Writer = rapidjson::Writer<rapidjson::StringBuffer>;
        constexpr u32 kMaxEmitters = 256, kMaxCapacity = 65536, kMaxBursts = 4096, kMaxKeys = 256;
        constexpr u64 kMaxEffectCapacity = 262144;
        constexpr u32 kMaxParameters = 64u, kMaxParameterBindings = 256u, kMaxEvents = 64u;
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

        bool ParseTrail(const Value &value, VfxTrailDesc &trail, const String &path, VfxCodecResult *result)
        {
            if (!Object(value, {"mode", "space", "uv_mode", "point_lifetime", "min_distance", "sample_interval", "max_points", "width",
                                "width_over_length", "color_over_age", "uv_distance", "teleport_distance"}, path, result))
                return false;
            String mode = "emitter_trajectory", space = "world", uv_mode = "distance";
            if (!GetString(value, "mode", mode, path, result) || !GetString(value, "space", space, path, result) ||
                !GetString(value, "uv_mode", uv_mode, path, result))
                return false;
            if (mode != "emitter_trajectory")
                return Error(result, "unsupported_trail_mode", path + ".mode", "Only emitter trajectory trails are implemented");
            if (space != "world")
                return Error(result, "unsupported_trail_space", path + ".space", "Emitter trajectory trails use world-space samples");
            if (uv_mode != "distance")
                return Error(result, "unsupported_trail_uv", path + ".uv_mode", "Trail UV uses cumulative world distance");
            if (!GetFloat(value, "point_lifetime", trail._point_lifetime, path, result) ||
                !GetFloat(value, "min_distance", trail._min_distance, path, result) ||
                !GetFloat(value, "sample_interval", trail._sample_interval, path, result) ||
                !GetUInt(value, "max_points", trail._max_points, path, result) || !GetFloat(value, "width", trail._width, path, result) ||
                !GetFloat(value, "uv_distance", trail._uv_distance, path, result) ||
                !GetFloat(value, "teleport_distance", trail._teleport_distance, path, result))
                return false;
            if (const Value *curve = Get(value, "width_over_length"))
            {
                if (!Curve(*curve, trail._width_over_length, path + ".width_over_length", result))
                    return false;
            }
            if (const Value *gradient = Get(value, "color_over_age"))
            {
                if (!Gradient(*gradient, trail._color_over_age, path + ".color_over_age", result))
                    return false;
            }
            return true;
        }

        bool ValidateTrail(const VfxTrailDesc &trail, const String &path, VfxCodecResult *result)
        {
            const f32 numbers[] = {trail._point_lifetime, trail._min_distance, trail._sample_interval, trail._width,
                                   trail._uv_distance, trail._teleport_distance};
            for (const f32 number: numbers)
            {
                if (!std::isfinite(number))
                    return Error(result, "non_finite", path, "Trail numeric values must be finite");
            }
            if (trail._point_lifetime <= 0.0f || trail._point_lifetime > 30.0f || trail._sample_interval < 1.0f / 240.0f ||
                trail._sample_interval > 1.0f || trail._max_points < 2u || trail._max_points > 1024u ||
                trail._min_distance < 0.0f || trail._min_distance > kMaxScalarMagnitude || trail._width < 0.0f ||
                trail._width > kMaxScalarMagnitude || trail._uv_distance <= 0.0f || trail._uv_distance > kMaxScalarMagnitude ||
                trail._teleport_distance <= 0.0f || trail._teleport_distance > kMaxScalarMagnitude)
                return Error(result, "invalid_trail", path, "Trail setting is outside the supported range");
            const auto &curve = trail._width_over_length._keys;
            if (curve.empty() || curve.size() > kMaxKeys)
                return Error(result, "invalid_curve", path + ".width_over_length", "Trail width requires a bounded non-empty curve");
            for (size_t index = 0u; index < curve.size(); ++index)
            {
                const auto &key = curve[index];
                if (!std::isfinite(key._time) || !std::isfinite(key._value) || key._time < 0.0f || key._time > 1.0f ||
                    key._value < 0.0f || key._value > kMaxScalarMagnitude || (index && key._time <= curve[index - 1u]._time))
                    return Error(result, "invalid_curve", path + ".width_over_length", "Trail width times must increase in [0,1]");
            }
            const auto &gradient = trail._color_over_age._keys;
            if (gradient.empty() || gradient.size() > kMaxKeys)
                return Error(result, "invalid_gradient", path + ".color_over_age", "Trail color requires a bounded non-empty gradient");
            for (size_t index = 0u; index < gradient.size(); ++index)
            {
                const auto &key = gradient[index];
                if (!std::isfinite(key._time) || key._time < 0.0f || key._time > 1.0f ||
                    (index && key._time <= gradient[index - 1u]._time))
                    return Error(result, "invalid_gradient", path + ".color_over_age", "Trail color times must increase in [0,1]");
                for (u32 axis = 0u; axis < 4u; ++axis)
                {
                    if (!std::isfinite(key._color[axis]) || key._color[axis] < 0.0f ||
                        key._color[axis] > (axis == 3u ? 1.0f : kMaxScalarMagnitude))
                        return Error(result, "invalid_gradient", path + ".color_over_age", "Trail color is invalid; alpha must be in [0,1]");
                }
            }
            return true;
        }

        bool IsDefaultTrail(const VfxTrailDesc &trail)
        {
            const VfxTrailDesc defaults;
            if (trail._point_lifetime != defaults._point_lifetime || trail._min_distance != defaults._min_distance ||
                trail._sample_interval != defaults._sample_interval || trail._max_points != defaults._max_points || trail._width != defaults._width ||
                trail._uv_distance != defaults._uv_distance || trail._teleport_distance != defaults._teleport_distance ||
                trail._width_over_length._keys.size() != 2u || trail._color_over_age._keys.size() != 2u)
                return false;
            for (size_t index = 0u; index < 2u; ++index)
            {
                const auto &width = trail._width_over_length._keys[index];
                const auto &color = trail._color_over_age._keys[index];
                if (width._time != defaults._width_over_length._keys[index]._time || width._value != 1.0f ||
                    color._time != defaults._color_over_age._keys[index]._time || color._color != Vector4f(1.0f))
                    return false;
            }
            return true;
        }

        const char *ParameterTypeName(EVfxParameterType type)
        {
            switch (type)
            {
                case EVfxParameterType::kFloat: return "float";
                case EVfxParameterType::kVector: return "vector";
                case EVfxParameterType::kColor: return "color";
                case EVfxParameterType::kBool: return "bool";
                default: return nullptr;
            }
        }

        const char *ParameterTargetName(EVfxParameterTarget target)
        {
            switch (target)
            {
                case EVfxParameterTarget::kEmissionRateMultiplier: return "emission_rate_multiplier";
                case EVfxParameterTarget::kSizeMultiplier: return "size_multiplier";
                case EVfxParameterTarget::kColorMultiplier: return "color_multiplier";
                case EVfxParameterTarget::kBirthVelocity: return "birth_velocity";
                case EVfxParameterTarget::kAcceleration: return "acceleration";
                case EVfxParameterTarget::kEmissionEnabled: return "emission_enabled";
                case EVfxParameterTarget::kRendererIntensity: return "renderer_intensity";
                default: return nullptr;
            }
        }

        EVfxParameterType ParameterTargetType(EVfxParameterTarget target)
        {
            if (target == EVfxParameterTarget::kColorMultiplier)
                return EVfxParameterType::kColor;
            if (target == EVfxParameterTarget::kBirthVelocity || target == EVfxParameterTarget::kAcceleration)
                return EVfxParameterType::kVector;
            if (target == EVfxParameterTarget::kEmissionEnabled)
                return EVfxParameterType::kBool;
            return EVfxParameterType::kFloat;
        }

        void ParameterTypeRange(EVfxParameterType type, f64 &minimum, f64 &maximum)
        {
            minimum = type == EVfxParameterType::kVector ? -1000000.0 : 0.0;
            maximum = type == EVfxParameterType::kBool ? 1.0 : type == EVfxParameterType::kFloat ? 64.0 : 1000000.0;
        }

        bool ValidateParameterRange(const VfxParameterDesc &description, const String &path, VfxCodecResult *result)
        {
            if (ParameterTypeName(description._type) == nullptr)
                return Error(result, "invalid_parameter_type", path + ".type", "Unknown parameter type");
            f64 minimum = 0.0, maximum = 0.0;
            ParameterTypeRange(description._type, minimum, maximum);
            if (!std::isfinite(description._minimum) || !std::isfinite(description._maximum) ||
                description._minimum > description._maximum || description._minimum < minimum || description._maximum > maximum ||
                (description._type == EVfxParameterType::kBool && (description._minimum != 0.0f || description._maximum != 1.0f)))
                return Error(result, "invalid_parameter_range", path, "Parameter range is outside the supported type/target range");
            return true;
        }

        bool ValidateParameterValue(const VfxParameterDesc &description, const VfxParameterValue &value, const String &path, VfxCodecResult *result)
        {
            if (!ValidateParameterRange(description, path, result))
                return false;
            if (value._type != description._type)
                return Error(result, "parameter_type_mismatch", path, "Parameter value must have the declared type");
            if (description._type == EVfxParameterType::kBool)
                return true;
            const u32 components = description._type == EVfxParameterType::kFloat ? 1u : description._type == EVfxParameterType::kVector ? 3u : 4u;
            for (u32 axis = 0u; axis < components; ++axis)
            {
                const f32 number = value._value[axis];
                if (!std::isfinite(number))
                    return Error(result, "invalid_parameter_value", path, "Parameter numeric components must be finite");
                if (number < description._minimum || number > description._maximum ||
                    (description._type == EVfxParameterType::kColor && axis == 3u && (number < 0.0f || number > 1.0f)))
                    return Error(result, "parameter_out_of_range", path, "Parameter component is outside the declared range");
            }
            return true;
        }

        bool ParameterNumber(const Value &value, f32 &output, f64 minimum, f64 maximum, const String &path, VfxCodecResult *result)
        {
            if (!value.IsNumber() || !std::isfinite(value.GetDouble()))
                return Error(result, "invalid_parameter_value", path, "Parameter component must be a finite number");
            const f64 number = value.GetDouble();
            if (number < minimum || number > maximum)
                return Error(result, "parameter_out_of_range", path, "Raw parameter number is outside the declared range before f32 conversion");
            output = static_cast<f32>(number);
            return true;
        }

        bool ParseParameterValue(const Value &input, const VfxParameterDesc &description, VfxParameterValue &output,
                                  f64 minimum, f64 maximum, const String &path, VfxCodecResult *result)
        {
            if (!ValidateParameterRange(description, path, result))
                return false;
            VfxParameterValue candidate;
            candidate._type = description._type;
            if (description._type == EVfxParameterType::kBool)
            {
                if (!input.IsBool())
                    return Error(result, "parameter_type_mismatch", path, "Bool parameter requires a JSON boolean");
                candidate._bool_value = input.GetBool();
            }
            else if (description._type == EVfxParameterType::kFloat)
            {
                if (!input.IsNumber())
                    return Error(result, "parameter_type_mismatch", path, "Float parameter requires a JSON number");
                if (!ParameterNumber(input, candidate._value.x, minimum, maximum, path, result))
                    return false;
            }
            else
            {
                const u32 components = description._type == EVfxParameterType::kVector ? 3u : 4u;
                if (!input.IsArray() || input.Size() != components)
                    return Error(result, "parameter_type_mismatch", path, "Vector/color parameter has the wrong JSON array shape");
                for (u32 axis = 0u; axis < components; ++axis)
                {
                    const bool alpha = description._type == EVfxParameterType::kColor && axis == 3u;
                    if (!ParameterNumber(input[axis], candidate._value[axis], alpha ? std::max(minimum, 0.0) : minimum,
                                         alpha ? std::min(maximum, 1.0) : maximum, path + "[" + std::to_string(axis) + "]", result))
                        return false;
                }
            }
            if (!ValidateParameterValue(description, candidate, path, result))
                return false;
            output = candidate;
            return true;
        }

        void ParameterValueOut(Writer &writer, const VfxParameterValue &value)
        {
            if (value._type == EVfxParameterType::kBool)
                writer.Bool(value._bool_value);
            else if (value._type == EVfxParameterType::kFloat)
                writer.Double(value._value.x);
            else
            {
                writer.StartArray();
                const u32 components = value._type == EVfxParameterType::kVector ? 3u : 4u;
                for (u32 axis = 0u; axis < components; ++axis)
                    writer.Double(value._value[axis]);
                writer.EndArray();
            }
        }

        bool ParseParameter(const Value &input, VfxParameterDesc &description, const String &path, VfxCodecResult *result)
        {
            if (!Object(input, {"id", "name", "type", "default", "min", "max", "unit", "tooltip", "bindings"}, path, result))
                return false;
            String type = "float";
            if (!GuidField(input, "id", description._id, path, result) || !GetString(input, "name", description._name, path, result) ||
                !GetString(input, "type", type, path, result) || !GetString(input, "unit", description._unit, path, result) ||
                !GetString(input, "tooltip", description._tooltip, path, result))
                return false;
            bool known_type = false;
            for (u32 index = 0u; index <= static_cast<u32>(EVfxParameterType::kBool); ++index)
            {
                if (type == ParameterTypeName(static_cast<EVfxParameterType>(index)))
                {
                    description._type = static_cast<EVfxParameterType>(index);
                    known_type = true;
                    break;
                }
            }
            if (!known_type)
                return Error(result, "invalid_parameter_type", path + ".type", "Parameter type must be float/vector/color/bool");
            if (description._type == EVfxParameterType::kBool)
                description._maximum = 1.0f;
            f64 type_minimum = 0.0, type_maximum = 0.0;
            ParameterTypeRange(description._type, type_minimum, type_maximum);
            const Value *minimum = Get(input, "min"), *maximum = Get(input, "max");
            if (minimum && !ParameterNumber(*minimum, description._minimum, type_minimum, type_maximum, path + ".min", result))
                return false;
            if (maximum && !ParameterNumber(*maximum, description._maximum, type_minimum, type_maximum, path + ".max", result))
                return false;
            const f64 raw_minimum = minimum ? minimum->GetDouble() : description._minimum;
            const f64 raw_maximum = maximum ? maximum->GetDouble() : description._maximum;
            if (raw_minimum > raw_maximum)
                return Error(result, "invalid_parameter_range", path, "Raw parameter minimum exceeds maximum before f32 conversion");
            if (!ValidateParameterRange(description, path, result))
                return false;
            description._default_value._type = description._type;
            if (const Value *value = Get(input, "default"))
            {
                if (!ParseParameterValue(*value, description, description._default_value, raw_minimum, raw_maximum, path + ".default", result))
                    return false;
            }
            const Value *bindings = Get(input, "bindings");
            if (bindings)
            {
                if (!bindings->IsArray() || bindings->Size() > 256u)
                    return Error(result, "parameter_binding_limit", path + ".bindings", "Parameter bindings must be an array of at most 256 items");
                for (u32 index = 0u; index < bindings->Size(); ++index)
                {
                    const auto &binding_value = (*bindings)[index];
                    const String binding_path = path + ".bindings[" + std::to_string(index) + "]";
                    if (!Object(binding_value, {"emitter_id", "target"}, binding_path, result))
                        return false;
                    if (!Get(binding_value, "emitter_id") || !Get(binding_value, "target"))
                        return Error(result, "missing_field", binding_path, "Binding requires emitter_id and target");
                    VfxParameterBinding binding;
                    String target;
                    if (!GuidField(binding_value, "emitter_id", binding._emitter_id, binding_path, result) ||
                        !GetString(binding_value, "target", target, binding_path, result))
                        return false;
                    bool known_target = false;
                    for (u32 target_index = 0u; target_index <= static_cast<u32>(EVfxParameterTarget::kRendererIntensity); ++target_index)
                    {
                        if (target == ParameterTargetName(static_cast<EVfxParameterTarget>(target_index)))
                        {
                            binding._target = static_cast<EVfxParameterTarget>(target_index);
                            known_target = true;
                            break;
                        }
                    }
                    if (!known_target)
                        return Error(result, "invalid_parameter_target", binding_path + ".target", "Unknown typed parameter target");
                    description._bindings.push_back(std::move(binding));
                }
            }
            return true;
        }

        bool ValidUtf8Text(const String &text)
        {
            rapidjson::MemoryStream stream(text.data(), text.size());
            while (stream.Peek())
            {
                unsigned codepoint = 0u;
                if (!rapidjson::UTF8<>::Decode(stream, &codepoint))
                    return false;
            }
            return true;
        }

        const char *EventTriggerName(EVfxEventTrigger trigger)
        {
            switch (trigger)
            {
                case EVfxEventTrigger::kParticleBirth: return "particle_birth";
                case EVfxEventTrigger::kParticleDeath: return "particle_death";
                case EVfxEventTrigger::kEmitterComplete: return "emitter_complete";
                case EVfxEventTrigger::kEffectComplete: return "effect_complete";
                case EVfxEventTrigger::kGameplay: return "gameplay";
                default: return nullptr;
            }
        }

        bool ParseEvent(const Value &input, VfxEventDesc &event, const String &path, VfxCodecResult *result)
        {
            if (!Object(input, {"id", "name", "trigger", "source_emitter_id", "child_asset_guid"}, path, result))
                return false;
            if (!GuidField(input, "id", event._id, path, result) || !GetString(input, "name", event._name, path, result) ||
                !GuidField(input, "source_emitter_id", event._source_emitter_id, path, result) ||
                !GuidField(input, "child_asset_guid", event._child_asset_guid, path, result))
                return false;
            String trigger = "particle_birth";
            if (!GetString(input, "trigger", trigger, path, result))
                return false;
            for (u32 index = 0u; index <= static_cast<u32>(EVfxEventTrigger::kGameplay); ++index)
            {
                if (trigger == EventTriggerName(static_cast<EVfxEventTrigger>(index)))
                {
                    event._trigger = static_cast<EVfxEventTrigger>(index);
                    return true;
                }
            }
            return Error(result, "invalid_event_trigger", path + ".trigger", "Unknown child event trigger");
        }
        bool ParseEmitter(const Value &v, VfxEmitterDesc &e, const String &p, VfxCodecResult *r)
        {
            if (!Object(v,
                        {"id", "name", "enabled", "backend", "space", "capacity", "start_delay", "duration", "loop", "bounds", "emission", "initialize", "update",
                         "renderers"},
                        p, r))
                return false;
            if (!GuidField(v, "id", e._id, p, r) || !GetString(v, "name", e._name, p, r) || !GetBool(v, "enabled", e._enabled, p, r) ||
                !GetUInt(v, "capacity", e._capacity, p, r) || !GetFloat(v, "start_delay", e._start_delay, p, r) ||
                !GetFloat(v, "duration", e._duration, p, r) || !GetBool(v, "loop", e._loop, p, r))
                return false;
            String backend = "cpu", space = "local";
            if (!GetString(v, "backend", backend, p, r) || !GetString(v, "space", space, p, r)) return false;
            if (backend == "gpu")
                e._backend = EVfxBackend::kGpu;
            else if (backend == "cpu")
                e._backend = EVfxBackend::kCpu;
            else
                return Error(r, "invalid_enum", p + ".backend", "Unknown backend", "cpu/gpu", backend);
            if (space == "local") e._space = EVfxSimulationSpace::kLocal;
            else if (space == "world")
                e._space = EVfxSimulationSpace::kWorld;
            else
                return Error(r, "invalid_enum", p + ".space", "Unknown space", "local/world", space);
            if (const Value *bounds = Get(v, "bounds"))
            {
                const String path = p + ".bounds";
                if (!Object(*bounds, {"bounds_min", "bounds_max"}, path, r))
                    return false;
                const auto *minimum = Get(*bounds, "bounds_min"), *maximum = Get(*bounds, "bounds_max");
                if (!minimum || !maximum)
                    return Error(r, "missing_field", path, "Bounds require both bounds_min and bounds_max");
                f32 lo[3]{}, hi[3]{};
                if (!Vec(*minimum, lo, path + ".bounds_min", r) || !Vec(*maximum, hi, path + ".bounds_max", r))
                    return false;
                e._bounds = VfxEmitterBounds{{lo[0], lo[1], lo[2]}, {hi[0], hi[1], hi[2]}};
            }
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
                if (!Object(*u, {"gravity", "acceleration", "drag", "angular_velocity_degrees", "size_over_lifetime", "color_over_lifetime",
                                  "wind_strength", "collision_plane"}, p + ".update", r) ||
                    !GetFloat(*u, "drag", e._update._drag, p + ".update", r) ||
                    !GetFloat(*u, "angular_velocity_degrees", e._update._angular_velocity_degrees, p + ".update", r) ||
                    !GetFloat(*u, "wind_strength", e._update._wind_strength, p + ".update", r))
                    return false;
                if (const Value *plane = Get(*u, "collision_plane"))
                {
                    const String path = p + ".update.collision_plane";
                    VfxPlaneCollisionDesc collision;
                    if (!Object(*plane, {"height", "restitution"}, path, r) ||
                        !GetFloat(*plane, "height", collision._height, path, r) ||
                        !GetFloat(*plane, "restitution", collision._restitution, path, r))
                        return false;
                    e._update._collision_plane = collision;
                }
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
                                {"id", "type", "blend", "sort", "material_guid", "texture_guid", "mesh_guid", "mesh_submesh",
                                 "mesh_scale", "mesh_rotation_degrees", "mesh_alignment",
                                 "flipbook_columns", "flipbook_rows", "soft_particle_distance", "medium_fog", "trail"},
                                q, r))
                        return false;
                    VfxRendererDesc d;
                    String t = "billboard", b = "alpha", s = "back_to_front";
                    if (!GuidField(x, "id", d._id, q, r) || !GetString(x, "type", t, q, r) || !GetString(x, "blend", b, q, r) ||
                        !GetString(x, "sort", s, q, r) || !GuidField(x, "material_guid", d._material_guid, q, r) ||
                        !GuidField(x, "mesh_guid", d._mesh_guid, q, r) || !GetUInt(x, "mesh_submesh", d._mesh_submesh, q, r) ||
                        !GuidField(x, "texture_guid", d._texture_guid, q, r) || !GetUInt(x, "flipbook_columns", d._flipbook_columns, q, r) ||
                        !GetUInt(x, "flipbook_rows", d._flipbook_rows, q, r) || !GetFloat(x, "soft_particle_distance", d._soft_particle_distance, q, r) ||
                        !GetBool(x, "medium_fog", d._apply_medium_fog, q, r))
                        return false;
                    if (const Value *trail = Get(x, "trail"))
                    {
                        if (!ParseTrail(*trail, d._trail, q + ".trail", r))
                            return false;
                    }
                    f32 mesh_scale[3] = {1.0f, 1.0f, 1.0f}, mesh_rotation[3] = {};
                    if (const Value *scale = Get(x, "mesh_scale"))
                    {
                        if (!Vec(*scale, mesh_scale, q + ".mesh_scale", r))
                            return false;
                    }
                    if (const Value *rotation = Get(x, "mesh_rotation_degrees"))
                    {
                        if (!Vec(*rotation, mesh_rotation, q + ".mesh_rotation_degrees", r))
                            return false;
                    }
                    d._mesh_scale = Vector3f(mesh_scale[0], mesh_scale[1], mesh_scale[2]);
                    d._mesh_rotation_degrees = Vector3f(mesh_rotation[0], mesh_rotation[1], mesh_rotation[2]);
                    String alignment = "world";
                    if (!GetString(x, "mesh_alignment", alignment, q, r))
                        return false;
                    if (alignment == "world")
                        d._mesh_alignment = EVfxMeshAlignment::kWorld;
                    else if (alignment == "velocity")
                        d._mesh_alignment = EVfxMeshAlignment::kVelocity;
                    else
                        return Error(r, "invalid_enum", q + ".mesh_alignment", "Unknown mesh alignment");
                    if (t == "billboard") d._type = EVfxRendererType::kBillboard;
                    else if (t == "stretched_billboard")
                        d._type = EVfxRendererType::kStretchedBillboard;
                    else if (t == "flipbook")
                        d._type = EVfxRendererType::kFlipbook;
                    else if (t == "mesh")
                        d._type = EVfxRendererType::kMesh;
                    else if (t == "trail")
                        d._type = EVfxRendererType::kTrail;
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
        const bool gpu_effect = std::any_of(desc._emitters.begin(), desc._emitters.end(), [](const VfxEmitterDesc &e) { return e._backend == EVfxBackend::kGpu; });
        if (gpu_effect && !desc._events.empty())
            return Error(result, "unsupported_backend", "events", "GPU M3 does not support events");
        u64 total = 0u, total_trail_points = 0u;
        std::set<Guid> ids;
        for (size_t i = 0; i < desc._emitters.size(); ++i)
        {
            const auto &e = desc._emitters[i];
            String p = "emitters[" + std::to_string(i) + "]";
            if (!GuidTextValid(e._id) || !ids.insert(e._id).second)
                return Error(result, "invalid_emitter_id", p + ".id", "Emitter ID must be valid and unique");
            if (e._backend != EVfxBackend::kCpu && e._backend != EVfxBackend::kGpu)
                return Error(result, "invalid_enum", p + ".backend", "Unknown simulation backend");
            if (gpu_effect && e._backend != EVfxBackend::kGpu)
                return Error(result, "unsupported_backend", p + ".backend", "GPU M3 does not support mixed CPU/GPU effects");
            if (gpu_effect && !e._bounds)
                return Error(result, "unsupported_backend", p + ".bounds", "GPU M3 requires explicit conservative bounds");
            if (!e._capacity || e._capacity > kMaxCapacity) return Error(result, "capacity_limit", p + ".capacity", "Capacity must be in [1,65536]");
            if (!std::isfinite(e._update._wind_strength) || e._update._wind_strength < 0.0f || e._update._wind_strength > kMaxScalarMagnitude)
                return Error(result, "invalid_wind", p + ".update.wind_strength", "Wind response must be finite and nonnegative");
            if (const auto &plane = e._update._collision_plane; plane &&
                (!std::isfinite(plane->_height) || std::abs(plane->_height) > kMaxScalarMagnitude ||
                 !std::isfinite(plane->_restitution) || plane->_restitution < 0.0f || plane->_restitution > 1.0f))
                return Error(result, "invalid_collision", p + ".update.collision_plane", "Plane height must be finite and restitution in [0,1]");
            if ((e._update._wind_strength > 0.0f || e._update._collision_plane) && e._space != EVfxSimulationSpace::kWorld)
                return Error(result, "unsupported_world_module", p + ".update", "Wind response and collision plane require world simulation space");
            if (e._bounds)
            {
                for (u32 axis = 0; axis != 3; ++axis)
                {
                    const f32 lo = e._bounds->_bounds_min[axis], hi = e._bounds->_bounds_max[axis];
                    if (!std::isfinite(lo) || !std::isfinite(hi) || lo > hi)
                        return Error(result, "invalid_bounds", p + ".bounds", "Bounds must have finite ordered corners");
                }
            }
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
                if (gpu_effect)
                {
                    if (r._type != EVfxRendererType::kBillboard && r._type != EVfxRendererType::kStretchedBillboard &&
                        r._type != EVfxRendererType::kFlipbook && r._type != EVfxRendererType::kMesh)
                        return Error(result, "unsupported_backend", p + ".renderers.type", "GPU M3 supports billboard, stretch, flipbook and mesh outputs");
                    if (r._sort != EVfxSortMode::kNone && r._sort != EVfxSortMode::kBackToFront)
                        return Error(result, "unsupported_backend", p + ".renderers.sort", "GPU M3 supports none and back-to-front sorting");
                    if (r._type != EVfxRendererType::kFlipbook && (r._flipbook_columns != 1u || r._flipbook_rows != 1u))
                        return Error(result, "unsupported_backend", p + ".renderers", "GPU flipbook fields require a flipbook output");
                }
                if (r._apply_medium_fog && (!gpu_effect || r._blend != EVfxBlendMode::kPremultiplied ||
                    (r._type != EVfxRendererType::kBillboard && r._type != EVfxRendererType::kStretchedBillboard && r._type != EVfxRendererType::kFlipbook)))
                    return Error(result, "unsupported_medium_fog", p + ".renderers.medium_fog", "Medium fog is available only for GPU premultiplied billboard family");
                if (!ValidateTrail(r._trail, p + ".renderers.trail", result))
                    return false;
                if (r._type != EVfxRendererType::kTrail && !IsDefaultTrail(r._trail))
                    return Error(result, "invalid_trail", p + ".renderers.trail", "Trail fields require a trail output");
                if (e._enabled && r._type == EVfxRendererType::kTrail)
                {
                    total_trail_points += r._trail._max_points;
                    if (total_trail_points > 65536u)
                        return Error(result, "trail_capacity_limit", p + ".renderers.trail.max_points", "Effect trail capacity exceeds 65536 points");
                }
                if (r._mesh_alignment > EVfxMeshAlignment::kVelocity || r._mesh_submesh > 65535u)
                    return Error(result, "invalid_mesh", p + ".renderers", "Invalid mesh alignment or submesh index");
                for (u32 axis = 0u; axis < 3u; ++axis)
                {
                    if (!std::isfinite(r._mesh_scale[axis]) || r._mesh_scale[axis] < 0.0f || r._mesh_scale[axis] > kMaxScalarMagnitude ||
                        !std::isfinite(r._mesh_rotation_degrees[axis]) || std::abs(r._mesh_rotation_degrees[axis]) > kMaxScalarMagnitude)
                        return Error(result, "invalid_mesh", p + ".renderers", "Invalid mesh scale or rotation");
                }
                if (r._type == EVfxRendererType::kMesh && (r._mesh_guid.IsEmpty() || !GuidTextValid(r._mesh_guid)))
                    return Error(result, "invalid_guid", p + ".renderers.mesh_guid", "Mesh output requires a valid mesh GUID");
                if (r._type != EVfxRendererType::kMesh && (!r._mesh_guid.IsEmpty() || r._mesh_submesh != 0u ||
                    r._mesh_scale != Vector3f(1.0f) || r._mesh_rotation_degrees != Vector3f(0.0f) || r._mesh_alignment != EVfxMeshAlignment::kWorld))
                    return Error(result, "invalid_mesh", p + ".renderers", "Mesh fields require a mesh output");
                if (!r._material_guid.IsEmpty() && !GuidTextValid(r._material_guid))
                    return Error(result, "invalid_guid", p + ".renderers.material_guid", "Invalid material GUID");
                if (!r._texture_guid.IsEmpty() && !GuidTextValid(r._texture_guid))
                    return Error(result, "invalid_guid", p + ".renderers.texture_guid", "Invalid texture GUID");
                if (!r._flipbook_columns || !r._flipbook_rows || r._flipbook_columns > 4096 || r._flipbook_rows > 4096 ||
                    !std::isfinite(r._soft_particle_distance) || r._soft_particle_distance < 0 || r._soft_particle_distance > kMaxScalarMagnitude)
                    return Error(result, "invalid_renderer", p + ".renderers", "Invalid renderer parameters");
            }
        }
        if (desc._parameters.size() > kMaxParameters)
            return Error(result, "parameter_limit", "parameters", "Effect parameter count exceeds 64");
        std::set<Guid> parameter_ids;
        std::set<String> parameter_names;
        std::set<std::pair<Guid, u32>> bound_targets;
        u32 total_bindings = 0u;
        for (size_t parameter_index = 0u; parameter_index < desc._parameters.size(); ++parameter_index)
        {
            const auto &parameter = desc._parameters[parameter_index];
            const String path = "parameters[" + std::to_string(parameter_index) + "]";
            if (!GuidTextValid(parameter._id) || !parameter_ids.insert(parameter._id).second)
                return Error(result, "duplicate_parameter_id", path + ".id", "Parameter IDs must be valid and unique");
            if (parameter._name.empty() || parameter._name.size() > 128u || parameter._name.find_first_not_of(" \t\r\n") == String::npos ||
                std::any_of(parameter._name.begin(), parameter._name.end(), [](unsigned char character) { return character < 32u; }))
                return Error(result, "invalid_parameter_name", path + ".name", "Parameter name must be nonempty text of at most 128 bytes");
            if (!parameter_names.insert(parameter._name).second)
                return Error(result, "duplicate_parameter_name", path + ".name", "Parameter names must be unique");
            if (parameter._unit.size() > 64u || parameter._tooltip.size() > 1024u)
                return Error(result, "parameter_text_limit", path, "Parameter unit/tooltip exceeds the supported text limit");
            if (!ValidateParameterValue(parameter, parameter._default_value, path + ".default", result))
                return false;
            if (parameter._bindings.empty())
                return Error(result, "invalid_parameter_binding", path + ".bindings", "Parameter requires at least one binding");
            if (parameter._bindings.size() > kMaxParameterBindings - total_bindings)
                return Error(result, "parameter_binding_limit", path + ".bindings", "Effect parameter bindings exceed 256");
            total_bindings += static_cast<u32>(parameter._bindings.size());
            for (size_t binding_index = 0u; binding_index < parameter._bindings.size(); ++binding_index)
            {
                const auto &binding = parameter._bindings[binding_index];
                const String binding_path = path + ".bindings[" + std::to_string(binding_index) + "]";
                if (!GuidTextValid(binding._emitter_id) || !ids.contains(binding._emitter_id))
                    return Error(result, "parameter_emitter_not_found", binding_path + ".emitter_id", "Binding emitter must exist in the effect");
                if (ParameterTargetName(binding._target) == nullptr)
                    return Error(result, "invalid_parameter_target", binding_path + ".target", "Unknown parameter target");
                if (ParameterTargetType(binding._target) != parameter._type)
                    return Error(result, "parameter_binding_type_mismatch", binding_path + ".target", "Target requires a different parameter type");
                if (!bound_targets.emplace(binding._emitter_id, static_cast<u32>(binding._target)).second)
                    return Error(result, "duplicate_parameter_binding", binding_path, "Emitter/target may be bound only once across all parameters");
            }
        }
        if (desc._events.size() > kMaxEvents)
            return Error(result, "event_limit", "events", "Effect child event count exceeds 64");
        std::set<Guid> event_ids;
        for (size_t index = 0u; index < desc._events.size(); ++index)
        {
            const auto &event = desc._events[index];
            const String path = "events[" + std::to_string(index) + "]";
            if (!GuidTextValid(event._id) || !event_ids.insert(event._id).second)
                return Error(result, "invalid_event_id", path + ".id", "Child event IDs must be valid and unique");
            if (event._name.empty() || event._name.size() > 128u || !ValidUtf8Text(event._name) ||
                event._name.find_first_not_of(" \t\r\n") == String::npos ||
                std::any_of(event._name.begin(), event._name.end(), [](unsigned char character) { return character < 32u; }))
                return Error(result, "invalid_event_name", path + ".name", "Child event name must be nonempty text of at most 128 UTF-8 bytes");
            if (EventTriggerName(event._trigger) == nullptr)
                return Error(result, "invalid_event_trigger", path + ".trigger", "Unknown child event trigger");
            const bool emitter_source = event._trigger == EVfxEventTrigger::kParticleBirth || event._trigger == EVfxEventTrigger::kParticleDeath ||
                                        event._trigger == EVfxEventTrigger::kEmitterComplete;
            if (emitter_source && (!GuidTextValid(event._source_emitter_id) || !ids.contains(event._source_emitter_id)))
                return Error(result, "event_emitter_not_found", path + ".source_emitter_id", "Child event source emitter must exist in the effect");
            if (!emitter_source && !event._source_emitter_id.IsEmpty())
                return Error(result, "invalid_event_source", path + ".source_emitter_id", "Effect/gameplay events require an empty source emitter");
            if (!GuidTextValid(event._child_asset_guid))
                return Error(result, "invalid_child_asset", path + ".child_asset_guid", "Child event requires a valid nonempty VfxAsset GUID");
        }
        if (result) result->_success = true;
        return true;
    }

    bool DecodeVfxEffect(StringView json, VfxEffectDesc &description, VfxCodecResult *result)
    {
        if (result) *result = {};
        if (json.empty() || json.size() > 4u * 1024u * 1024u) return Error(result, "invalid_document_size", "$", "VFX JSON empty or over 4 MiB");
        if (json.find('\0') != StringView::npos)
            return Error(result, "invalid_json", "$", "VFX JSON cannot contain embedded NUL");
        rapidjson::Document doc;
        doc.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag | rapidjson::kParseFullPrecisionFlag>(json.data(), json.size());
        if (doc.HasParseError()) return Error(result, "invalid_json", "$", "Invalid JSON");
        if (!Object(doc, {"seed", "emitters", "parameters", "events"}, "$", result)) return false;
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
        if (const Value *parameters = Get(doc, "parameters"))
        {
            if (!parameters->IsArray() || parameters->Size() > kMaxParameters)
                return Error(result, "parameter_limit", "$.parameters", "Parameters must be an array of at most 64 items");
            for (u32 index = 0u; index < parameters->Size(); ++index)
            {
                VfxParameterDesc parameter;
                if (!ParseParameter((*parameters)[index], parameter, "$.parameters[" + std::to_string(index) + "]", result))
                    return false;
                candidate._parameters.push_back(std::move(parameter));
            }
        }
        if (const Value *events = Get(doc, "events"))
        {
            if (!events->IsArray() || events->Size() > kMaxEvents)
                return Error(result, "event_limit", "$.events", "Child events must be an array of at most 64 items");
            for (u32 index = 0u; index < events->Size(); ++index)
            {
                VfxEventDesc event;
                if (!ParseEvent((*events)[index], event, "$.events[" + std::to_string(index) + "]", result))
                    return false;
                candidate._events.push_back(std::move(event));
            }
        }
        if (!ValidateVfxEffect(candidate, result)) return false;
        description = std::move(candidate);
        if (result) result->_success = true;
        return true;
    }

    bool ValidateVfxParameterValue(const VfxParameterDesc &description, const VfxParameterValue &value, VfxCodecResult *result)
    {
        if (result)
            *result = {};
        if (!ValidateParameterValue(description, value, "parameter_value", result))
            return false;
        if (result)
            result->_success = true;
        return true;
    }

    bool DecodeVfxParameterValue(StringView json, const VfxParameterDesc &description, VfxParameterValue &value, VfxCodecResult *result)
    {
        if (result)
            *result = {};
        if (json.empty() || json.size() > 4096u)
            return Error(result, "invalid_parameter_value", "parameter_value", "Parameter value JSON is empty or exceeds 4096 bytes");
        rapidjson::Document document;
        document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag | rapidjson::kParseFullPrecisionFlag>(json.data(), json.size());
        if (document.HasParseError())
            return Error(result, "invalid_json", "parameter_value", "Invalid parameter value JSON");
        VfxParameterValue candidate;
        if (!ParseParameterValue(document, description, candidate, description._minimum, description._maximum, "parameter_value", result))
            return false;
        value = candidate;
        if (result)
            result->_success = true;
        return true;
    }

    String EncodeVfxParameterValue(const VfxParameterValue &value)
    {
        VfxParameterDesc description;
        description._type = value._type;
        f64 minimum = 0.0, maximum = 0.0;
        ParameterTypeRange(value._type, minimum, maximum);
        description._minimum = static_cast<f32>(minimum);
        description._maximum = static_cast<f32>(maximum);
        if (!ValidateParameterValue(description, value, "parameter_value", nullptr))
            return {};
        rapidjson::StringBuffer buffer;
        Writer writer(buffer);
        ParameterValueOut(writer, value);
        return String(buffer.GetString(), buffer.GetSize());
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
        w.Key("events");
        w.StartArray();
        for (const auto &event: d._events)
        {
            w.StartObject();
            IdOut(w, "id", event._id);
            w.Key("name");
            w.String(event._name.data(), static_cast<rapidjson::SizeType>(event._name.size()));
            w.Key("trigger");
            w.String(EventTriggerName(event._trigger));
            IdOut(w, "source_emitter_id", event._source_emitter_id);
            IdOut(w, "child_asset_guid", event._child_asset_guid);
            w.EndObject();
        }
        w.EndArray();
        w.Key("parameters");
        w.StartArray();
        for (const auto &parameter: d._parameters)
        {
            w.StartObject();
            IdOut(w, "id", parameter._id);
            w.Key("name");
            w.String(parameter._name.data(), static_cast<rapidjson::SizeType>(parameter._name.size()));
            w.Key("type");
            w.String(ParameterTypeName(parameter._type));
            w.Key("default");
            ParameterValueOut(w, parameter._default_value);
            w.Key("min");
            w.Double(parameter._minimum);
            w.Key("max");
            w.Double(parameter._maximum);
            w.Key("unit");
            w.String(parameter._unit.data(), static_cast<rapidjson::SizeType>(parameter._unit.size()));
            w.Key("tooltip");
            w.String(parameter._tooltip.data(), static_cast<rapidjson::SizeType>(parameter._tooltip.size()));
            w.Key("bindings");
            w.StartArray();
            for (const auto &binding: parameter._bindings)
            {
                w.StartObject();
                IdOut(w, "emitter_id", binding._emitter_id);
                w.Key("target");
                w.String(ParameterTargetName(binding._target));
                w.EndObject();
            }
            w.EndArray();
            w.EndObject();
        }
        w.EndArray();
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
            w.String(e._backend == EVfxBackend::kGpu ? "gpu" : "cpu");
            w.Key("space");
            w.String(e._space == EVfxSimulationSpace::kLocal ? "local" : "world");
            if (e._bounds)
            {
                w.Key("bounds");
                w.StartObject();
                w.Key("bounds_min");
                VecOut(w, e._bounds->_bounds_min.Data(), 3);
                w.Key("bounds_max");
                VecOut(w, e._bounds->_bounds_max.Data(), 3);
                w.EndObject();
            }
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
            if (u._wind_strength != 0.0f)
            {
                w.Key("wind_strength");
                w.Double(u._wind_strength);
            }
            if (u._collision_plane)
            {
                w.Key("collision_plane");
                w.StartObject();
                w.Key("height");
                w.Double(u._collision_plane->_height);
                w.Key("restitution");
                w.Double(u._collision_plane->_restitution);
                w.EndObject();
            }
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
                IdOut(w, "mesh_guid", r._mesh_guid);
                w.Key("mesh_submesh");
                w.Uint(r._mesh_submesh);
                w.Key("mesh_scale");
                VecOut(w, r._mesh_scale.Data(), 3u);
                w.Key("mesh_rotation_degrees");
                VecOut(w, r._mesh_rotation_degrees.Data(), 3u);
                w.Key("mesh_alignment");
                w.String(r._mesh_alignment == EVfxMeshAlignment::kVelocity ? "velocity" : "world");
                w.Key("flipbook_columns");
                w.Uint(r._flipbook_columns);
                w.Key("flipbook_rows");
                w.Uint(r._flipbook_rows);
                w.Key("soft_particle_distance");
                w.Double(r._soft_particle_distance);
                if (r._apply_medium_fog)
                {
                    w.Key("medium_fog");
                    w.Bool(true);
                }
                w.Key("trail");
                w.StartObject();
                w.Key("mode");
                w.String("emitter_trajectory");
                w.Key("space");
                w.String("world");
                w.Key("uv_mode");
                w.String("distance");
                w.Key("point_lifetime");
                w.Double(r._trail._point_lifetime);
                w.Key("min_distance");
                w.Double(r._trail._min_distance);
                w.Key("sample_interval");
                w.Double(r._trail._sample_interval);
                w.Key("max_points");
                w.Uint(r._trail._max_points);
                w.Key("width");
                w.Double(r._trail._width);
                w.Key("uv_distance");
                w.Double(r._trail._uv_distance);
                w.Key("teleport_distance");
                w.Double(r._trail._teleport_distance);
                w.Key("width_over_length");
                w.StartArray();
                for (const auto &key: r._trail._width_over_length._keys)
                {
                    w.StartObject();
                    w.Key("t");
                    w.Double(key._time);
                    w.Key("value");
                    w.Double(key._value);
                    w.EndObject();
                }
                w.EndArray();
                w.Key("color_over_age");
                w.StartArray();
                for (const auto &key: r._trail._color_over_age._keys)
                {
                    w.StartObject();
                    w.Key("t");
                    w.Double(key._time);
                    w.Key("color");
                    VecOut(w, key._color.Data(), 4u);
                    w.EndObject();
                }
                w.EndArray();
                w.EndObject();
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
    "cpu",
    "gpu"
  ],
  "gpu_m3": {
    "space": ["local", "world"],
    "shape": ["point", "sphere", "box", "cone", "circle"],
    "distribution": ["volume", "surface"],
    "renderer": ["billboard", "stretched_billboard", "flipbook", "mesh"],
    "blend": ["alpha", "additive", "premultiplied"],
    "sort": ["none", "back_to_front"],
    "world_modules": ["wind_strength", "collision_plane"],
    "medium_fog": "GPU premultiplied billboard/stretch/flipbook only; opt-in, requires valid shared medium resources",
    "wind_response": "world only, exponential velocity response to scene wind, default disabled",
    "collision": "world only, optional horizontal Y plane with restitution [0,1]",
    "sorting_scope": "per-view per-emitter, stable serial ties; not globally sorted across emitters or transparent mesh triangles",
    "bounds_required": true,
    "lifetime_curves": "linear curve and gradient with constant endpoints",
    "mixed_backends": false,
    "parameter_bindings": true,
    "parameter_targets": ["emission_rate_multiplier", "size_multiplier", "color_multiplier", "birth_velocity", "acceleration", "emission_enabled", "renderer_intensity"],
    "seed_override": true,
    "events": false,
    "prewarm": false,
    "preview_seek": false,
    "runtime_capability_check_required": true
  },
  "authorable_renderers": [
    "billboard",
    "stretched_billboard",
    "flipbook",
    "mesh",
    "trail"
  ],
  "executable_renderers": [
    "billboard",
    "stretched_billboard",
    "flipbook",
    "mesh",
    "trail"
  ],
  "mesh_contract": {
    "size_mapping": "particle size (x,y) maps to mesh local (x,y,x), multiplied by mesh_scale",
    "rotation": "particle spin around mesh Z, then authored XYZ Euler degrees, then alignment",
    "alignment": "world: fixed world axes; velocity: local +Y along velocity, zero speed uses world axes; stable fallback near world Z",
    "submesh": "explicit zero-based index, default 0; no inherited mesh material; one instanced draw per output",
    "material": "unlit transparent vfx_mesh_alpha/vfx_mesh_additive/vfx_mesh_premul; empty GUID uses builtin",
    "vertex_input": "builtin requires POSITION float3 and TEXCOORD0 float2; all selected shader inputs must match mesh semantic/type",
    "constants": "per-material nonarray _VfxMeshScale float4, _VfxMeshRotation float4, _VfxMeshAlignment uint",
    "validation": "mesh requires nonempty mesh_guid; nonmesh requires default mesh fields; no lit/shadow/GBuffer/RT support"
  },
  "trail_contract": {
    "mode": "world-space emitter_trajectory only; no per-particle/local trajectory mode",
    "sampling": "simulation ticks; position must change and both min_distance and sample_interval thresholds must pass",
    "lifetime": "Pause freezes; StopEmitting stops sampling and drains existing points; StopClear clears; Teleport breaks the segment",
    "width": "width * width_over_length(normalized retained arc length), world units",
    "color": "color_over_age(normalized point age); linear HDR RGB and alpha [0,1]",
    "uv": "cumulative world distance / uv_distance; no point-count-dependent UV normalization",
    "owner": "runtime instance fixed-capacity ring; copied centerline; per-View facing does not sample or simulate"
  },
  "parameter_contract": {
    "identity": "At most 64 unique IDs/names and 256 bindings. Names require nonempty text of at most 128 UTF-8 bytes.",
    "types": "float=x; vector=xyz; color=RGBA; bool=boolean. Defaults and overrides have the exact declared type.",
    "bindings": "Each emitter/target pair can be bound once across the effect; emitter GUIDs must exist. No arbitrary memory/reflection paths.",
    "float_targets": "emission_rate_multiplier, size_multiplier, renderer_intensity: float range within [0,64]",
    "vector_targets": "birth_velocity, acceleration: vector range within [-1000000,1000000]",
    "color_target": "color_multiplier: color range within [0,1000000], with alpha additionally in [0,1]",
    "bool_target": "emission_enabled: bool, canonical min/max 0/1; missing bool bounds decode to 0/1",
    "validation": "Raw finite JSON doubles must lie inside the declared range before f32 conversion. Values are rejected, never clamped.",
    "scope": "Asset parameters define defaults/bindings. Runtime overrides belong to the instance and do not edit an asset revision.",
)json"
               R"json(    "phase": "birth_velocity: births; rate/enabled: future spawn; acceleration: live update; size/color/intensity: output."
  },
  "child_event_contract": {
    "output": "child_asset only; no emitter trigger graph, probability or implicit shared material writes",
    "identity": "Stable event GUID dispatches gameplay; name is a nonempty UI label (duplicates allowed, at most 128 UTF-8 bytes).",
    "source": "Particle birth/death and emitter complete require a local emitter; effect complete/gameplay require empty source.",
    "dispatch": "On-demand, stable next-step dispatch; no recursive stepping. StopEmitting suppresses future child creation.",
    "validation": "Candidate and playback closures reject cycles/self references, depth over 4, nodes over 256 and event edges over 1024.",
    "scope": "Depth is a candidate/playback closure limit, not a claimed invariant for every existing ancestor in the asset database."
  },
  "limits": {
    "emitters": 256,
    "capacity_per_emitter": 65536,
    "capacity_per_effect": 262144,
    "bursts_per_emitter": 4096,
    "curve_keys": 256,
    "renderer_count": 16,
    "parameters": 64,
    "parameter_bindings": 256,
    "events": 64,
    "child_graph_depth": 4,
    "child_graph_nodes": 256,
    "child_graph_edges": 1024,
    "trail_points_per_output": 1024,
    "trail_points_per_effect": 65536,
    "emission_rate_per_second": 1000000,
    "numeric_magnitude": 1000000,
    "duration_seconds": 1000000,
    "flipbook_axis": 4096
  },
  "reserved_renderers": [],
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
)json"
               R"json(      "events": {
        "type": "array", "maxItems": 64, "default": [],
        "items": {
          "type": "object", "additionalProperties": false, "required": ["child_asset_guid"],
          "properties": {
            "id": {
              "type": "string", "format": "uuid",
              "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "name": { "type": "string", "minLength": 1, "maxLength": 128, "default": "Child event" },
            "trigger": {
              "type": "string", "default": "particle_birth",
              "enum": ["particle_birth", "particle_death", "emitter_complete", "effect_complete", "gameplay"]
            },
            "source_emitter_id": {
              "type": "string", "format": "uuid", "default": "",
              "pattern": "^$|^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "child_asset_guid": {
              "type": "string", "format": "uuid",
              "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            }
          }
        }
      },
      "parameters": {
        "type": "array", "maxItems": 64, "default": [],
        "items": {
          "type": "object", "additionalProperties": false, "required": ["bindings"],
          "properties": {
            "id": {
              "type": "string", "format": "uuid",
              "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
            },
            "name": { "type": "string", "minLength": 1, "maxLength": 128, "default": "Parameter" },
            "type": { "type": "string", "enum": ["float", "vector", "color", "bool"], "default": "float" },
            "default": { "description": "Type-dependent value: number, [x,y,z], [r,g,b,a], or boolean; validated by the shared codec." },
            "min": { "type": "number", "minimum": -1000000, "maximum": 1000000, "default": 0 },
            "max": { "type": "number", "minimum": -1000000, "maximum": 1000000, "default": 64 },
            "unit": { "type": "string", "maxLength": 64, "default": "" },
            "tooltip": { "type": "string", "maxLength": 1024, "default": "" },
            "bindings": {
              "type": "array", "minItems": 1, "maxItems": 256,
              "items": {
                "type": "object", "additionalProperties": false, "required": ["emitter_id", "target"],
                "properties": {
                  "emitter_id": {
                    "type": "string", "format": "uuid",
                    "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                  },
                  "target": {
                    "type": "string",
                    "enum": ["emission_rate_multiplier", "size_multiplier", "color_multiplier", "birth_velocity", "acceleration",
                             "emission_enabled", "renderer_intensity"]
                  }
                }
              }
            }
          }
        }
      },      "emitters": {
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
)json"
               R"json(            },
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
              "description": "cpu remains the default; gpu is opt-in and restricted to the gpu_m3 feature matrix and runtime capability checks."
            },
            "space": {
              "type": "string",
              "enum": [
                "local",
                "world"
              ],
              "default": "local"
            },
            "bounds": {
              "type": "object", "additionalProperties": false, "required": ["bounds_min", "bounds_max"],
              "properties": {
                "bounds_min": {"type":"array","minItems":3,"maxItems":3,"items":{"type":"number"}},
                "bounds_max": {"type":"array","minItems":3,"maxItems":3,"items":{"type":"number"}}
              }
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
)json"
               R"json(                  "$ref": "#/definitions/scalar",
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
                "wind_strength": {
                  "type": "number", "minimum": 0, "maximum": 1000000, "default": 0,
                  "unit": "1/second", "description": "World-only velocity response to scene wind; zero disables"
                },
                "collision_plane": {
                  "type": "object", "additionalProperties": false,
                  "properties": {
                    "height": {"type":"number","minimum":-1000000,"maximum":1000000,"default":0},
                    "restitution": {"type":"number","minimum":0,"maximum":1,"default":0}
                  },
                  "description": "Optional world Y collision plane, absent disables"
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
)json"
               R"json(                  "id": {
                    "type": "string",
                    "format": "uuid",
                    "pattern": "^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                  },
                  "type": {
                    "type": "string",
                    "enum": [
                      "billboard",
                      "stretched_billboard",
                      "flipbook",
                      "mesh",
                      "trail"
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
                  "mesh_guid": {
                    "type": "string", "default": "",
                    "pattern": "^$|^[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$"
                  },
                  "mesh_submesh": { "type": "integer", "minimum": 0, "maximum": 65535, "default": 0 },
                  "mesh_scale": {
                    "type": "array", "minItems": 3, "maxItems": 3, "default": [1,1,1],
                    "items": { "type": "number", "minimum": 0, "maximum": 1000000 }
                  },
                  "mesh_rotation_degrees": {
                    "type": "array", "minItems": 3, "maxItems": 3, "default": [0,0,0],
                    "items": { "type": "number", "minimum": -1000000, "maximum": 1000000 }
                  },
                  "mesh_alignment": { "type": "string", "enum": ["world", "velocity"], "default": "world" },
                  "trail": {
                    "type": "object", "additionalProperties": false, "default": {},
                    "properties": {
                      "mode": { "type": "string", "enum": ["emitter_trajectory"], "default": "emitter_trajectory" },
                      "space": { "type": "string", "enum": ["world"], "default": "world" },
                      "uv_mode": { "type": "string", "enum": ["distance"], "default": "distance" },
                      "point_lifetime": { "type": "number", "minimum": 0, "exclusiveMinimum": true, "maximum": 30, "default": 1 },
                      "min_distance": { "type": "number", "minimum": 0, "maximum": 1000000, "default": 0.02 },
                      "sample_interval": { "type": "number", "minimum": 0.004166666666666667, "maximum": 1, "default": 0.01666666753590107 },
                      "max_points": { "type": "integer", "minimum": 2, "maximum": 1024, "default": 128 },
)json"
               R"json(                      "width": { "type": "number", "minimum": 0, "maximum": 1000000, "default": 0.1 },
                      "width_over_length": { "$ref": "#/definitions/curve", "default": [{"t":0,"value":1},{"t":1,"value":1}] },
                      "color_over_age": { "$ref": "#/definitions/gradient", "default": [{"t":0,"color":[1,1,1,1]},{"t":1,"color":[1,1,1,1]}] },
                      "uv_distance": { "type": "number", "minimum": 0, "exclusiveMinimum": true, "maximum": 1000000, "default": 1 },
                      "teleport_distance": { "type": "number", "minimum": 0, "exclusiveMinimum": true, "maximum": 1000000, "default": 10 }
                    }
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
                  "medium_fog": {"type":"boolean","default":false,"description":"GPU premultiplied billboard family shared medium; absent disables"},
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
)json"
               R"json(    "world_velocity": "linear emitter matrix transforms direction, )json"
               R"json(then normalize to preserve authored speed; nonuniform scale can turn oblique directions",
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
