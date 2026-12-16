#include <algorithm>
#include "Framework/Common/StringUtils.h"
#include "Automation/AutomationTypes.h"

#include <format>
#include <cmath>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            bool ValidateObjectFields(const Vector<AutomationParamDesc> &fields, const AutomationObject &object,
                                      const String &path, String &error)
            {
                for (const AutomationParamDesc &field : fields)
                {
                    const auto it = object.find(field._name);
                    if (it == object.end())
                    {
                        if (field._required)
                        {
                            error = std::format("missing required argument '{}'", path.empty() ? field._name : path + "." + field._name);
                            return false;
                        }
                        continue;
                    }
                    const String field_path = path.empty() ? field._name : path + "." + field._name;
                    AutomationParamDesc value_schema = field;
                    value_schema._name = field_path;
                    if (!ValidateAutomationValue(value_schema, it->second, error))
                        return false;
                }
                return true;
            }

            bool ValidateValueShape(const AutomationParamDesc &param, const AutomationValue &value,
                                    const String &path, String &error)
            {
                switch (param._type)
                {
                    case EAutomationValueType::kAny:
                        break;
                    case EAutomationValueType::kBool:
                        if (!value.IsBool()) error = std::format("argument '{}' must be boolean", path);
                        break;
                    case EAutomationValueType::kInteger:
                        if (!value.IsInt()) error = std::format("argument '{}' must be integer", path);
                        break;
                    case EAutomationValueType::kFloat:
                        if (!value.IsNumber()) error = std::format("argument '{}' must be number", path);
                        break;
                    case EAutomationValueType::kObject:
                    case EAutomationValueType::kEntityReference:
                    case EAutomationValueType::kAssetReference:
                    case EAutomationValueType::kObjectReference:
                        if (!value.IsObject()) error = std::format("argument '{}' must be a JSON object", path);
                        break;
                    case EAutomationValueType::kArray:
                    case EAutomationValueType::kVector:
                    case EAutomationValueType::kQuaternion:
                    case EAutomationValueType::kColor:
                        if (!value.IsArray()) error = std::format("argument '{}' must be a JSON array", path);
                        break;
                    case EAutomationValueType::kGuid:
                    case EAutomationValueType::kEnum:
                    case EAutomationValueType::kString:
                        if (!value.IsString()) error = std::format("argument '{}' must be a string", path);
                        break;
                    default:
                        break;
                }
                if (!error.empty())
                    return false;

                if (!param._enum_values.empty() && value.IsString())
                {
                    const auto it = std::find(param._enum_values.begin(), param._enum_values.end(), value.AsString());
                    if (it == param._enum_values.end())
                    {
                        error = std::format("argument '{}' is not one of the allowed values", path);
                        return false;
                    }
                }
                if (param._has_range && value.IsNumber())
                {
                    const f64 number = value.AsFloat();
                    if (!std::isfinite(number) || number < param._minimum || number > param._maximum)
                    {
                        error = std::format("argument '{}' must be within [{}, {}]", path, param._minimum, param._maximum);
                        return false;
                    }
                }
                return true;
            }
        }// namespace

        bool AutomationValue::AsBool(bool default_value) const
        {
            if (const bool *value = std::get_if<bool>(&_value))
                return *value;
            return default_value;
        }

        i64 AutomationValue::AsInt(i64 default_value) const
        {
            if (const i64 *value = std::get_if<i64>(&_value))
                return *value;
            if (const u64 *value = std::get_if<u64>(&_value))
                return static_cast<i64>(*value);
            if (const f64 *value = std::get_if<f64>(&_value))
                return static_cast<i64>(*value);
            return default_value;
        }

        u64 AutomationValue::AsUInt(u64 default_value) const
        {
            if (const u64 *value = std::get_if<u64>(&_value))
                return *value;
            if (const i64 *value = std::get_if<i64>(&_value))
                return static_cast<u64>(*value);
            if (const f64 *value = std::get_if<f64>(&_value))
                return static_cast<u64>(*value);
            return default_value;
        }

        f64 AutomationValue::AsFloat(f64 default_value) const
        {
            if (const f64 *value = std::get_if<f64>(&_value))
                return *value;
            if (const i64 *value = std::get_if<i64>(&_value))
                return static_cast<f64>(*value);
            if (const u64 *value = std::get_if<u64>(&_value))
                return static_cast<f64>(*value);
            return default_value;
        }

        const String *AutomationValue::AsStringPtr() const
        {
            return std::get_if<String>(&_value);
        }

        String AutomationValue::AsString(const String &default_value) const
        {
            if (const String *value = std::get_if<String>(&_value))
                return *value;
            return default_value;
        }

        const AutomationArray &AutomationValue::AsArray() const
        {
            static const AutomationArray kEmptyArray;
            if (const auto *array = std::get_if<std::shared_ptr<AutomationArray>>(&_value))
            {
                if (*array)
                    return **array;
            }
            return kEmptyArray;
        }

        const AutomationObject &AutomationValue::AsObject() const
        {
            static const AutomationObject kEmptyObject;
            if (const auto *object = std::get_if<std::shared_ptr<AutomationObject>>(&_value))
            {
                if (*object)
                    return **object;
            }
            return kEmptyObject;
        }

        AutomationArray &AutomationValue::EnsureArray()
        {
            if (auto *array = std::get_if<std::shared_ptr<AutomationArray>>(&_value))
            {
                if (!*array)
                    *array = std::make_shared<AutomationArray>();
                return **array;
            }
            _value = std::make_shared<AutomationArray>();
            return *std::get<std::shared_ptr<AutomationArray>>(_value);
        }

        AutomationObject &AutomationValue::EnsureObject()
        {
            if (auto *object = std::get_if<std::shared_ptr<AutomationObject>>(&_value))
            {
                if (!*object)
                    *object = std::make_shared<AutomationObject>();
                return **object;
            }
            _value = std::make_shared<AutomationObject>();
            return *std::get<std::shared_ptr<AutomationObject>>(_value);
        }

        AutomationArray &AutomationValue::Array()
        {
            return EnsureArray();
        }

        AutomationObject &AutomationValue::Object()
        {
            return EnsureObject();
        }

        void AutomationValue::SetMember(const String &key, AutomationValue value)
        {
            Object().emplace(key, std::move(value));
        }

        void AutomationValue::Dump(String &out) const
        {
            if (IsNull())
            {
                out += "null";
                return;
            }
            if (IsBool())
            {
                out += AsBool() ? "true" : "false";
                return;
            }
            if (IsInt())
            {
                out += std::to_string(AsInt());
                return;
            }
            if (IsFloat())
            {
                out += std::to_string(AsFloat());
                return;
            }
            if (IsString())
            {
                out += '"';
                out += AsString();
                out += '"';
                return;
            }
            if (IsArray())
            {
                out += '[';
                bool first = true;
                for (const AutomationValue &item : AsArray())
                {
                    if (!first)
                        out += ", ";
                    first = false;
                    item.Dump(out);
                }
                out += ']';
                return;
            }
            if (IsObject())
            {
                out += '{';
                bool first = true;
                for (const auto &[key, value] : AsObject())
                {
                    if (!first)
                        out += ", ";
                    first = false;
                    out += key;
                    out += ':';
                    value.Dump(out);
                }
                out += '}';
                return;
            }
            out += '?';
        }

        String AutomationValue::Dump() const
        {
            String out;
            Dump(out);
            return out;
        }

        bool AutomationValue::operator==(const AutomationValue &other) const
        {
            if (IsNull())
                return other.IsNull();
            if (IsBool())
                return other.IsBool() && AsBool() == other.AsBool();
            if (IsString())
            {
                const String *a = AsStringPtr();
                const String *b = other.AsStringPtr();
                return a != nullptr && b != nullptr && *a == *b;
            }
            if (IsArray())
                return other.IsArray() && AsArray() == other.AsArray();
            if (IsObject())
                return other.IsObject() && AsObject() == other.AsObject();
            if (IsNumber() && other.IsNumber())
            {
                if (IsFloat() || other.IsFloat())
                    return AsFloat() == other.AsFloat();
                return AsInt() == other.AsInt() && AsUInt() == other.AsUInt();
            }
            return false;
        }

        AutomationPermissionSet AutomationPermissionSet::ReadOnly()
        {
            return AutomationPermissionSet{};
        }

        AutomationPermissionSet AutomationPermissionSet::All()
        {
            AutomationPermissionSet policy;
            policy._mask = static_cast<u32>(EAutomationPermission::kReadOnly) |
                           static_cast<u32>(EAutomationPermission::kSafeWrite) |
                           static_cast<u32>(EAutomationPermission::kDestructiveWrite) |
                           static_cast<u32>(EAutomationPermission::kExternalEffect);
            return policy;
        }

        AutomationPermissionSet AutomationPermissionSet::With(EAutomationPermission permission)
        {
            AutomationPermissionSet policy;
            policy.Grant(permission);
            return policy;
        }

        bool AutomationPermissionSet::Parse(StringView grants, AutomationPermissionSet &out, String &error)
        {
            out = AutomationPermissionSet::ReadOnly();
            const String trimmed = StringUtils::Trim(grants);
            if (trimmed.empty() || trimmed == "none")
                return true;
            if (trimmed == "all")
            {
                out = All();
                return true;
            }

            size_t begin = 0u;
            while (begin <= trimmed.size())
            {
                const size_t separator = trimmed.find(',', begin);
                const String token = StringUtils::Trim(StringView(trimmed).substr(
                    begin, separator == String::npos ? String::npos : separator - begin));
                if (token.empty() || token == "read_only")
                {
                    // read_only is always implied.
                }
                else if (token == "safe_write")
                    out.Grant(EAutomationPermission::kSafeWrite);
                else if (token == "destructive_write")
                    out.Grant(EAutomationPermission::kDestructiveWrite);
                else if (token == "external_effect")
                    out.Grant(EAutomationPermission::kExternalEffect);
                else
                {
                    error = std::format("unknown automation permission '{}'", token);
                    return false;
                }
                if (separator == String::npos)
                    break;
                begin = separator + 1u;
            }
            return true;
        }

        AutomationPermissionSet &AutomationPermissionSet::Grant(EAutomationPermission permission)
        {
            _mask |= static_cast<u32>(permission);
            return *this;
        }

        bool AutomationPermissionSet::Allows(EAutomationPermission permission) const
        {
            if (permission == EAutomationPermission::kReadOnly)
                return true;
            return (_mask & static_cast<u32>(permission)) != 0u;
        }

        bool AutomationPermissionSet::Has(EAutomationPermission permission) const
        {
            return (_mask & static_cast<u32>(permission)) != 0u;
        }

        const char *AutomationPermissionToString(EAutomationPermission permission)
        {
            switch (permission)
            {
                case EAutomationPermission::kReadOnly: return "read_only";
                case EAutomationPermission::kSafeWrite: return "safe_write";
                case EAutomationPermission::kDestructiveWrite: return "destructive_write";
                case EAutomationPermission::kExternalEffect: return "external_effect";
            }
            return "read_only";
        }

        const char *AutomationValueTypeToString(EAutomationValueType type)
        {
            switch (type)
            {
                case EAutomationValueType::kNull: return "null";
                case EAutomationValueType::kAny: return "any";
                case EAutomationValueType::kBool: return "bool";
                case EAutomationValueType::kInteger: return "integer";
                case EAutomationValueType::kFloat: return "float";
                case EAutomationValueType::kString: return "string";
                case EAutomationValueType::kGuid: return "guid";
                case EAutomationValueType::kEnum: return "enum";
                case EAutomationValueType::kVector: return "vector";
                case EAutomationValueType::kQuaternion: return "quaternion";
                case EAutomationValueType::kColor: return "color";
                case EAutomationValueType::kArray: return "array";
                case EAutomationValueType::kObject: return "object";
                case EAutomationValueType::kEntityReference: return "entity_ref";
                case EAutomationValueType::kAssetReference: return "asset_ref";
                case EAutomationValueType::kObjectReference: return "object_ref";
            }
            return "string";
        }

        const char *AutomationRunModeToString(EAutomationRunMode mode)
        {
            switch (mode)
            {
                case EAutomationRunMode::kAny: return "any";
                case EAutomationRunMode::kEdit: return "edit";
                case EAutomationRunMode::kPlay: return "play";
            }
            return "any";
        }

        bool ValidateAutomationValue(const AutomationParamDesc &param, const AutomationValue &value, String &error)
        {
            error.clear();
            if (value.IsNull())
            {
                if (param._strict)
                {
                    error = std::format("argument '{}' cannot be null", param._name);
                    return false;
                }
                return true;
            }

            if (param._is_array)
            {
                if (!value.IsArray())
                {
                    error = std::format("argument '{}' must be a JSON array", param._name);
                    return false;
                }
                if (value.AsArray().size() < param._min_items || (param._max_items != 0u && value.AsArray().size() > param._max_items))
                {
                    error = std::format("argument '{}' array count must be within [{}, {}]; split the request",
                                        param._name, param._min_items, param._max_items);
                    return false;
                }
                // Scalar array item types remain permissive for compatibility
                // with existing callers; declared object fields, enums and
                // ranges are still validated per item.
                const bool validate_items = param._strict || param._type == EAutomationValueType::kObject ||
                                            !param._enum_values.empty() || param._has_range;
                if (!validate_items)
                    return true;
                const AutomationArray &array = value.AsArray();
                for (size_t index = 0u; index < array.size(); ++index)
                {
                    AutomationParamDesc item_schema = param;
                    item_schema._is_array = false;
                    item_schema._name = std::format("{}[{}]", param._name, index);
                    if (!ValidateAutomationValue(item_schema, array[index], error))
                        return false;
                }
                return true;
            }

            if (!ValidateValueShape(param, value, param._name, error))
                return false;
            if (param._type == EAutomationValueType::kObject && !param._fields.empty() && value.IsObject())
            {
                if (param._strict)
                {
                    for (const auto &[key, member] : value.AsObject())
                    {
                        (void)member;
                        if (std::none_of(param._fields.begin(), param._fields.end(), [&](const auto &field) { return field._name == key; }))
                        {
                            error = std::format("unknown argument '{}.{}'", param._name, key);
                            return false;
                        }
                    }
                }
                return ValidateObjectFields(param._fields, value.AsObject(), param._name, error);
            }
            return true;
        }
        bool ReadStringMember(const AutomationObject &object, const char *key, String &out, bool required,
                              String &error)
        {
            const auto it = object.find(key);
            if (it == object.end())
            {
                if (required)
                    error = std::format("'{}' is required", key);
                return !required;
            }
            if (!it->second.IsString())
            {
                error = std::format("'{}' must be a string", key);
                return false;
            }
            out = it->second.AsString();
            return true;
        }
        String ReadStringMember(const AutomationObject &object, const char *key, const String &fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->second.IsString() ? it->second.AsString() : fallback;
        }

        i64 ReadIntMember(const AutomationObject &object, const char *key, i64 fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->second.IsInt() ? it->second.AsInt() : fallback;
        }

        f64 ReadFloatMember(const AutomationObject &object, const char *key, f64 fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->second.IsNumber() ? it->second.AsFloat() : fallback;
        }

        bool ReadBoolMember(const AutomationObject &object, const char *key, bool fallback)
        {
            const auto it = object.find(key);
            return it != object.end() && it->second.IsBool() ? it->second.AsBool() : fallback;
        }
    }// namespace Editor
}// namespace Ailu
