#include "Automation/PluginAutomationHost.h"

#include "Automation/AutomationJson.h"
#include "Framework/Common/Log.h"

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            bool MapPermission(EPluginAutomationPermission permission, EAutomationPermission &out)
            {
                switch (permission)
                {
                    case EPluginAutomationPermission::kReadOnly: out = EAutomationPermission::kReadOnly; return true;
                    case EPluginAutomationPermission::kSafeWrite: out = EAutomationPermission::kSafeWrite; return true;
                    case EPluginAutomationPermission::kDestructiveWrite:
                        out = EAutomationPermission::kDestructiveWrite;
                        return true;
                    case EPluginAutomationPermission::kExternalEffect:
                        out = EAutomationPermission::kExternalEffect;
                        return true;
                }
                return false;
            }
        }// namespace

        EditorPluginAutomationHost::EditorPluginAutomationHost(EditorAutomationRegistry &registry) : _registry(registry)
        {
        }

        EditorPluginAutomationHost::~EditorPluginAutomationHost()
        {
            UnregisterAll();
        }

        u64 EditorPluginAutomationHost::RegisterAutomationMethod(
            u64 owner_token, const char *method, const char *description, EPluginAutomationPermission permission,
            PluginAutomationHandler handler, void *user_data) noexcept
        {
            if (owner_token == 0u || method == nullptr || method[0] == '\0' || handler == nullptr ||
                _next_handle == 0u)
                return 0u;

            EAutomationPermission editor_permission;
            if (!MapPermission(permission, editor_permission))
                return 0u;

            AutomationMethodDesc desc;
            desc._name = method;
            desc._description = description != nullptr ? description : "";
            desc._permission = editor_permission;
            AutomationHandler automation_handler =
                [handler, user_data](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
            {
                try
                {
                    const String arguments_json = AutomationJson::Write(AutomationValue(arguments));
                    const PluginAutomationCallResult call = handler(user_data, arguments_json.c_str());
                    if (!call._success)
                    {
                        const String code = call._error_code != nullptr ? call._error_code :
                            AutomationErrors::kCommandFailed;
                        const String message = call._error_message != nullptr ? call._error_message :
                            "plugin automation handler failed";
                        return AutomationResult::Fail(code, message);
                    }
                    if (call._data_json == nullptr)
                        return AutomationResult::Ok(AutomationValue{});
                    AutomationValue data;
                    if (!AutomationJson::Read(call._data_json, data))
                        return AutomationResult::Fail(AutomationErrors::kInternalError,
                                                      "plugin automation result is not valid JSON");
                    return AutomationResult::Ok(std::move(data));
                }
                catch (...)
                {
                    return AutomationResult::Fail(AutomationErrors::kInternalError,
                                                  "plugin automation bridge failed");
                }
            };

            try
            {
                const String method_name = desc._name;
                if (!_registry.Register(method_name, std::move(desc), std::move(automation_handler)))
                    return 0u;

                const u64 handle = _next_handle++;
                _entries.emplace(handle, Entry{owner_token, String(method)});
                LOG_INFO("[Plugin] Automation method registered: owner={} method={} handle={} permission={}",
                         owner_token, method, handle, AutomationPermissionToString(editor_permission));
                return handle;
            }
            catch (...)
            {
                return 0u;
            }
        }

        bool EditorPluginAutomationHost::UnregisterAutomationMethod(u64 owner_token, u64 registration) noexcept
        {
            try
            {
                const auto found = _entries.find(registration);
                if (found == _entries.end() || found->second._owner != owner_token)
                    return false;
                const String method = found->second._method;
                _entries.erase(found);
                _registry.Unregister(method);
                LOG_INFO("[Plugin] Automation method unregistered: owner={} method={} handle={}", owner_token, method,
                         registration);
                return true;
            }
            catch (...)
            {
                return false;
            }
        }

        u64 EditorPluginAutomationHost::AutomationRegistryRevision() const noexcept
        {
            return _registry.Revision();
        }

        void EditorPluginAutomationHost::UnregisterAll()
        {
            for (const auto &[handle, entry] : _entries)
                _registry.Unregister(entry._method);
            _entries.clear();
        }
    }// namespace Editor
}// namespace Ailu
