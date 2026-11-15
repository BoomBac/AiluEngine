#include "Framework/Plugin/PluginApi.h"

#include <cstdlib>
#include <new>

namespace Ailu
{
    static const PluginDescriptor s_descriptor{
        "com.ailu.agent.probe", "Ailu Agent Probe Plugin", "0.1.0", EPluginType::kEditor};

    class AgentProbePlugin final : public IPlugin
    {
    public:
        bool OnLoad(const PluginContext &context) noexcept override
        {
            if (_host || context._api_version != kPluginApiVersion || context._host == nullptr ||
                !context._host->IsMainThread())
                return false;
            _host = context._host;
            _automation = dynamic_cast<IPluginAutomationHost *>(context._host);
            if (_automation == nullptr)
            {
                _host->LogError("AgentProbePlugin: automation side interface unavailable");
                return false;
            }
            // M1 demo: one read-only method; the plugin owns the callback code and
            // the host removes it before this DLL is unloaded.
            _registration = _automation->RegisterAutomationMethod(
                "agent_probe.echo", "Echo the input JSON object (M1 plugin automation probe).",
                EPluginAutomationPermission::kReadOnly, &Echo, this);
            if (_registration == 0u)
            {
                _host->LogError("AgentProbePlugin: automation registration failed");
                return false;
            }
            // Failure-path fixture: registration must be rolled back if OnLoad fails.
            if (std::getenv("AILU_AGENT_PROBE_FAIL_ON_LOAD") != nullptr)
                return false;
            _host->LogInfo("AgentProbePlugin.OnLoad");
            return true;
        }

        void OnUnload() noexcept override
        {
            // The host registration scope removes the method before OnUnload.
            _registration = 0u;
            _automation = nullptr;
            if (_host != nullptr)
                _host->LogInfo("AgentProbePlugin.OnUnload");
        }

        void Tick(f32) noexcept override
        {
        }

    private:
        static PluginAutomationCallResult AILU_PLUGIN_CALL Echo(void *user_data, const char *arguments_json) noexcept
        {
            (void) user_data;
            PluginAutomationCallResult result;
            if (arguments_json == nullptr)
                return result;
            result._success = true;
            result._data_json = arguments_json;
            return result;
        }

        IPluginHost *_host = nullptr;
        IPluginAutomationHost *_automation = nullptr;
        u64 _registration = 0u;
    };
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
    return new (std::nothrow) Ailu::AgentProbePlugin;
}
AILU_PLUGIN_EXPORT void AILU_PLUGIN_CALL AiluPluginDestroy(Ailu::IPlugin *plugin) noexcept
{
    delete plugin;
}
