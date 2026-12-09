#include "Automation/AutomationRegistry.h"

#include "Render/FrameResource.h"
#include "Framework/Common/Application.h"
#include <format>

namespace Ailu
{
    namespace Editor
    {
        bool EditorAutomationRegistry::Register(String method, AutomationMethodDesc desc, AutomationHandler handler)
        {
            if (method.empty() || handler == nullptr)
                return false;
            auto [it, inserted] = _methods.try_emplace(std::move(method), MethodEntry{std::move(desc), std::move(handler)});
            if (inserted)
                ++_revision;
            return inserted;
        }

        bool EditorAutomationRegistry::Unregister(StringView method)
        {
            const bool removed = _methods.erase(String(method)) != 0u;
            if (removed)
                ++_revision;
            return removed;
        }

        const AutomationMethodDesc *EditorAutomationRegistry::Find(StringView method) const
        {
            const auto it = _methods.find(String(method));
            return it != _methods.end() ? &it->second._desc : nullptr;
        }

        bool EditorAutomationRegistry::Contains(StringView method) const
        {
            return _methods.contains(String(method));
        }

        AutomationResult EditorAutomationRegistry::Invoke(StringView method, EditorAutomationContext &context, const AutomationObject &arguments) const
        {
            const auto it = _methods.find(String(method));
            if (it == _methods.end())
            {
                return AutomationResult::Fail(AutomationErrors::kActionNotFound,
                                              std::format("automation method '{}' is not registered", method));
            }

            const AutomationMethodDesc &desc = it->second._desc;
            const AutomationPermissionSet policy = context._policy != nullptr
                                                       ? *context._policy
                                                       : AutomationPermissionSet::ReadOnly();
            if (!policy.Allows(desc._permission))
            {
                AutomationError error = AutomationError::Make(
                    AutomationErrors::kPermissionDenied,
                    std::format("automation method '{}' requires '{}' permission", desc._name,
                                AutomationPermissionToString(desc._permission)));
                error._details.emplace("method", AutomationValue(desc._name));
                error._details.emplace("required_permission",
                                       AutomationValue(AutomationPermissionToString(desc._permission)));
                if (context._request != nullptr && !context._request->_caller.empty())
                    error._details.emplace("caller", AutomationValue(context._request->_caller));
                return AutomationResult::Fail(std::move(error));
            }

            if (desc._strict_input)
            {
                for (const auto &[key, value] : arguments)
                {
                    (void)value;
                    if (!desc._input_schema.Find(key))
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "unknown argument: " + key);
                }
            }

            for (const AutomationParamDesc &param : desc._input_schema._params)
            {
                const auto argument = arguments.find(param._name);
                if (argument == arguments.end())
                {
                    if (param._required)
                    {
                        AutomationError error = AutomationError::Make(
                            AutomationErrors::kInvalidArgument,
                            std::format("missing required argument '{}'", param._name));
                        error._details.emplace("argument", AutomationValue(param._name));
                        return AutomationResult::Fail(std::move(error));
                    }
                    continue;
                }
                String validation_error;
                if (!ValidateAutomationValue(param, argument->second, validation_error))
                {
                    AutomationError error = AutomationError::Make(AutomationErrors::kInvalidArgument,
                                                                  std::move(validation_error));
                    error._details.emplace("argument", AutomationValue(param._name));
                    return AutomationResult::Fail(std::move(error));
                }
            }

            if (desc._requires_frontend_upload && (!Application::IsMainThread() || !Render::FrameResourceManager::IsFrontendUploadPhaseOpen()))
                return AutomationResult::Fail("frontend_upload_phase_required", "method must execute during frontend upload");
            return it->second._handler(context, arguments);
        }

        void EditorAutomationRegistry::ForEachMethod(const MethodVisitor &visitor) const
        {
            if (visitor == nullptr)
                return;
            for (const auto &[name, entry] : _methods)
            {
                (void) name;
                visitor(entry._desc);
            }
        }
    }// namespace Editor
}// namespace Ailu
