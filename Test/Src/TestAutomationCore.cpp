// Unit tests for the editor automation core (AutomationValue / Registry / Service).
// Compiled into the Test target together with Editor/Src/Automation/*.cpp.

#include "Automation/AutomationRegistry.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationTypes.h"

using namespace Ailu;

namespace Ailu::Editor::AutomationCoreTests
{
    bool TestAutomationValuePrimitives()
    {
        if (!AutomationValue{}.IsNull())
            return false;
        if (!AutomationValue(true).IsBool() || AutomationValue(true).AsBool() != true)
            return false;
        if (!AutomationValue(42).IsInt() || AutomationValue(42).AsInt() != 42)
            return false;
        if (AutomationValue(42u).AsUInt() != 42u)
            return false;
        if (AutomationValue(1.5f).AsFloat() != 1.5f)
            return false;
        if (AutomationValue(2.5).AsFloat() != 2.5)
            return false;
        if (!AutomationValue("hello").IsString() || AutomationValue("hello").AsString() != "hello")
            return false;
        // Defaults for missing / mismatched types.
        if (AutomationValue("x").AsBool(true) != true)
            return false;
        if (!AutomationValue(7).AsString().empty())
            return false;
        if (AutomationValue(3.14).AsInt() != 3)
            return false;
        if (AutomationValue{}.AsFloat(9.0) != 9.0)
            return false;
        return true;
    }

    bool TestAutomationValueArrayObject()
    {
        AutomationValue array = AutomationValue::MakeArray();
        if (!array.IsArray())
            return false;
        array.Array().push_back(AutomationValue(1));
        array.Array().push_back(AutomationValue("two"));
        if (array.AsArray().size() != 2u)
            return false;
        if (array.AsArray()[0].AsInt() != 1)
            return false;
        if (array.AsArray()[1].AsString() != "two")
            return false;

        AutomationValue object = AutomationValue::MakeObject();
        object.SetMember("name", AutomationValue("Bob"));
        object.SetMember("hp", AutomationValue(100));
        if (!object.IsObject())
            return false;
        if (object.AsObject().at("hp").AsInt() != 100)
            return false;
        if (object.AsObject().at("name").AsString() != "Bob")
            return false;
        // Object/array variants are mutually exclusive storage slots.
        array.Object().emplace("x", AutomationValue(1));
        if (array.AsObject().at("x").AsInt() != 1)
            return false;
        return true;
    }

    bool TestAutomationValueEquality()
    {
        if (!(AutomationValue(1) == AutomationValue(1)))
            return false;
        if (!(AutomationValue(1) != AutomationValue(2)))
            return false;
        if (!(AutomationValue("a") == AutomationValue("a")))
            return false;
        if (!(AutomationValue("a") != AutomationValue("b")))
            return false;
        if (!(AutomationValue(true) != AutomationValue(false)))
            return false;
        if (!(AutomationValue(1) == AutomationValue(1.0)))
            return false;
        if (AutomationValue(1) == AutomationValue("1"))
            return false;
        // Array deep equality.
        AutomationValue left = AutomationValue::MakeArray();
        left.Array().push_back(AutomationValue(5));
        AutomationValue right = AutomationValue::MakeArray();
        right.Array().push_back(AutomationValue(5));
        if (!(left == right))
            return false;
        right.Array()[0] = AutomationValue(6);
        if (!(left != right))
            return false;
        return true;
    }

    bool TestAutomationRegistry()
    {
        EditorAutomationRegistry registry;
        AutomationMethodDesc desc;
        desc._name = "test.add";
        desc._description = "Add two integers";
        AutomationHandler handler = [](EditorAutomationContext &, const AutomationObject &args) -> AutomationResult
        {
            i64 a = 0;
            i64 b = 0;
            if (const auto it = args.find("a"); it != args.end())
                a = it->second.AsInt();
            if (const auto it = args.find("b"); it != args.end())
                b = it->second.AsInt();
            return AutomationResult::Ok(AutomationValue(a + b));
        };
        if (!registry.Register("test.add", std::move(desc), std::move(handler)))
            return false;
        if (!registry.Contains("test.add"))
            return false;
        if (registry.Find("test.add") == nullptr)
            return false;

        AutomationObject args;
        args.emplace("a", AutomationValue(3));
        args.emplace("b", AutomationValue(4));
        EditorAutomationContext context;
        AutomationResult result = registry.Invoke("test.add", context, args);
        if (!result._success || result._data.AsInt() != 7)
            return false;

        // Duplicate registration is rejected.
        AutomationMethodDesc duplicate;
        duplicate._name = "test.add";
        if (registry.Register("test.add", std::move(duplicate),
                              [](EditorAutomationContext &, const AutomationObject &) -> AutomationResult
                              { return AutomationResult::Ok(AutomationValue{}); }))
            return false;

        // Unknown method reports the fixed error code.
        AutomationResult missing = registry.Invoke("test.missing", context, args);
        if (missing._success)
            return false;
        if (missing._error._code != AutomationErrors::kActionNotFound)
            return false;
        return true;
    }

    bool TestPermissionSets()
    {
        const AutomationPermissionSet read_only = AutomationPermissionSet::ReadOnly();
        if (!read_only.Allows(EAutomationPermission::kReadOnly))
            return false;
        if (read_only.Allows(EAutomationPermission::kSafeWrite) ||
            read_only.Allows(EAutomationPermission::kDestructiveWrite) ||
            read_only.Allows(EAutomationPermission::kExternalEffect))
            return false;

        const AutomationPermissionSet write = AutomationPermissionSet::With(EAutomationPermission::kSafeWrite);
        if (!write.Allows(EAutomationPermission::kSafeWrite) ||
            write.Allows(EAutomationPermission::kDestructiveWrite))
            return false;

        const AutomationPermissionSet all = AutomationPermissionSet::All();
        if (!all.Allows(EAutomationPermission::kSafeWrite) ||
            !all.Allows(EAutomationPermission::kDestructiveWrite) ||
            !all.Allows(EAutomationPermission::kExternalEffect))
            return false;

        AutomationPermissionSet parsed;
        String error;
        if (!AutomationPermissionSet::Parse("safe_write, external_effect", parsed, error) ||
            !parsed.Allows(EAutomationPermission::kSafeWrite) ||
            !parsed.Allows(EAutomationPermission::kExternalEffect) ||
            parsed.Allows(EAutomationPermission::kDestructiveWrite))
            return false;
        if (AutomationPermissionSet::Parse("bogus", parsed, error) || error.empty())
            return false;
        return true;
    }

    bool TestRegistryPermissionGate()
    {
        EditorAutomationRegistry registry;
        int invoked = 0;
        auto register_method = [&](const char *name, EAutomationPermission permission)
        {
            AutomationMethodDesc desc;
            desc._name = name;
            desc._permission = permission;
            registry.Register(name, std::move(desc),
                              [&invoked](EditorAutomationContext &, const AutomationObject &)
                              {
                                  ++invoked;
                                  return AutomationResult::Ok(AutomationValue(true));
                              });
        };
        register_method("test.read", EAutomationPermission::kReadOnly);
        register_method("test.write", EAutomationPermission::kSafeWrite);
        register_method("test.destructive", EAutomationPermission::kDestructiveWrite);
        register_method("test.external", EAutomationPermission::kExternalEffect);
        const AutomationObject arguments;

        const AutomationPermissionSet read_only = AutomationPermissionSet::ReadOnly();
        EditorAutomationContext context;
        context._policy = &read_only;
        if (!registry.Invoke("test.read", context, arguments)._success)
            return false;
        const AutomationResult denied = registry.Invoke("test.write", context, arguments);
        if (denied._success || denied._error._code != AutomationErrors::kPermissionDenied ||
            denied._error._details.find("required_permission") == denied._error._details.end())
            return false;
        if (invoked != 1)
            return false;

        const AutomationPermissionSet write = AutomationPermissionSet::With(EAutomationPermission::kSafeWrite);
        context._policy = &write;
        if (!registry.Invoke("test.write", context, arguments)._success)
            return false;
        if (registry.Invoke("test.destructive", context, arguments)._success ||
            registry.Invoke("test.external", context, arguments)._success)
            return false;

        const AutomationPermissionSet all = AutomationPermissionSet::All();
        context._policy = &all;
        if (!registry.Invoke("test.destructive", context, arguments)._success ||
            !registry.Invoke("test.external", context, arguments)._success)
            return false;

        // A context without a host policy falls back to read-only.
        EditorAutomationContext untrusted;
        if (untrusted._policy != nullptr || registry.Invoke("test.write", untrusted, arguments)._success)
            return false;
        return true;
    }

    bool TestSchemaValidation()
    {
        EditorAutomationRegistry registry;
        AutomationMethodDesc desc;
        desc._name = "test.nested";
        AutomationParamDesc &operations = desc._input_schema.AddParam("operations", "Operations", EAutomationValueType::kObject, true, true);
        operations.AddField("operation", "Operation name", EAutomationValueType::kString, true);
        AutomationParamDesc &mode = operations.AddField("mode", "Mode", EAutomationValueType::kEnum);
        mode._enum_values = {"fast", "safe"};
        AutomationParamDesc &scale = operations.AddField("scale", "Scale", EAutomationValueType::kFloat);
        scale.SetRange(0.5, 2.0);
        registry.Register("test.nested", std::move(desc),
                          [](EditorAutomationContext &, const AutomationObject &) { return AutomationResult::Ok(AutomationValue{}); });

        EditorAutomationContext context;
        const AutomationPermissionSet read_only = AutomationPermissionSet::ReadOnly();
        context._policy = &read_only;

        AutomationObject missing;
        AutomationResult result = registry.Invoke("test.nested", context, missing);
        if (result._success || result._error._code != AutomationErrors::kInvalidArgument)
            return false;

        AutomationObject invalid_item;
        invalid_item.emplace("operations", AutomationValue(AutomationArray{AutomationValue("not-an-object")}));
        result = registry.Invoke("test.nested", context, invalid_item);
        if (result._success || result._error._code != AutomationErrors::kInvalidArgument)
            return false;

        AutomationObject missing_field;
        AutomationObject operation;
        operation.emplace("mode", AutomationValue("fast"));
        missing_field.emplace("operations", AutomationValue(AutomationArray{AutomationValue(operation)}));
        result = registry.Invoke("test.nested", context, missing_field);
        if (result._success || result._error._message.find("operation") == String::npos)
            return false;

        AutomationObject bad_enum;
        AutomationObject bad_enum_item;
        bad_enum_item.emplace("operation", AutomationValue("create"));
        bad_enum_item.emplace("mode", AutomationValue("turbo"));
        bad_enum.emplace("operations", AutomationValue(AutomationArray{AutomationValue(bad_enum_item)}));
        result = registry.Invoke("test.nested", context, bad_enum);
        if (result._success || result._error._code != AutomationErrors::kInvalidArgument)
            return false;

        AutomationObject bad_range;
        AutomationObject bad_range_item;
        bad_range_item.emplace("operation", AutomationValue("create"));
        bad_range_item.emplace("scale", AutomationValue(3.0));
        bad_range.emplace("operations", AutomationValue(AutomationArray{AutomationValue(bad_range_item)}));
        result = registry.Invoke("test.nested", context, bad_range);
        if (result._success || result._error._message.find("within") == String::npos)
            return false;

        AutomationObject valid;
        AutomationObject valid_item;
        valid_item.emplace("operation", AutomationValue("create"));
        valid_item.emplace("mode", AutomationValue("safe"));
        valid_item.emplace("scale", AutomationValue(1.5));
        valid.emplace("operations", AutomationValue(AutomationArray{AutomationValue(valid_item)}));
        return registry.Invoke("test.nested", context, valid)._success;
    }

    bool TestListMethodsSchema()
    {
        EditorAutomationService service;
        service.Initialize();
        AutomationMethodDesc desc;
        desc._name = "test.schema";
        desc._version = 3u;
        desc._permission = EAutomationPermission::kSafeWrite;
        desc._run_mode = EAutomationRunMode::kEdit;
        AutomationParamDesc &options = desc._input_schema.AddParam("options", "Nested options", EAutomationValueType::kObject, true);
        options.AddField("mode", "Mode", EAutomationValueType::kEnum, true);
        options._fields.back()._enum_values = {"a", "b"};
        options.AddField("limit", "Limit", EAutomationValueType::kInteger).SetRange(1.0, 8.0);
        service.Registry().Register("test.schema", std::move(desc),
                                    [](EditorAutomationContext &, const AutomationObject &)
                                    { return AutomationResult::Ok(AutomationValue{}); });

        AutomationRequest request;
        request._method = "automation.list_methods";
        std::future<AutomationResult> future = service.Submit(std::move(request), AutomationPermissionSet::ReadOnly());
        service.Tick();
        future.wait();
        const AutomationResult result = future.get();
        service.Finalize();
        if (!result._success)
            return false;
        const auto &data = result._data.AsObject();
        const auto schema_version = data.find("schema_version");
        if (schema_version == data.end() || schema_version->second.AsUInt() != kAutomationSchemaVersion)
            return false;
        const auto registry_revision = data.find("registry_revision");
        if (registry_revision == data.end() || registry_revision->second.AsUInt() == 0u)
            return false;
        const auto methods = data.find("methods");
        if (methods == data.end() || !methods->second.IsArray())
            return false;
        for (const AutomationValue &value : methods->second.AsArray())
        {
            const auto &method = value.AsObject();
            if (method.at("name").AsString() != "test.schema")
                continue;
            if (method.at("version").AsInt() != 3 || method.at("permission").AsString() != "safe_write" ||
                method.at("run_mode").AsString() != "edit")
                return false;
            const auto input = method.at("input_schema").AsArray();
            if (input.size() != 1u)
                return false;
            const auto &parameter = input[0].AsObject();
            const auto fields = parameter.find("fields");
            if (fields == parameter.end() || !fields->second.IsArray() || fields->second.AsArray().size() != 2u)
                return false;
            const auto &limit = fields->second.AsArray()[1].AsObject();
            return limit.at("minimum").AsFloat() == 1.0 && limit.at("maximum").AsFloat() == 8.0;
        }
        return false;
    }

    bool TestServiceTrustedPolicyAndReadiness()
    {
        EditorAutomationService service;
        AutomationRequest request;
        request._method = "automation.ping";
        std::future<AutomationResult> future = service.Submit(request, AutomationPermissionSet::ReadOnly());
        future.wait();
        if (future.get()._error._code != AutomationErrors::kEditorNotReady)
            return false;

        service.Initialize();
        bool invoked = false;
        AutomationMethodDesc desc;
        desc._name = "test.service_write";
        desc._permission = EAutomationPermission::kSafeWrite;
        service.Registry().Register("test.service_write", std::move(desc),
                                    [&invoked](EditorAutomationContext &, const AutomationObject &)
                                    {
                                        invoked = true;
                                        return AutomationResult::Ok(AutomationValue(true));
                                    });

        AutomationRequest denied;
        denied._method = "test.service_write";
        future = service.Submit(std::move(denied), AutomationPermissionSet::ReadOnly());
        service.Tick();
        future.wait();
        if (future.get()._success || invoked)
            return false;

        AutomationRequest allowed;
        allowed._method = "test.service_write";
        future = service.Submit(std::move(allowed), AutomationPermissionSet::With(EAutomationPermission::kSafeWrite));
        service.Tick();
        future.wait();
        const bool success = future.get()._success && invoked;
        service.Finalize();
        return success;
    }

    bool TestServiceFinalizePending()
    {
        EditorAutomationService service;
        service.Initialize();
        AutomationRequest request;
        request._method = "automation.ping";
        std::future<AutomationResult> future = service.Submit(std::move(request), AutomationPermissionSet::ReadOnly());
        service.Finalize();
        future.wait();
        const AutomationResult result = future.get();
        return !result._success && result._error._code == AutomationErrors::kEditorShuttingDown;
    }

    bool TestAutomationServiceSubmitTick()
    {
        EditorAutomationService service;
        service.Initialize();
        if (!service.IsReady())
            return false;

        AutomationRequest request;
        request._request_id = 1u;
        request._method = "automation.ping";
        request._arguments.emplace("token", AutomationValue(1234));

        std::future<AutomationResult> future = service.Submit(std::move(request), AutomationPermissionSet::ReadOnly());
        if (!future.valid())
            return false;
        service.Tick();
        future.wait();
        AutomationResult result = future.get();
        if (!result._success)
            return false;
        if (result._data.AsObject().at("token").AsInt() != 1234)
            return false;
        if (result._data.AsObject().at("pong").AsBool() != true)
            return false;

        service.Finalize();
        return true;
    }
}// namespace Ailu::Editor::AutomationCoreTests
