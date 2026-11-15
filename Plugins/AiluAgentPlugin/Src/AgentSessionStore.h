#pragma once
#ifndef __AILU_AGENT_SESSION_STORE_H__
#define __AILU_AGENT_SESSION_STORE_H__

#include "document.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Ailu::Agent
{
    enum class EAgentSessionState : uint8_t
    {
        kIdle,
        kRunning,
        kNeedsApproval,
        kCompleted,
        kFailed,
        kCancelled,
    };

    struct AgentStep
    {
        rapidjson::Document _value;
        std::string _operation;
        std::string _summary;
    };

    struct AgentSession
    {
        std::string _id;
        std::string _request;
        std::string _agent;
        std::string _response;
        EAgentSessionState _state = EAgentSessionState::kIdle;
        uint64_t _revision = 1u;
        std::vector<AgentStep> _steps;
        rapidjson::Document _results;
    };

    // Bounded in-memory session/task state owned by the optional agent plugin.
    // No Editor or Engine scene state is referenced; all payloads are JSON.
    class AgentSessionStore final
    {
    public:
        bool Begin(const rapidjson::Value &arguments, std::string &out, std::string &error);
        bool SetPlan(const rapidjson::Value &arguments, std::string &out, std::string &error);
        bool Complete(const rapidjson::Value &arguments, std::string &out, std::string &error);
        bool Cancel(const rapidjson::Value &arguments, std::string &out, std::string &error);
        bool State(const rapidjson::Value &arguments, std::string &out, std::string &error) const;

        uint64_t Revision() const { return _revision; }
        void Clear();

    private:
        AgentSession *Find(const std::string &session_id);
        const AgentSession *Find(const std::string &session_id) const;
        bool PruneCompletedSession(std::string &error);
        void WriteSession(const AgentSession &session, rapidjson::Value &out,
                          rapidjson::Document::AllocatorType &allocator) const;

        std::vector<std::unique_ptr<AgentSession>> _sessions;
        uint64_t _next_id = 1u;
        uint64_t _revision = 0u;
    };
}// namespace Ailu::Agent

#endif// !__AILU_AGENT_SESSION_STORE_H__
