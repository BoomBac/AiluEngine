#include "AgentSessionStore.h"

#include "stringbuffer.h"
#include "writer.h"

#include <algorithm>

namespace Ailu::Agent
{
    namespace
    {
        constexpr size_t kMaxSessions = 8u;
        constexpr size_t kMaxSteps = 32u;
        constexpr size_t kMaxResults = 32u;
        constexpr size_t kMaxFieldLength = 1024u;
        constexpr size_t kMaxAgentName = 128u;

        const char *StateName(EAgentSessionState state)
        {
            switch (state)
            {
                case EAgentSessionState::kIdle: return "idle";
                case EAgentSessionState::kRunning: return "running";
                case EAgentSessionState::kNeedsApproval: return "needs_approval";
                case EAgentSessionState::kCompleted: return "completed";
                case EAgentSessionState::kFailed: return "failed";
                case EAgentSessionState::kCancelled: return "cancelled";
            }
            return "failed";
        }

        bool ReadString(const rapidjson::Value &object, const char *key, bool required, size_t max_length,
                        std::string &out, std::string &error)
        {
            const auto it = object.FindMember(key);
            if (it == object.MemberEnd())
            {
                if (required)
                    error = std::string("'") + key + "' is required";
                return !required;
            }
            if (!it->value.IsString())
            {
                error = std::string("'") + key + "' must be a string";
                return false;
            }
            out.assign(it->value.GetString(), it->value.GetStringLength());
            if (out.size() > max_length)
            {
                error = std::string("'") + key + "' exceeds the length limit";
                return false;
            }
            return true;
        }

        std::string Serialize(const rapidjson::Document &document)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            document.Accept(writer);
            return std::string(buffer.GetString(), buffer.GetSize());
        }
    }// namespace

    void AgentSessionStore::Clear()
    {
        _sessions.clear();
        _next_id = 1u;
        _revision = 0u;
    }

    AgentSession *AgentSessionStore::Find(const std::string &session_id)
    {
        for (auto &session : _sessions)
            if (session != nullptr && session->_id == session_id)
                return session.get();
        return nullptr;
    }

    const AgentSession *AgentSessionStore::Find(const std::string &session_id) const
    {
        for (const auto &session : _sessions)
            if (session != nullptr && session->_id == session_id)
                return session.get();
        return nullptr;
    }

    bool AgentSessionStore::PruneCompletedSession(std::string &error)
    {
        for (auto it = _sessions.begin(); it != _sessions.end(); ++it)
        {
            if ((*it)->_state == EAgentSessionState::kCompleted ||
                (*it)->_state == EAgentSessionState::kFailed ||
                (*it)->_state == EAgentSessionState::kCancelled)
            {
                _sessions.erase(it);
                return true;
            }
        }
        error = "agent session limit reached; cancel or complete an existing session";
        return false;
    }

    void AgentSessionStore::WriteSession(const AgentSession &session, rapidjson::Value &out,
                                         rapidjson::Document::AllocatorType &allocator) const
    {
        out.SetObject();
        out.AddMember("session_id", rapidjson::Value(session._id.c_str(), allocator), allocator);
        out.AddMember("state", rapidjson::Value(StateName(session._state), allocator), allocator);
        out.AddMember("request", rapidjson::Value(session._request.c_str(), allocator), allocator);
        out.AddMember("agent", rapidjson::Value(session._agent.c_str(), allocator), allocator);
        out.AddMember("response", rapidjson::Value(session._response.c_str(), allocator), allocator);
        out.AddMember("revision", rapidjson::Value(session._revision), allocator);

        rapidjson::Value steps(rapidjson::kArrayType);
        for (size_t index = 0u; index < session._steps.size(); ++index)
        {
            rapidjson::Value step;
            step.CopyFrom(session._steps[index]._value, allocator);
            if (!step.IsObject())
                step.SetObject();
            step.AddMember("index", rapidjson::Value(static_cast<unsigned>(index)), allocator);
            steps.PushBack(step, allocator);
        }
        out.AddMember("steps", steps, allocator);

        rapidjson::Value results;
        if (session._results.IsArray())
            results.CopyFrom(session._results, allocator);
        else
            results.SetArray();
        out.AddMember("results", results, allocator);
    }

    bool AgentSessionStore::Begin(const rapidjson::Value &arguments, std::string &out, std::string &error)
    {
        if (!arguments.IsObject())
        {
            error = "arguments must be an object";
            return false;
        }
        if (_sessions.size() >= kMaxSessions && !PruneCompletedSession(error))
            return false;

        auto session = std::make_unique<AgentSession>();
        if (!ReadString(arguments, "request", true, kMaxFieldLength, session->_request, error))
            return false;
        if (!ReadString(arguments, "agent", false, kMaxAgentName, session->_agent, error))
            return false;
        session->_id = "agent_" + std::to_string(_next_id++);
        session->_state = EAgentSessionState::kIdle;
        session->_revision = ++_revision;

        rapidjson::Document response;
        response.SetObject();
        auto &allocator = response.GetAllocator();
        WriteSession(*session, response, allocator);
        out = Serialize(response);
        _sessions.emplace_back(std::move(session));
        return true;
    }

    bool AgentSessionStore::SetPlan(const rapidjson::Value &arguments, std::string &out, std::string &error)
    {
        if (!arguments.IsObject())
        {
            error = "arguments must be an object";
            return false;
        }
        std::string session_id;
        if (!ReadString(arguments, "session_id", true, 128u, session_id, error))
            return false;
        AgentSession *session = Find(session_id);
        if (session == nullptr)
        {
            error = "session not found";
            return false;
        }
        if (session->_state != EAgentSessionState::kIdle && session->_state != EAgentSessionState::kNeedsApproval)
        {
            error = "session is not accepting a plan";
            return false;
        }
        const auto steps_it = arguments.FindMember("steps");
        if (steps_it == arguments.MemberEnd() || !steps_it->value.IsArray() || steps_it->value.Empty() ||
            steps_it->value.Size() > kMaxSteps)
        {
            error = "steps must be a non-empty array with at most 32 entries";
            return false;
        }

        std::vector<AgentStep> steps;
        steps.reserve(steps_it->value.Size());
        for (const rapidjson::Value &step_value : steps_it->value.GetArray())
        {
            if (!step_value.IsObject())
            {
                error = "each step must be an object";
                return false;
            }
            AgentStep step;
            if (!ReadString(step_value, "operation", true, 128u, step._operation, error) ||
                !ReadString(step_value, "summary", false, 512u, step._summary, error))
                return false;
            step._value.CopyFrom(step_value, step._value.GetAllocator());
            steps.emplace_back(std::move(step));
        }

        session->_steps = std::move(steps);
        session->_results.SetNull();
        session->_response.clear();
        session->_state = EAgentSessionState::kNeedsApproval;
        session->_revision = ++_revision;

        rapidjson::Document response;
        response.SetObject();
        WriteSession(*session, response, response.GetAllocator());
        out = Serialize(response);
        return true;
    }

    bool AgentSessionStore::Complete(const rapidjson::Value &arguments, std::string &out, std::string &error)
    {
        if (!arguments.IsObject())
        {
            error = "arguments must be an object";
            return false;
        }
        std::string session_id;
        if (!ReadString(arguments, "session_id", true, 128u, session_id, error))
            return false;
        AgentSession *session = Find(session_id);
        if (session == nullptr)
        {
            error = "session not found";
            return false;
        }
        const auto success_it = arguments.FindMember("success");
        if (success_it == arguments.MemberEnd() || !success_it->value.IsBool())
        {
            error = "success is required";
            return false;
        }
        if (!ReadString(arguments, "response", false, kMaxFieldLength, session->_response, error))
            return false;
        if (const auto results_it = arguments.FindMember("results"); results_it != arguments.MemberEnd())
        {
            if (!results_it->value.IsArray() || results_it->value.Size() > kMaxResults)
            {
                error = "results must be an array with at most 32 entries";
                return false;
            }
            session->_results.CopyFrom(results_it->value, session->_results.GetAllocator());
        }
        else
        {
            session->_results.SetArray();
        }
        session->_state = success_it->value.GetBool() ? EAgentSessionState::kCompleted : EAgentSessionState::kFailed;
        session->_revision = ++_revision;

        rapidjson::Document response;
        response.SetObject();
        WriteSession(*session, response, response.GetAllocator());
        out = Serialize(response);
        return true;
    }

    bool AgentSessionStore::Cancel(const rapidjson::Value &arguments, std::string &out, std::string &error)
    {
        if (!arguments.IsObject())
        {
            error = "arguments must be an object";
            return false;
        }
        std::string session_id;
        if (!ReadString(arguments, "session_id", true, 128u, session_id, error))
            return false;
        AgentSession *session = Find(session_id);
        if (session == nullptr)
        {
            error = "session not found";
            return false;
        }
        if (!ReadString(arguments, "reason", false, kMaxFieldLength, session->_response, error))
            return false;
        session->_state = EAgentSessionState::kCancelled;
        session->_revision = ++_revision;

        rapidjson::Document response;
        response.SetObject();
        WriteSession(*session, response, response.GetAllocator());
        out = Serialize(response);
        return true;
    }

    bool AgentSessionStore::State(const rapidjson::Value &arguments, std::string &out, std::string &error) const
    {
        uint64_t since_revision = 0u;
        std::string session_id;
        if (arguments.IsObject())
        {
            if (const auto since_it = arguments.FindMember("since_revision"); since_it != arguments.MemberEnd())
            {
                if (!since_it->value.IsUint64())
                {
                    error = "since_revision must be an unsigned integer";
                    return false;
                }
                since_revision = since_it->value.GetUint64();
            }
            if (!ReadString(arguments, "session_id", false, 128u, session_id, error))
                return false;
        }
        else if (!arguments.IsNull())
        {
            error = "arguments must be an object";
            return false;
        }

        rapidjson::Document response;
        response.SetObject();
        auto &allocator = response.GetAllocator();
        response.AddMember("plugin", rapidjson::Value("com.ailu.agent", allocator), allocator);
        response.AddMember("revision", rapidjson::Value(_revision), allocator);

        rapidjson::Value sessions(rapidjson::kArrayType);
        for (const auto &session : _sessions)
        {
            if (session == nullptr)
                continue;
            if (!session_id.empty() && session->_id != session_id)
                continue;
            if (session_id.empty() && since_revision != 0u && session->_revision <= since_revision)
                continue;
            rapidjson::Value entry;
            WriteSession(*session, entry, allocator);
            sessions.PushBack(entry, allocator);
        }
        response.AddMember("sessions", sessions, allocator);
        out = Serialize(response);
        return true;
    }
}// namespace Ailu::Agent
