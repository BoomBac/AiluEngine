#include "Framework/Common/LogAppender.h"
#include "Automation/PluginAutomationHost.h"
#include "Framework/Common/Log.h"
#include "Framework/Plugin/PluginManager.h"

#include <Windows.h>

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;

namespace
{
    void Require(bool condition, const char* message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    class LifecycleAppender final : public IAppender
    {
    public:
        void Print(const LogMessage& message) override
        {
            if (message._message == "[Plugin] AgentProbePlugin.OnLoad")
                ++_load_count;
            if (message._message == "[Plugin] AgentProbePlugin.OnUnload")
            {
                if (_registry != nullptr && _registry->Contains("agent_probe.echo"))
                    _clean_before_unload = false;
                ++_unload_count;
            }
        }

        Editor::EditorAutomationRegistry* _registry = nullptr;
        u32 _load_count = 0u;
        u32 _unload_count = 0u;
        bool _clean_before_unload = true;
    };

    AutomationResult InvokeEcho(Editor::EditorAutomationRegistry& registry, const char* message)
    {
        AutomationObject arguments;
        arguments.emplace("message", AutomationValue(message));
        AutomationRequestContext request;
        request._caller = "plugin-automation-smoke";
        const Editor::AutomationPermissionSet policy = Editor::AutomationPermissionSet::All();
        Editor::EditorAutomationContext context;
        context._request = &request;
        context._policy = &policy;
        context._registry = &registry;
        return registry.Invoke("agent_probe.echo", context, arguments);
    }

    u64 FindAutomationRecord(PluginManager& manager, PluginToken owner)
    {
        for (const PluginRegistrationRecord& record : manager.Registrations(owner))
        {
            if (record._type == EPluginRegistrationType::kAutomationMethod &&
                record._name == "agent_probe.echo" && record._service_handle != 0u)
                return record._service_handle;
        }
        return 0u;
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL DummyHandler(void*, const char*) noexcept
    {
        return {};
    }
}

int main()
{
    LogMgr::Init();
    LogMgr::Get().AddAppender(new ConsoleAppender);
    auto* appender = new LifecycleAppender;
    LogMgr::Get().AddAppender(appender);
    int result = 0;
    try
    {
        wchar_t executable_path[32768]{};
        Require(GetModuleFileNameW(nullptr, executable_path, 32768) != 0, "Executable path");
        const auto plugin_path = std::filesystem::path(executable_path).parent_path() /
            L"Plugins/AgentProbePlugin/AiluPluginAgentProbe.dll";
        Require(std::filesystem::is_regular_file(plugin_path), "Agent probe plugin exists");

        Editor::EditorAutomationRegistry registry;
        Editor::EditorPluginAutomationHost automation_host(registry);
        PluginManager manager;
        Require(manager.Initialize(), "Manager initialize");
        manager.SetAutomationService(&automation_host);
        appender->_registry = &registry;

        const u64 revision_before = registry.Revision();
        Require(manager.LoadPlugin(plugin_path.wstring()), "Load plugin");
        const PluginToken owner = manager.GetPluginToken("com.ailu.agent.probe");
        Require(owner._value != 0u, "Owner token");
        Require(registry.Contains("agent_probe.echo"), "Method registered");
        Require(registry.Revision() > revision_before, "Registry revision advanced on register");
        const u64 service_handle = FindAutomationRecord(manager, owner);
        Require(service_handle != 0u, "Automation registration metadata");
        Require(automation_host.RegisterAutomationMethod(owner._value, "agent_probe.echo", "duplicate",
                    EPluginAutomationPermission::kReadOnly, &DummyHandler, nullptr) == 0u,
                "Duplicate plugin method rejected");
        Require(!automation_host.UnregisterAutomationMethod(owner._value + 1u, service_handle) &&
                registry.Contains("agent_probe.echo"), "Foreign owner cannot unregister automation method");
        Require(!manager.RegisterHostRecord(owner, "")._value, "Empty host record still rejected");

        const AutomationResult echo = InvokeEcho(registry, "hello");
        Require(echo._success && echo._data.AsObject().at("message").AsString() == "hello", "Plugin echo result");
        const u64 revision_loaded = registry.Revision();
        Require(manager.UnloadPlugin("com.ailu.agent.probe"), "Unload plugin");
        Require(!registry.Contains("agent_probe.echo") && registry.Revision() > revision_loaded,
            "Method removed and revision advanced on unregister");
        Require(GetModuleHandleW(plugin_path.c_str()) == nullptr, "Module absent after unload");
        const AutomationResult missing = InvokeEcho(registry, "after-unload");
        Require(!missing._success && missing._error._code == Editor::AutomationErrors::kActionNotFound,
            "Unloaded method returns action_not_found");

        constexpr u32 kRepeatCount = 100u;
        for (u32 iteration = 0u; iteration < kRepeatCount; ++iteration)
        {
            Require(manager.LoadPlugin(plugin_path.wstring()), "Repeated load");
            const PluginToken reloaded_owner = manager.GetPluginToken("com.ailu.agent.probe");
            Require(reloaded_owner._value != 0u && registry.Contains("agent_probe.echo"), "Reloaded method");
            Require(InvokeEcho(registry, "repeat")._success, "Repeated invoke");
            Require(manager.UnloadPlugin("com.ailu.agent.probe"), "Repeated unload");
            Require(!registry.Contains("agent_probe.echo"), "Method absent after repeated unload");
            Require(GetModuleHandleW(plugin_path.c_str()) == nullptr, "Module absent after repeated unload");
        }

        _putenv_s("AILU_AGENT_PROBE_FAIL_ON_LOAD", "1");
        const bool failed_on_load = manager.LoadPlugin(plugin_path.wstring());
        _putenv_s("AILU_AGENT_PROBE_FAIL_ON_LOAD", "");
        Require(!failed_on_load && !registry.Contains("agent_probe.echo"), "Failed OnLoad rolls registration back");
        Require(GetModuleHandleW(plugin_path.c_str()) == nullptr, "Failed OnLoad module absent");

        Require(appender->_load_count == kRepeatCount + 1u, "Plugin OnLoad log count");
        Require(appender->_unload_count == kRepeatCount + 2u, "Plugin OnUnload log count");
        Require(appender->_clean_before_unload, "Automation method removed before OnUnload");
        manager.Shutdown();
        Require(!registry.Contains("agent_probe.echo"), "Shutdown cleanup");
        appender->_registry = nullptr;
        std::cout << "M1 PluginAutomation: PASS (side interface, echo, scope cleanup, failed OnLoad, 100 cycles)\n";
    }
    catch (const std::exception& error)
    {
        appender->_registry = nullptr;
        std::cerr << "M1 PluginAutomation: FAIL: " << error.what() << '\n';
        result = 1;
    }
    LogMgr::Shutdown();
    return result;
}
