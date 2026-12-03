#include "AiluAgentPlugin.h"

#include <cstdlib>
#include <new>

namespace Ailu
{
    namespace
    {
        const PluginDescriptor s_descriptor{
            "com.ailu.agent", "Ailu Agent", "0.1.0", EPluginType::kEditor};
    }

    bool AiluAgentPlugin::OnLoad(const PluginContext &context) noexcept
    {
        if (_host != nullptr || context._api_version != kPluginApiVersion || context._host == nullptr ||
            !context._host->IsMainThread())
            return false;
        _host = context._host;
        _automation = dynamic_cast<IPluginAutomationHost *>(context._host);
        if (_automation == nullptr)
        {
            _host->LogError("AiluAgentPlugin: automation side interface unavailable");
            _host = nullptr;
            return false;
        }

        const auto register_method = [this](const char *name, const char *description, EPluginAutomationPermission permission,
                                             PluginAutomationHandler handler) -> bool
        {
            const u64 registration = _automation->RegisterAutomationMethod(name, description, permission, handler, this);
            if (registration == 0u)
                return false;
            _registrations.push_back(registration);
            return true;
        };

        if (!register_method("agent.session.begin", "Begin an optional Ailu agent session.", EPluginAutomationPermission::kSafeWrite,
                             &HandleBegin) ||
            !register_method("agent.session.plan", "Submit a bounded plan for user approval.", EPluginAutomationPermission::kSafeWrite,
                             &HandlePlan) ||
            !register_method("agent.session.state", "Read bounded agent session state and results.", EPluginAutomationPermission::kReadOnly,
                             &HandleState) ||
            !register_method("agent.session.complete", "Record execution results for a session (state only).",
                             EPluginAutomationPermission::kSafeWrite, &HandleComplete) ||
            !register_method("agent.session.reject", "Reject a pending plan without executing it.", EPluginAutomationPermission::kSafeWrite,
                             &HandleReject) ||
            !register_method("agent.session.cancel", "Cancel an agent session without executing it.", EPluginAutomationPermission::kSafeWrite,
                             &HandleCancel))
        {
            _host->LogError("AiluAgentPlugin: automation registration failed");
            _registrations.clear();
            _automation = nullptr;
            _host = nullptr;
            return false;
        }

        // Failure-path fixture for M5: registration rollback must remove methods
        // before the host destroys the instance.
#if defined(_DEBUG)
        if (std::getenv("AILU_AGENT_PLUGIN_FAIL_ON_LOAD") != nullptr)
            return false;
#endif

        _host->LogInfo("AiluAgentPlugin loaded");
        return true;
    }

    void AiluAgentPlugin::OnUnload() noexcept
    {
        // The host registration scope removes methods before OnUnload; do not
        // touch the store after this point if a future host keeps it alive.
        _registrations.clear();
        _store.Clear();
        _automation = nullptr;
        if (_host != nullptr)
            _host->LogInfo("AiluAgentPlugin unloaded");
        _host = nullptr;
    }

    void AiluAgentPlugin::Tick(f32 delta_time) noexcept
    {
        (void) delta_time;
    }

    template<typename Callable>
    PluginAutomationCallResult AiluAgentPlugin::Invoke(Callable callable, const char *arguments_json) noexcept
    {
        try
        {
            rapidjson::Document arguments;
            arguments.Parse(arguments_json == nullptr ? "{}" : arguments_json);
            if (arguments.HasParseError() || !arguments.IsObject())
                return Fail("invalid_arguments", "arguments must be a JSON object");
            _response.clear();
            _error_message.clear();
            _error_code.clear();
            std::string error;
            if (!callable(arguments, _response, error))
                return Fail("agent_session_failed", error);
            PluginAutomationCallResult result;
            result._success = true;
            result._data_json = _response.c_str();
            return result;
        }
        catch (...)
        {
            return Fail("agent_session_failed", "agent session operation threw");
        }
    }

    PluginAutomationCallResult AiluAgentPlugin::Fail(const char *code, const std::string &message) noexcept
    {
        _error_code = code != nullptr ? code : "agent_session_failed";
        _error_message = message;
        PluginAutomationCallResult result;
        result._success = false;
        result._error_code = _error_code.c_str();
        result._error_message = _error_message.c_str();
        return result;
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandleBegin(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.Begin(args, out, error); },
                              arguments_json);
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandlePlan(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.SetPlan(args, out, error); },
                              arguments_json);
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandleState(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.State(args, out, error); },
                              arguments_json);
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandleComplete(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.Complete(args, out, error); },
                              arguments_json);
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandleReject(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.Cancel(args, out, error); },
                              arguments_json);
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL AiluAgentPlugin::HandleCancel(void *user_data, const char *arguments_json) noexcept
    {
        auto *plugin = static_cast<AiluAgentPlugin *>(user_data);
        if (plugin == nullptr)
            return PluginAutomationCallResult{};
        return plugin->Invoke([plugin](const rapidjson::Value &args, std::string &out, std::string &error)
                              { return plugin->_store.Cancel(args, out, error); },
                              arguments_json);
    }
}// namespace Ailu

AILU_PLUGIN_EXPORT Ailu::u32 AILU_PLUGIN_CALL AiluPluginGetApiVersion() noexcept
{
    return Ailu::kPluginApiVersion;
}
AILU_PLUGIN_EXPORT const Ailu::PluginDescriptor *AILU_PLUGIN_CALL AiluPluginGetDescriptor() noexcept
{
    return &Ailu::s_descriptor;
}
AILU_PLUGIN_EXPORT Ailu::IPlugin *AILU_PLUGIN_CALL AiluPluginCreate() noexcept
{
    return new (std::nothrow) Ailu::AiluAgentPlugin;
}
AILU_PLUGIN_EXPORT void AILU_PLUGIN_CALL AiluPluginDestroy(Ailu::IPlugin *plugin) noexcept
{
    delete plugin;
}
