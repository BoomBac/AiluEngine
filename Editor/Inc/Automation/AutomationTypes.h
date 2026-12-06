#pragma once
#ifndef __AUTOMATION_TYPES_H__
#define __AUTOMATION_TYPES_H__

#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Containers/Map.h"

#include <algorithm>
#include <memory>
#include <type_traits>
#include <variant>

namespace Ailu
{
    namespace Editor
    {
        class AutomationValue;

        using AutomationArray = Vector<AutomationValue>;
        using AutomationObject = HashMap<String, AutomationValue>;

        // Capability schema carried by automation.list_methods. The transport
        // version is additive: older clients can ignore new metadata fields.
        inline constexpr u32 kAutomationSchemaVersion = 2u;

        // Declared effect of a method. The value is also a bit in
        // AutomationPermissionSet; a caller must be granted the exact effect.
        enum class EAutomationPermission : u32
        {
            kReadOnly = 1u << 0u,
            kSafeWrite = 1u << 1u,
            kDestructiveWrite = 1u << 2u,
            kExternalEffect = 1u << 3u,
        };

        enum class EAutomationRunMode : u32
        {
            kAny,
            kEdit,
            kPlay,
        };

        // Trusted host policy for one submission. Request JSON never carries
        // these grants; transport adapters derive the set from the host.
        class AutomationPermissionSet
        {
        public:
            AutomationPermissionSet() = default;

            static AutomationPermissionSet ReadOnly();
            static AutomationPermissionSet All();
            static AutomationPermissionSet With(EAutomationPermission permission);
            // Parses a comma-separated host grant list: read_only, safe_write,
            // destructive_write, external_effect, none or all.
            static bool Parse(StringView grants, AutomationPermissionSet &out, String &error);

            AutomationPermissionSet &Grant(EAutomationPermission permission);
            bool Allows(EAutomationPermission permission) const;
            bool Has(EAutomationPermission permission) const;
            u32 Mask() const { return _mask; }

        private:
            u32 _mask = static_cast<u32>(EAutomationPermission::kReadOnly);
        };

        // Logical value type used in schemas and in JSON transport. The physical
        // storage of AutomationValue keeps only primitive alternatives; richer
        // values (color / vector / guid / enum / reference) are carried as tagged
        // objects or strings, matching the JSON representation defined in the plan.
        enum class EAutomationValueType
        {
            kNull,
            kBool,
            kInteger,
            kFloat,
            kString,
            kGuid,
            kEnum,
            kVector,
            kQuaternion,
            kColor,
            kArray,
            kObject,
            kEntityReference,
            kAssetReference,
            kObjectReference,
            kAny, // Schema-only: the target property writer validates the concrete JSON value.
        };

        class AutomationValue
        {
        public:
            using Storage = std::variant<
                std::nullptr_t,
                bool,
                i64,
                u64,
                f64,
                String,
                std::shared_ptr<AutomationArray>,
                std::shared_ptr<AutomationObject>>;

            AutomationValue() = default;
            explicit AutomationValue(std::nullptr_t) {}
            explicit AutomationValue(bool value) : _value(value) {}
            explicit AutomationValue(i32 value) : _value(static_cast<i64>(value)) {}
            explicit AutomationValue(u32 value) : _value(static_cast<u64>(value)) {}
            explicit AutomationValue(i64 value) : _value(value) {}
            explicit AutomationValue(u64 value) : _value(value) {}
            explicit AutomationValue(f32 value) : _value(static_cast<f64>(value)) {}
            explicit AutomationValue(f64 value) : _value(value) {}
            explicit AutomationValue(const char *value) : _value(String(value)) {}
            explicit AutomationValue(const String &value) : _value(value) {}
            explicit AutomationValue(String &&value) : _value(std::move(value)) {}

            template<typename E, std::enable_if_t<std::is_enum_v<E>, int> = 0>
            explicit AutomationValue(E value) : _value(static_cast<i64>(value))
            {
            }

            explicit AutomationValue(const AutomationArray &value) : _value(std::make_shared<AutomationArray>(value)) {}
            explicit AutomationValue(AutomationArray &&value) : _value(std::make_shared<AutomationArray>(std::move(value))) {}
            explicit AutomationValue(const AutomationObject &value) : _value(std::make_shared<AutomationObject>(value)) {}
            explicit AutomationValue(AutomationObject &&value) : _value(std::make_shared<AutomationObject>(std::move(value))) {}

            static AutomationValue MakeArray() { return AutomationValue(AutomationArray{}); }
            static AutomationValue MakeObject() { return AutomationValue(AutomationObject{}); }

            // ---- Type queries ----
            bool IsNull() const { return std::holds_alternative<std::nullptr_t>(_value); }
            bool IsBool() const { return std::holds_alternative<bool>(_value); }
            bool IsInt() const { return std::holds_alternative<i64>(_value) || std::holds_alternative<u64>(_value); }
            bool IsFloat() const { return std::holds_alternative<f64>(_value); }
            bool IsNumber() const { return IsInt() || IsFloat(); }
            bool IsString() const { return std::holds_alternative<String>(_value); }
            bool IsArray() const { return std::holds_alternative<std::shared_ptr<AutomationArray>>(_value); }
            bool IsObject() const { return std::holds_alternative<std::shared_ptr<AutomationObject>>(_value); }

            // ---- Accessors (missing / mismatched types fall back to defaults) ----
            bool AsBool(bool default_value = false) const;
            i64 AsInt(i64 default_value = 0) const;
            u64 AsUInt(u64 default_value = 0u) const;
            f64 AsFloat(f64 default_value = 0.0) const;
            const String *AsStringPtr() const;
            String AsString(const String &default_value = {}) const;
            const AutomationArray &AsArray() const;
            const AutomationObject &AsObject() const;

            // ---- Mutating helpers ----
            AutomationArray &Array();
            AutomationObject &Object();
            AutomationArray &EnsureArray();
            AutomationObject &EnsureObject();
            void SetMember(const String &key, AutomationValue value);

            size_t Index() const { return _value.index(); }
            const Storage &StorageRef() const { return _value; }

            // Compact single-line debug dump (ASCII only).
            void Dump(String &out) const;
            String Dump() const;

            bool operator==(const AutomationValue &other) const;
            bool operator!=(const AutomationValue &other) const { return !(*this == other); }

        private:
            Storage _value{nullptr};
        };

        // Fixed error codes shared by every automation domain.
        namespace AutomationErrors
        {
            inline constexpr const char *kEditorNotReady = "editor_not_ready";
            inline constexpr const char *kEditorShuttingDown = "editor_shutting_down";
            inline constexpr const char *kEditorInPlayMode = "editor_in_play_mode";
            inline constexpr const char *kProjectNotOpen = "project_not_open";
            inline constexpr const char *kSceneNotOpen = "scene_not_open";
            inline constexpr const char *kSceneNotFound = "scene_not_found";
            inline constexpr const char *kSceneRevisionConflict = "scene_revision_conflict";
            inline constexpr const char *kTargetNotFound = "target_not_found";
            inline constexpr const char *kEntityNotFound = "entity_not_found";
            inline constexpr const char *kAssetNotFound = "asset_not_found";
            inline constexpr const char *kComponentNotFound = "component_not_found";
            inline constexpr const char *kPropertyNotFound = "property_not_found";
            inline constexpr const char *kPropertyNotEditable = "property_not_editable";
            inline constexpr const char *kActionNotFound = "action_not_found";
            inline constexpr const char *kInvalidArgument = "invalid_argument";
            inline constexpr const char *kInvalidGuid = "invalid_guid";
            inline constexpr const char *kInvalidType = "invalid_type";
            inline constexpr const char *kAmbiguousTarget = "ambiguous_target";
            inline constexpr const char *kPermissionDenied = "permission_denied";
            inline constexpr const char *kCommandFailed = "command_failed";
            inline constexpr const char *kTransactionFailed = "transaction_failed";
            inline constexpr const char *kTransportError = "transport_error";
            inline constexpr const char *kTimeout = "timeout";
            inline constexpr const char *kCancelled = "cancelled";
            inline constexpr const char *kCaptureBusy = "capture_busy";
            inline constexpr const char *kCaptureNotFound = "capture_not_found";
            inline constexpr const char *kCaptureNotReady = "capture_not_ready";
            inline constexpr const char *kArtifactTooLarge = "artifact_too_large";
            inline constexpr const char *kGameplayBusy = "gameplay_busy";
            inline constexpr const char *kGameplayNotRunning = "gameplay_not_running";
            inline constexpr const char *kGameplayStartFailed = "gameplay_start_failed";
            inline constexpr const char *kPathNotAllowed = "path_not_allowed";
            inline constexpr const char *kAssetExists = "asset_exists";
            inline constexpr const char *kAssetConflict = "asset_conflict";
            inline constexpr const char *kAssetReferenceMissing = "asset_reference_missing";
            inline constexpr const char *kScriptCompileFailed = "script_compile_failed";
            inline constexpr const char *kRecipeInvalid = "recipe_invalid";
            inline constexpr const char *kRecipeConflict = "recipe_conflict";
            inline constexpr const char *kContentWriteFailed = "content_write_failed";
            inline constexpr const char *kApprovalRequired = "approval_required";
            inline constexpr const char *kInternalError = "internal_error";
        }// namespace AutomationErrors

        struct AutomationError
        {
            String _code;
            String _message;
            AutomationObject _details;

            static AutomationError Make(String code, String message)
            {
                AutomationError error;
                error._code = std::move(code);
                error._message = std::move(message);
                return error;
            }
        };

        struct AutomationResult
        {
            bool _success = false;
            AutomationValue _data;
            AutomationError _error;

            static AutomationResult Ok(AutomationValue data = AutomationValue{})
            {
                AutomationResult result;
                result._success = true;
                result._data = std::move(data);
                return result;
            }
            static AutomationResult Fail(AutomationError error)
            {
                AutomationResult result;
                result._success = false;
                result._error = std::move(error);
                return result;
            }
            static AutomationResult Fail(String code, String message)
            {
                return Fail(AutomationError::Make(std::move(code), std::move(message)));
            }
        };

        // Audit metadata supplied by the transport. None of these fields grant
        // permissions; authorization comes from AutomationPermissionSet.
        struct AutomationRequestContext
        {
            String _caller;
            bool _interactive = true;
        };

        struct AutomationRequest
        {
            u64 _request_id = 0u;
            String _method;
            AutomationObject _arguments;
            AutomationRequestContext _context;
        };

        struct AutomationParamDesc
        {
            String _name;
            String _description;
            EAutomationValueType _type = EAutomationValueType::kString;
            bool _required = false;
            bool _is_array = false;
            // Opt-in strict schemas preserve legacy callers while bounding structured tool inputs before dispatch.
            bool _strict = false;
            u32 _min_items = 0u;
            u32 _max_items = 0u;
            Vector<String> _enum_values;
            bool _has_range = false;
            f64 _minimum = 0.0;
            f64 _maximum = 0.0;
            // Declared properties when _type is kObject (also applies to each
            // item when _is_array is true).
            Vector<AutomationParamDesc> _fields;

            AutomationParamDesc &AddField(String name, String description, EAutomationValueType type,
                                          bool required = false, bool is_array = false)
            {
                AutomationParamDesc field;
                field._name = std::move(name);
                field._description = std::move(description);
                field._type = type;
                field._required = required;
                field._is_array = is_array;
                _fields.push_back(std::move(field));
                return _fields.back();
            }

            void SetRange(f64 minimum, f64 maximum)
            {
                _has_range = true;
                _minimum = minimum;
                _maximum = maximum;
            }
        };

        struct AutomationSchema
        {
            Vector<AutomationParamDesc> _params;

            const AutomationParamDesc *Find(StringView name) const
            {
                const auto it = std::find_if(_params.begin(), _params.end(),
                                             [&](const AutomationParamDesc &p) { return p._name == name; });
                return it != _params.end() ? &*it : nullptr;
            }

            AutomationParamDesc &AddParam(String name, String description, EAutomationValueType type,
                                          bool required = false, bool is_array = false)
            {
                AutomationParamDesc param;
                param._name = std::move(name);
                param._description = std::move(description);
                param._type = type;
                param._required = required;
                param._is_array = is_array;
                _params.push_back(std::move(param));
                return _params.back();
            }
        };

        String ReadStringMember(const AutomationObject &object, const char *key, const String &fallback = {});
        bool ReadStringMember(const AutomationObject &object, const char *key, String &out, bool required, String &error);
        i64 ReadIntMember(const AutomationObject &object, const char *key, i64 fallback = 0);
        f64 ReadFloatMember(const AutomationObject &object, const char *key, f64 fallback = 0.0);
        bool ReadBoolMember(const AutomationObject &object, const char *key, bool fallback = false);

        const char *AutomationPermissionToString(EAutomationPermission permission);
        const char *AutomationValueTypeToString(EAutomationValueType type);
        const char *AutomationRunModeToString(EAutomationRunMode mode);

        // Validates one argument against its declared schema, including nested
        // object fields, array items, enums and numeric ranges. Error messages
        // use dotted/indexed paths (for example operations[0].operation).
        bool ValidateAutomationValue(const AutomationParamDesc &param, const AutomationValue &value, String &error);
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_TYPES_H__
