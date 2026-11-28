#include "Automation/AutomationJson.h"
#include "Automation/AutomationSession.h"
#include "Framework/Common/BuildIdentity.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::Editor;
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
        std::cout << "PASS: " << message << '\n';
    }

    String ReadFile(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        if (!input)
            throw std::runtime_error("Could not read session fixture");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    void WriteFile(const fs::path &path, const String &text)
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        output.flush();
        if (!output.good())
            throw std::runtime_error("Could not write session fixture");
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
    {
        std::cerr << "usage: AutomationSessionSmoke <new-artifact-directory>\n";
        return 2;
    }
    try
    {
        const fs::path root = fs::absolute(fs::u8path(argv[1])).lexically_normal();
        const fs::path evidence_root = fs::path("F:/AiluEngine/TestArtifacts").lexically_normal();
        const fs::path relative_root = root.lexically_relative(evidence_root);
        Require(!relative_root.empty() && !relative_root.is_absolute() && *relative_root.begin() != "..",
                "evidence is under F:/AiluEngine/TestArtifacts");
        Require(!fs::exists(root), "artifact directory is new");
        fs::create_directories(root / ".ailu");
        const auto session_path = AutomationSession::SessionFilePath(root);
        WriteFile(session_path,
                  R"({"pid":12345,"session_id":"legacy-session","pipe_name":"legacy-pipe","project_path":"F:/Fixture","editor_version":"0.1.0"})");
        const auto legacy_bytes = ReadFile(session_path);
        AutomationSessionInfo loaded;
        Require(AutomationSession::Load(root, loaded), "legacy session loads without identity fields");
        Require(loaded._pid == 12345u && loaded._session_id == "legacy-session" && loaded._editor_version == "0.1.0" &&
                    loaded._component_identity.empty() && loaded._engine_identity.empty(),
                "legacy session preserves values and leaves identities unknown");
        Require(ReadFile(session_path) == legacy_bytes, "loading legacy session leaves file bytes unchanged");

        AutomationValue expected_identity;
        const auto &engine_identity = GetEngineBuildIdentity();
        Require(AutomationJson::Read(engine_identity._identity_json, expected_identity) && expected_identity.IsObject(),
                "actual Engine identity parses as an object");
        AutomationSessionInfo info = loaded;
        info._editor_version = engine_identity._product_version;
        info._component_identity = engine_identity._identity_json;
        info._engine_identity = engine_identity._identity_json;
        Require(AutomationSession::Save(root, info) && AutomationSession::Load(root, loaded), "nested actual Engine identity saves and reloads");
        AutomationValue loaded_component;
        AutomationValue loaded_engine;
        Require(AutomationJson::Read(loaded._component_identity, loaded_component) && AutomationJson::Read(loaded._engine_identity, loaded_engine) &&
                    loaded_component == expected_identity && loaded_engine == expected_identity,
                "component and loaded Engine identities round-trip without field loss");
        const auto valid_bytes = ReadFile(session_path);

        for (const char *invalid_identity : {"invalid json", "[]", "null", "42"})
        {
            info._component_identity = invalid_identity;
            Require(!AutomationSession::Save(root, info), "malformed or non-object component identity is rejected on save");
            Require(ReadFile(session_path) == valid_bytes, "rejected component save preserves prior session bytes");
        }
        info._component_identity = engine_identity._identity_json;
        info._engine_identity = "[]";
        Require(!AutomationSession::Save(root, info) && ReadFile(session_path) == valid_bytes,
                "non-object Engine identity save is rejected without overwriting prior file");
        Require(AutomationSession::Load(root, loaded), "last valid session remains readable after rejected saves");

        for (const char *invalid_field : {"componentIdentity", "engineIdentity"})
        {
            const String invalid_session = String("{\"pid\":12345,\"") + invalid_field + "\":[]}";
            WriteFile(session_path, invalid_session);
            Require(!AutomationSession::Load(root, loaded), "non-object nested identity is rejected on load");
            Require(ReadFile(session_path) == invalid_session, "rejected load does not rewrite invalid fixture");
        }
        WriteFile(session_path, valid_bytes);
        Require(AutomationSession::Load(root, loaded), "restored valid session reloads");
        WriteFile(root / "result.json", "{\"passed\":true,\"scope\":\"AutomationSession API and actual Engine identity round-trip\"}\n");
        std::cout << "AutomationSessionSmoke PASS\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
