#include "Automation/AutomationConsoleBridge.h"

#include "Automation/AutomationJson.h"
#include "Automation/AutomationRegistry.h"
#include "Common/ConsoleCommandRegistry.h"

#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            String FormatSchema(const AutomationSchema &schema)
            {
                String result;
                for (const AutomationParamDesc &param : schema._params)
                {
                    if (!result.empty())
                        result += ' ';
                    result += param._required ? '<' : '[';
                    result += param._name;
                    result += ':';
                    result += AutomationValueTypeToString(param._type);
                    if (param._is_array)
                        result += "[]";
                    result += param._required ? '>' : ']';
                }
                return result;
            }

            bool ParseValue(const AutomationParamDesc &param, StringView text, AutomationValue &value, String &error)
            {
                if (!param._is_array &&
                    (param._type == EAutomationValueType::kString || param._type == EAutomationValueType::kGuid ||
                     param._type == EAutomationValueType::kEnum))
                {
                    value = AutomationValue(String(text));
                    return true;
                }
                if (!AutomationJson::Read(text, value))
                {
                    error = std::format("argument '{}' expects {} JSON", param._name, AutomationValueTypeToString(param._type));
                    return false;
                }
                return ValidateAutomationValue(param, value, error);
            }

            bool BuildArguments(const AutomationMethodDesc &method, const Vector<String> &tokens,
                                AutomationObject &arguments, String &error)
            {
                if (tokens.size() == 1u && !tokens[0].empty() && tokens[0].front() == '{')
                {
                    AutomationValue object_value;
                    if (!AutomationJson::Read(tokens[0], object_value) || !object_value.IsObject())
                    {
                        error = "single automation argument must be a JSON object";
                        return false;
                    }
                    arguments = object_value.AsObject();
                }
                else
                {
                    for (const String &token : tokens)
                    {
                        const size_t separator = token.find('=');
                        if (separator == String::npos || separator == 0u)
                        {
                            error = "automation arguments must use name=value or one JSON object";
                            return false;
                        }
                        const String name = token.substr(0u, separator);
                        const AutomationParamDesc *param = method._input_schema.Find(name);
                        if (param == nullptr)
                        {
                            error = std::format("unknown argument '{}'", name);
                            return false;
                        }
                        if (arguments.contains(name))
                        {
                            error = std::format("argument '{}' was specified more than once", name);
                            return false;
                        }
                        AutomationValue value;
                        if (!ParseValue(*param, StringView(token).substr(separator + 1u), value, error))
                            return false;
                        arguments.emplace(name, std::move(value));
                    }
                }

                for (const auto &[name, value] : arguments)
                {
                    const AutomationParamDesc *param = method._input_schema.Find(name);
                    if (param == nullptr)
                    {
                        error = std::format("unknown argument '{}'", name);
                        return false;
                    }
                    if (!ValidateAutomationValue(*param, value, error))
                        return false;
                }
                for (const AutomationParamDesc &param : method._input_schema._params)
                {
                    if (param._required && !arguments.contains(param._name))
                    {
                        error = std::format("missing required argument '{}'", param._name);
                        return false;
                    }
                }
                return true;
            }

            ConsoleCommandResult ExecuteAutomationCommand(EditorAutomationRegistry &registry,
                                                           const AutomationMethodDesc &method,
                                                           const Vector<String> &tokens)
            {
                AutomationObject arguments;
                String error;
                if (!BuildArguments(method, tokens, arguments, error))
                    return {false, std::move(error), false, false};

                // A local interactive console is a trusted host surface and may
                // execute every declared effect. Remote callers never use this path.
                const AutomationPermissionSet policy = AutomationPermissionSet::All();
                AutomationRequestContext request;
                request._caller = "terminal";
                request._interactive = true;
                EditorAutomationContext context;
                context._request = &request;
                context._policy = &policy;
                context._registry = &registry;
                const AutomationResult result = registry.Invoke(method._name, context, arguments);
                if (!result._success)
                    return {false, std::format("[{}] {}", result._error._code, result._error._message), false, false};
                return {true, AutomationJson::Write(result._data), false, false};
            }
        }// namespace

        u32 RegisterAutomationConsoleCommands(ConsoleCommandRegistry &console_registry,
                                              EditorAutomationRegistry &automation_registry)
        {
            u32 registered_count = 0u;
            automation_registry.ForEachMethod([&](const AutomationMethodDesc &method)
            {
                ConsoleCommandDesc command;
                command._name = method._name;
                command._help = std::format("{} [permission={}, v{}]{}; use name=value, complex values as JSON",
                                             method._description, AutomationPermissionToString(method._permission),
                                             method._version,
                                             FormatSchema(method._input_schema).empty()
                                                 ? String{}
                                                 : " args: " + FormatSchema(method._input_schema));
                command._max_argument_count = ConsoleCommandParser::kMaxArguments;
                command._is_variadic = true;
                command._requires_main_thread = true;
                command._execute = [&automation_registry, method](const Vector<String> &tokens,
                                                                   const ConsoleCommandContext &)
                {
                    return ExecuteAutomationCommand(automation_registry, method, tokens);
                };
                if (console_registry.RegisterCommand(std::move(command)))
                    ++registered_count;
            });
            return registered_count;
        }
    }// namespace Editor
}// namespace Ailu
