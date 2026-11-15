#pragma once
#ifndef __AILU_AGENT_PLUGIN_H__
#define __AILU_AGENT_PLUGIN_H__

#include "AgentSessionStore.h"
#include "Framework/Plugin/PluginApi.h"

#include <string>
#include <vector>

namespace Ailu
{
    // Optional editor plugin that owns the bounded agent session/task state.
    // The Editor owns the Agent dock UX; this plugin only exposes JSON methods
    // through the M1 automation side interface.
    class AiluAgentPlugin final : public IPlugin
    {
    public:
        bool OnLoad(const PluginContext &context) noexcept override;
        void OnUnload() noexcept override;
        void Tick(f32 delta_time) noexcept override;

    private:
        template<typename Callable>
        PluginAutomationCallResult Invoke(Callable callable, const char *arguments_json) noexcept;

        PluginAutomationCallResult Fail(const char *code, const std::string &message) noexcept;

        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleBegin(void *user_data, const char *arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandlePlan(void *user_data, const char *arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleState(void *user_data, const char *arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleComplete(void *user_data, const char *arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleReject(void *user_data, const char *arguments_json) noexcept;
        static PluginAutomationCallResult AILU_PLUGIN_CALL HandleCancel(void *user_data, const char *arguments_json) noexcept;

        IPluginHost *_host = nullptr;
        IPluginAutomationHost *_automation = nullptr;
        std::vector<u64> _registrations;
        Agent::AgentSessionStore _store;
        std::string _response;
        std::string _error_code;
        std::string _error_message;
    };
}// namespace Ailu

#endif// !__AILU_AGENT_PLUGIN_H__
