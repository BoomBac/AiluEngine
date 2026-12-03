#include "Automation/AutomationSession.h"

#include "Automation/AutomationJson.h"

#include <fstream>
#include <sstream>

namespace Ailu
{
    namespace Editor
    {
        std::filesystem::path AutomationSession::SessionFilePath(const std::filesystem::path &project_root)
        {
            return project_root / ".ailu" / "editor_session.json";
        }

        bool AutomationSession::Save(const std::filesystem::path &project_root, const AutomationSessionInfo &info)
        {
            AutomationValue component_identity;
            AutomationValue engine_identity;
            if ((!info._component_identity.empty() &&
                 (!AutomationJson::Read(info._component_identity, component_identity) || !component_identity.IsObject())) ||
                (!info._engine_identity.empty() && (!AutomationJson::Read(info._engine_identity, engine_identity) || !engine_identity.IsObject())))
                return false;
            std::error_code ec;
            std::filesystem::create_directories(project_root / ".ailu", ec);
            if (ec)
                return false;

            AutomationObject record{{"pid", AutomationValue(static_cast<u64>(info._pid))},
                                    {"session_id", AutomationValue(info._session_id)}, {"pipe_name", AutomationValue(info._pipe_name)},
                                    {"project_path", AutomationValue(info._project_path)}, {"editor_version", AutomationValue(info._editor_version)}};
            if (!component_identity.IsNull()) record.emplace("componentIdentity", std::move(component_identity));
            if (!engine_identity.IsNull()) record.emplace("engineIdentity", std::move(engine_identity));

            std::ofstream file(SessionFilePath(project_root), std::ios::trunc);
            if (!file)
                return false;
            file << AutomationJson::Write(AutomationValue(std::move(record))) << '\n';
            file.flush();
            return file.good();
        }

        bool AutomationSession::Load(const std::filesystem::path &project_root, AutomationSessionInfo &out)
        {
            const std::filesystem::path path = SessionFilePath(project_root);
            std::ifstream file(path);
            if (!file)
                return false;
            std::ostringstream ss;
            ss << file.rdbuf();

            AutomationValue root;
            if (!AutomationJson::Read(ss.str(), root) || !root.IsObject())
                return false;
            const AutomationObject &object = root.AsObject();
            const auto pid = object.find("pid");
            out._pid = pid != object.end() ? static_cast<u32>(pid->second.AsUInt()) : 0u;
            const auto session_id = object.find("session_id");
            out._session_id = session_id != object.end() ? session_id->second.AsString() : String{};
            const auto pipe_name = object.find("pipe_name");
            out._pipe_name = pipe_name != object.end() ? pipe_name->second.AsString() : String{};
            const auto project_path = object.find("project_path");
            out._project_path = project_path != object.end() ? project_path->second.AsString() : String{};
            const auto editor_version = object.find("editor_version");
            out._editor_version = editor_version != object.end() ? editor_version->second.AsString() : String{};
            const auto component_identity = object.find("componentIdentity");
            const auto engine_identity = object.find("engineIdentity");
            if ((component_identity != object.end() && !component_identity->second.IsObject()) ||
                (engine_identity != object.end() && !engine_identity->second.IsObject()))
                return false;
            out._component_identity = component_identity != object.end() ? AutomationJson::Write(component_identity->second) : String{};
            out._engine_identity = engine_identity != object.end() ? AutomationJson::Write(engine_identity->second) : String{};
            return true;
        }
    }// namespace Editor
}// namespace Ailu
