#include "Automation/AutomationService.h"
#include "Render/FrameResource.h"
#include "Render/GraphicsContext.h"
#include "UI/UIRenderer.h"

#include "Framework/Common/Log.h"

#include <format>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            AutomationValue SchemaParamToValue(const AutomationParamDesc &param)
            {
                AutomationObject entry;
                entry.emplace("name", AutomationValue(param._name));
                entry.emplace("description", AutomationValue(param._description));
                entry.emplace("type", AutomationValue(AutomationValueTypeToString(param._type)));
                entry.emplace("required", AutomationValue(param._required));
                entry.emplace("is_array", AutomationValue(param._is_array));
                if (param._strict)
                    entry.emplace("strict", AutomationValue(true));
                if (param._is_array)
                {
                    entry.emplace("min_items", AutomationValue(param._min_items));
                    if (param._max_items != 0u)
                        entry.emplace("max_items", AutomationValue(param._max_items));
                }
                if (!param._enum_values.empty())
                {
                    AutomationArray values;
                    for (const String &value : param._enum_values)
                        values.emplace_back(AutomationValue(value));
                    entry.emplace("enum_values", AutomationValue(std::move(values)));
                }
                if (param._has_range)
                {
                    entry.emplace("minimum", AutomationValue(param._minimum));
                    entry.emplace("maximum", AutomationValue(param._maximum));
                }
                if (!param._fields.empty())
                {
                    AutomationArray fields;
                    for (const AutomationParamDesc &field : param._fields)
                        fields.emplace_back(SchemaParamToValue(field));
                    entry.emplace("fields", AutomationValue(std::move(fields)));
                }
                return AutomationValue(std::move(entry));
            }

            AutomationValue SchemaToValue(const AutomationSchema &schema)
            {
                AutomationArray params;
                for (const AutomationParamDesc &param : schema._params)
                    params.emplace_back(SchemaParamToValue(param));
                return AutomationValue(std::move(params));
            }
        }// namespace

        void EditorAutomationService::Initialize()
        {
            if (_is_initialized)
                return;

            // Smoke-test method so the request/response loop is verifiable end to end.
            AutomationMethodDesc ping_desc;
            ping_desc._name = "automation.ping";
            ping_desc._description = "Echo the input arguments back as a smoke test.";
            ping_desc._permission = EAutomationPermission::kReadOnly;
            _registry.Register("automation.ping", std::move(ping_desc),
                               [](EditorAutomationContext &, const AutomationObject &arguments) -> AutomationResult
                               {
                                   AutomationObject result = arguments;
                                   result.emplace("pong", AutomationValue(true));
                                   return AutomationResult::Ok(AutomationValue(std::move(result)));
                               });

            // Introspection: feeds MCP tool-schema generation from one source of truth.
            AutomationMethodDesc list_desc;
            list_desc._name = "automation.list_methods";
            list_desc._description = "Return every registered automation method with its version, permission, run mode and schemas.";
            list_desc._permission = EAutomationPermission::kReadOnly;
            _registry.Register("automation.list_methods", std::move(list_desc),
                               [](EditorAutomationContext &context, const AutomationObject &) -> AutomationResult
                               {
                                   AutomationArray methods;
                                   if (context._registry != nullptr)
                                   {
                                       context._registry->ForEachMethod([&methods](const AutomationMethodDesc &method)
                                       {
                                           AutomationObject entry;
                                           entry.emplace("name", AutomationValue(method._name));
                                           entry.emplace("description", AutomationValue(method._description));
                                           entry.emplace("version", AutomationValue(method._version));
                                           entry.emplace("permission", AutomationValue(AutomationPermissionToString(method._permission)));
                                           entry.emplace("run_mode", AutomationValue(AutomationRunModeToString(method._run_mode)));
                                   entry.emplace("requires_frontend_upload", AutomationValue(method._requires_frontend_upload));
                                           entry.emplace("input_schema", SchemaToValue(method._input_schema));
                                           entry.emplace("strict_input", AutomationValue(method._strict_input));
                                           if (!method._output_schema._params.empty())
                                               entry.emplace("output_schema", SchemaToValue(method._output_schema));
                                           methods.emplace_back(AutomationValue(std::move(entry)));
                                       });
                                   }
                                   AutomationObject result;
                                   result.emplace("schema_version", AutomationValue(kAutomationSchemaVersion));
                                   result.emplace("registry_revision", AutomationValue(context._registry != nullptr
                                       ? context._registry->Revision() : 0u));
                                   result.emplace("methods", AutomationValue(std::move(methods)));
                                   return AutomationResult::Ok(AutomationValue(std::move(result)));
                               });

            _is_initialized = true;
            _is_shutting_down = false;
        }

        void EditorAutomationService::Finalize()
        {
            _is_shutting_down.store(true);
            // Fail any request still in flight so no caller waits forever.
            PendingAutomationRequest pending;
            u32 discarded = 0u;
            while (_pending_requests.TryPop(pending) || _frontend_requests.TryPop(pending))
            {
                ++discarded;
                if (pending._promise)
                {
                    pending._promise->set_value(AutomationResult::Fail(AutomationErrors::kEditorShuttingDown,
                                                                       "editor automation service is shutting down"));
                }
            }
            if (discarded != 0u)
                LOG_INFO("[Automation] discarded {} pending request(s) during shutdown", discarded);
            _is_initialized.store(false);
        }

        void EditorAutomationService::Tick()
        {
            if (!_is_initialized.load())
                return;
            DrainRequests();
        }

        void EditorAutomationService::TickFrontend()
        {
            if (_is_initialized.load() && Render::FrameResourceManager::IsFrontendUploadPhaseOpen())
                DrainRequests(true);
        }

        std::future<AutomationResult> EditorAutomationService::Submit(AutomationRequest request, AutomationPermissionSet policy)
        {
            auto promise = std::make_shared<std::promise<AutomationResult>>();
            std::future<AutomationResult> future = promise->get_future();
            if (!IsReady())
            {
                promise->set_value(AutomationResult::Fail(AutomationErrors::kEditorNotReady,
                                                          "editor automation service is not ready"));
                return future;
            }
            _pending_requests.Push(PendingAutomationRequest{std::move(request), std::move(policy), std::move(promise)});
            return future;
        }

        void EditorAutomationService::DrainRequests(bool frontend)
        {
            u32 processed = 0u;
            PendingAutomationRequest pending;
            auto &queue = frontend ? _frontend_requests : _pending_requests;
            while (processed < _max_requests_per_tick && queue.TryPop(pending))
            {
                const auto *method = _registry.Find(pending._request._method);
                if (!frontend && method != nullptr && method->_requires_frontend_upload && Render::g_pGfxContext != nullptr && UI::UIRenderer::Get() != nullptr)
                {
                    _frontend_requests.Push(std::move(pending));
                    ++processed;
                    continue;
                }
                if (pending._promise)
                {
                    AutomationResult result;
                    try
                    {
                        result = Execute(pending._request, pending._policy);
                    }
                    catch (const std::exception &error)
                    {
                        result = AutomationResult::Fail(AutomationErrors::kInternalError,
                                                        std::format("automation handler threw: {}", error.what()));
                    }
                    catch (...)
                    {
                        result = AutomationResult::Fail(AutomationErrors::kInternalError,
                                                        "automation handler threw an unknown exception");
                    }
                    pending._promise->set_value(std::move(result));
                }
                ++processed;
            }
        }

        AutomationResult EditorAutomationService::Execute(const AutomationRequest &request, const AutomationPermissionSet &policy)
        {
            if (!_is_initialized.load())
            {
                return AutomationResult::Fail(AutomationErrors::kEditorNotReady,
                                              "editor automation service is not initialized");
            }
            if (_is_shutting_down.load())
            {
                return AutomationResult::Fail(AutomationErrors::kEditorShuttingDown,
                                              "editor automation service is shutting down");
            }

            EditorAutomationContext context;
            context._request = &request._context;
            context._policy = &policy;
            context._registry = &_registry;
            AutomationResult result = _registry.Invoke(request._method, context, request._arguments);
            if (!result._success && result._error._code == AutomationErrors::kPermissionDenied)
            {
                LOG_WARNING("[Automation] permission denied: request={}, method={}, caller={}, grant=0x{:x}",
                            request._request_id, request._method, request._context._caller, policy.Mask());
            }
            return result;
        }
    }// namespace Editor
}// namespace Ailu
