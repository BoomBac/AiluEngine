// Unit tests for the automation transport: JSON codec, session file and the
// named-pipe round trip (client -> server -> service -> response).

#include "Framework/Common/StringConversion.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationPipeServer.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationSession.h"


#include <windows.h>

#include <chrono>
#include <filesystem>
#include <limits>

using namespace Ailu;

namespace Ailu::Editor::AutomationTransportTests
{
    bool TestJsonRoundtrip()
    {
        AutomationObject object;
        object.emplace("name", AutomationValue("Bob"));
        object.emplace("hp", AutomationValue(100));
        object.emplace("ratio", AutomationValue(1.5));
        object.emplace("ok", AutomationValue(true));
        object.emplace("nothing", AutomationValue{});
        AutomationArray list;
        list.emplace_back(AutomationValue(1));
        list.emplace_back(AutomationValue("two"));
        object.emplace("list", AutomationValue(std::move(list)));

        String controls = "\"\\中文";
        for (u32 value = 0u; value < 32u; ++value) controls += static_cast<char>(value);
        object.emplace("controls", AutomationValue(controls));
        object.emplace("id", AutomationValue(std::numeric_limits<u64>::max()));

        const String json = AutomationJson::Write(AutomationValue(object));
        AutomationValue parsed;
        if (!AutomationJson::Read(json, parsed) || !parsed.IsObject())
            return false;
        const AutomationObject &out = parsed.AsObject();
        if (out.at("controls").AsString() != controls || out.at("id").AsUInt() != std::numeric_limits<u64>::max())
            return false;
        for (const unsigned char character : json)
            if (character < 32u) return false;

        if (out.at("name").AsString() != "Bob")
            return false;
        if (out.at("hp").AsInt() != 100)
            return false;
        if (out.at("ratio").AsFloat() != 1.5)
            return false;
        if (out.at("ok").AsBool() != true)
            return false;
        if (!out.at("nothing").IsNull())
            return false;
        if (out.at("list").AsArray().size() != 2u || out.at("list").AsArray()[1].AsString() != "two")
            return false;
        // \uXXXX escapes (including the HTML-safe escapes emitted by
        // System.Text.Json) must decode to real UTF-8 characters.
        AutomationValue escaped;
        if (!AutomationJson::Read(R"({"text":"if value \u003c low then return \u4e2d\u6587 end"})", escaped) ||
            !escaped.IsObject() ||
            escaped.AsObject().at("text").AsString() != "if value < low then return \xE4\xB8\xAD\xE6\x96\x87 end")
            return false;
        return true;
    }

    bool TestRequestResultJson()
    {
        AutomationRequest request;
        request._request_id = 7u;
        request._method = "scene.query_entities";
        request._arguments.emplace("name", AutomationValue("Player"));
        request._context._caller = "test";

        const String json = AutomationJson::WriteRequest(request);
        AutomationRequest parsed;
        if (!AutomationJson::ReadRequest(json, parsed))
            return false;
        if (parsed._request_id != 7u || parsed._method != "scene.query_entities")
            return false;
        if (parsed._arguments.at("name").AsString() != "Player")
            return false;
        if (parsed._context._caller != "test")
            return false;

        // Legacy client-supplied permission flags are ignored, not transported
        // into the trusted request context.
        AutomationValue legacy;
        if (!AutomationJson::Read(
                R"({"request_id":9,"method":"scene.delete_entity","arguments":{},"context":{"caller":"legacy","allow_write":true,"allow_destructive":true}})",
                legacy) || !legacy.IsObject())
            return false;
        if (!AutomationJson::ReadRequest(AutomationJson::Write(legacy), parsed))
            return false;
        if (parsed._request_id != 9u || parsed._context._caller != "legacy")
            return false;

        AutomationResult ok = AutomationResult::Ok(AutomationValue(42));
        u64 rid = 0u;
        AutomationResult parsed_result;
        if (!AutomationJson::ReadResult(AutomationJson::WriteResult(7u, ok), rid, parsed_result))
            return false;
        if (rid != 7u || !parsed_result._success || parsed_result._data.AsInt() != 42)
            return false;

        AutomationResult fail = AutomationResult::Fail("boom_code", "boom message");
        if (!AutomationJson::ReadResult(AutomationJson::WriteResult(8u, fail), rid, parsed_result))
            return false;
        if (parsed_result._success || parsed_result._error._code != "boom_code")
            return false;
        return true;
    }

    bool TestSessionFile()
    {
        const std::filesystem::path dir = std::filesystem::temp_directory_path() / "ailu_automation_test";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);

        AutomationSessionInfo info;
        info._pid = 12345;
        info._session_id = "sess-1";
        info._pipe_name = "\\\\.\\pipe\\ailu_editor_sess-1";
        info._project_path = "F:/Test/Project";
        info._editor_version = "0.1.0";
        if (!AutomationSession::Save(dir, info))
            return false;
        AutomationSessionInfo loaded;
        if (!AutomationSession::Load(dir, loaded))
            return false;
        if (loaded._pid != 12345 || loaded._session_id != "sess-1" || loaded._pipe_name != info._pipe_name)
            return false;
        if (loaded._project_path != "F:/Test/Project" || loaded._editor_version != "0.1.0")
            return false;
        if (!loaded._component_identity.empty() || !loaded._engine_identity.empty())
            return false;
        info._component_identity = "{\"schemaVersion\":1,\"component\":\"Editor\",\"productVersion\":\"0.1.0-dev\"}";
        info._engine_identity = "{\"schemaVersion\":1,\"component\":\"Engine\",\"productVersion\":\"0.1.0-dev\"}";
        if (!AutomationSession::Save(dir, info) || !AutomationSession::Load(dir, loaded))
            return false;
        AutomationValue component_identity;
        AutomationValue engine_identity;
        if (!AutomationJson::Read(loaded._component_identity, component_identity) || !AutomationJson::Read(loaded._engine_identity, engine_identity) ||
            !component_identity.IsObject() || !engine_identity.IsObject() ||
            component_identity.AsObject().at("component").AsString() != "Editor" || engine_identity.AsObject().at("component").AsString() != "Engine")
            return false;
        info._component_identity = "invalid identity";
        if (AutomationSession::Save(dir, info) || !AutomationSession::Load(dir, loaded))
            return false;
        std::filesystem::remove_all(dir, ec);
        return true;
    }

    bool TestPipeRoundTrip()
    {
        EditorAutomationService service;
        service.Initialize();
        AutomationPipeServer server;
        server.Initialize(service, AutomationPermissionSet::ReadOnly());

        const std::wstring pipe_name = ToWChar(server.PipeName());
        HANDLE client = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 50; ++attempt)
        {
            client = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
            if (client != INVALID_HANDLE_VALUE)
                break;
            Sleep(20);
        }
        if (client == INVALID_HANDLE_VALUE)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }

        AutomationRequest request;
        request._request_id = 1u;
        request._method = "automation.ping";
        request._arguments.emplace("token", AutomationValue(1234));
        if (!AutomationPipeServer::WriteMessage(client, AutomationJson::WriteRequest(request)))
        {
            CloseHandle(client);
            server.Finalize();
            service.Finalize();
            return false;
        }

        // Let the server thread read + submit the request before processing.
        bool submitted = false;
        for (int attempt = 0; attempt < 300; ++attempt)
        {
            if (service.PendingCount() > 0u)
            {
                submitted = true;
                break;
            }
            Sleep(10);
        }
        if (!submitted)
        {
            CloseHandle(client);
            server.Finalize();
            service.Finalize();
            return false;
        }
        // Process on this (main) thread.
        for (int attempt = 0; attempt < 100; ++attempt)
        {
            service.Tick();
            Sleep(10);
        }

        String response;
        if (!AutomationPipeServer::ReadMessage(client, response))
        {
            CloseHandle(client);
            server.Finalize();
            service.Finalize();
            return false;
        }
        CloseHandle(client);

        u64 rid = 0u;
        AutomationResult result;
        if (!AutomationJson::ReadResult(response, rid, result))
        {
            server.Finalize();
            service.Finalize();
            return false;
        }
        if (rid != 1u || !result._success || result._data.AsObject().at("pong").AsBool() != true)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }

        server.Finalize();
        service.Finalize();
        return true;
    }

    namespace
    {
        HANDLE ConnectPipe(const WString &pipe_name)
        {
            for (int attempt = 0; attempt < 100; ++attempt)
            {
                HANDLE client = CreateFileW(pipe_name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                            OPEN_EXISTING, 0, nullptr);
                if (client != INVALID_HANDLE_VALUE)
                    return client;
                Sleep(20);
            }
            return INVALID_HANDLE_VALUE;
        }

        bool InvokeRawOverPipe(HANDLE client, EditorAutomationService &service, const String &json,
                               u64 &request_id, AutomationResult &result)
        {
            if (!AutomationPipeServer::WriteMessage(client, json))
                return false;
            bool submitted = false;
            for (int attempt = 0; attempt < 300; ++attempt)
            {
                if (service.PendingCount() > 0u)
                {
                    submitted = true;
                    break;
                }
                Sleep(10);
            }
            if (!submitted)
                return false;
            for (int attempt = 0; attempt < 100; ++attempt)
            {
                service.Tick();
                Sleep(10);
            }
            String response;
            if (!AutomationPipeServer::ReadMessage(client, response))
                return false;
            return AutomationJson::ReadResult(response, request_id, result);
        }
    }// namespace

    bool TestPipePermissionAndReconnect()
    {
        EditorAutomationService service;
        service.Initialize();
        bool invoked = false;
        AutomationMethodDesc desc;
        desc._name = "test.pipe_write";
        desc._permission = EAutomationPermission::kSafeWrite;
        service.Registry().Register("test.pipe_write", std::move(desc),
                                    [&invoked](EditorAutomationContext &, const AutomationObject &)
                                    {
                                        invoked = true;
                                        return AutomationResult::Ok(AutomationValue(true));
                                    });

        AutomationPipeServer server;
        server.Initialize(service, AutomationPermissionSet::ReadOnly());
        const WString pipe_name = ToWChar(server.PipeName());

        HANDLE client = ConnectPipe(pipe_name);
        if (client == INVALID_HANDLE_VALUE)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }

        // Legacy elevation fields inside the payload must not grant anything.
        const String forged_request =
            R"({"request_id":1,"method":"test.pipe_write","arguments":{},"context":{"caller":"forged","allow_write":true,"allow_destructive":true}})";
        u64 request_id = 0u;
        AutomationResult result;
        const bool received = InvokeRawOverPipe(client, service, forged_request, request_id, result);
        CloseHandle(client);
        if (!received || request_id != 1u || result._success || invoked ||
            result._error._code != AutomationErrors::kPermissionDenied)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }

        client = ConnectPipe(pipe_name);
        if (client == INVALID_HANDLE_VALUE)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }
        AutomationRequest ping;
        ping._request_id = 2u;
        ping._method = "automation.ping";
        const bool reconnected = InvokeRawOverPipe(client, service, AutomationJson::WriteRequest(ping),
                                                   request_id, result);
        CloseHandle(client);
        server.Finalize();
        service.Finalize();
        return reconnected && request_id == 2u && result._success &&
               result._data.AsObject().at("pong").AsBool();
    }

    bool TestPipeTimeout()
    {
        EditorAutomationService service;
        service.Initialize();
        AutomationPipeServer server;
        server.Initialize(service, AutomationPermissionSet::ReadOnly(), 1);
        HANDLE client = ConnectPipe(ToWChar(server.PipeName()));
        if (client == INVALID_HANDLE_VALUE)
        {
            server.Finalize();
            service.Finalize();
            return false;
        }

        AutomationRequest request;
        request._request_id = 11u;
        request._method = "automation.ping";
        bool passed = false;
        if (AutomationPipeServer::WriteMessage(client, AutomationJson::WriteRequest(request)))
        {
            // The editor main thread never ticks; the transport must report a
            // structured timeout instead of blocking the caller forever.
            String response;
            u64 request_id = 0u;
            AutomationResult result;
            passed = AutomationPipeServer::ReadMessage(client, response) &&
                     AutomationJson::ReadResult(response, request_id, result) &&
                     request_id == 11u && !result._success &&
                     result._error._code == AutomationErrors::kTimeout;
        }
        CloseHandle(client);
        server.Finalize();
        service.Finalize();
        return passed;
    }

    bool TestPipeFinalizeWithoutClient()
    {
        EditorAutomationService service;
        service.Initialize();
        AutomationPipeServer server;
        server.Initialize(service, AutomationPermissionSet::ReadOnly());
        if (!server.IsRunning())
        {
            service.Finalize();
            return false;
        }

        const auto start = std::chrono::steady_clock::now();
        server.Finalize();
        const auto elapsed = std::chrono::steady_clock::now() - start;
        service.Finalize();
        return elapsed < std::chrono::seconds(1);
    }
}// namespace Ailu::Editor::AutomationTransportTests
