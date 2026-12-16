#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/WidgetAsset.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationRegistry.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Graph/GraphAsset.h"
#include "Render/Texture.h"
#include "UI/Basic.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <thread>

using namespace Ailu;
using namespace Ailu::Editor;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void Write(const Path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        Require(stream.good(), "write isolated automation asset document");
    }

    Guid RegisterGraph(AssetSystem &resources, StringView uri)
    {
        const Guid guid = Guid::Generate();
        const String document = "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + guid.ToString() +
            "\",\"_asset_type\":\"" + GraphAsset::StaticType()->FullName() + "\",\"_asset_name\":\"Automation Graph\",\"_dependencies\":[]}}";
        Write(AssetSystem::GetResSysPath(String(uri)), document);
        const auto result = resources.Authoring().RegisterDocument(String(uri), GraphAsset::StaticType());
        Require(result._success && result._guid == guid, "register CPU-only Graph asset metadata");
        return guid;
    }

    AutomationResult Invoke(EditorAutomationRegistry &registry, const String &method, AutomationObject arguments,
                            const String &caller, const AutomationPermissionSet &policy)
    {
        AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        request._context._caller = caller;
        EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &registry;
        return registry.Invoke(method, context, request._arguments);
    }

    std::optional<AssetDiagnosticEntry> FindAsset(AssetSystem &resources, const Guid &guid)
    {
        const auto snapshot = resources.GetAssetDiagnostics(false);
        const auto found = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &entry)
        {
            return entry._guid == guid;
        });
        return found != snapshot._assets.end() ? std::optional<AssetDiagnosticEntry>(*found) : std::nullopt;
    }

    AutomationObject RequestArgs(const String &request_id, const String &session_id)
    {
        return {{"request_id", AutomationValue(request_id)}, {"session_id", AutomationValue(session_id)}};
    }

    String LoadRequest(EditorAutomationRegistry &registry, const Guid &guid, const String &session_id, const String &caller)
    {
        const auto loaded = Invoke(registry, "asset.load", {{"asset_guid", AutomationValue(guid.ToString())},
            {"session_id", AutomationValue(session_id)}}, caller, AutomationPermissionSet::All());
        Require(loaded._success, "asset.load creates a caller-owned nonblocking request");
        Require(loaded._data.AsObject().at("session_id").AsString() == session_id, "asset.load echoes its owning session");
        return loaded._data.AsObject().at("request_id").AsString();
    }

    void CheckReadOnlyQueries(AssetSystem &resources, EditorAutomationRegistry &registry, const Guid &guid)
    {
        const auto before = resources.LoadDiagnostics();
        const auto residency_epoch = resources.GetAssetRegistry().ResidencyEpoch();
        const auto query = Invoke(registry, "asset.query", {{"path_prefix", AutomationValue("project://diagnostics/")}},
                                  "test-client", AutomationPermissionSet::ReadOnly());
        Require(query._success && !query._data.AsObject().at("items").AsArray().empty(), "asset.query returns matching catalog metadata");
        const auto inspect = Invoke(registry, "asset.inspect", {{"asset_guid", AutomationValue(guid.ToString())}},
                                    "test-client", AutomationPermissionSet::ReadOnly());
        Require(inspect._success && inspect._data.AsObject().at("resident").AsBool() == false,
                "asset.inspect describes an unloaded asset without resolving its payload");
        const auto stats = Invoke(registry, "asset.residency.stats", {}, "test-client", AutomationPermissionSet::ReadOnly());
        Require(stats._success && stats._data.AsObject().at("registered_count").AsUInt() == resources.Database().Size(),
                "asset.residency.stats reports the catalog count");
        const auto after = resources.LoadDiagnostics();
        const auto entry = FindAsset(resources, guid);
        Require(entry.has_value() && !entry->_resident && entry->_residency._pin_count == 0u, "read-only tools leave asset state and pins untouched");
        Require(after._prepare_count == before._prepare_count && after._commit_count == before._commit_count &&
                    resources.GetAssetRegistry().ResidencyEpoch() == residency_epoch,
                "query, inspect and stats perform no asset load or pin operation");
    }

    void CheckTimeoutAndRelease(AssetSystem &resources, EditorAutomationRegistry &registry, const Guid &guid)
    {
        const String session = "timeout-session";
        const String request_id = LoadRequest(registry, guid, session, "test-client");
        const auto pinned = FindAsset(resources, guid);
        Require(pinned.has_value() && pinned->_residency._counts[static_cast<size_t>(EAssetPinReason::kExplicitKeep)] == 1u,
                "automation request owns an explicit residency pin");
        const auto timeout = Invoke(registry, "asset.await_ready", {{"request_id", AutomationValue(request_id)},
            {"session_id", AutomationValue(session)}, {"timeout_ms", AutomationValue(0)}},
            "test-client", AutomationPermissionSet::All());
        Require(timeout._success && timeout._data.AsObject().at("state").AsString() == "timeout",
                "zero-time await returns an immediate nonblocking timeout");
        Require(FindAsset(resources, guid)->_residency._pin_count == 0u, "timed-out request releases its pin and loader ticket");
        const auto after_timeout = Invoke(registry, "asset.await_ready", RequestArgs(request_id, session),
                                          "test-client", AutomationPermissionSet::All());
        Require(!after_timeout._success && after_timeout._error._code == "asset_request_not_found", "terminal timeout removes its request token");
    }

    void CheckDependencyOrigins(AssetSystem &resources, EditorAutomationRegistry &registry)
    {
        const Guid texture_guid = Guid::Generate();
        const String texture_uri = "project://diagnostics/origin-texture.alasset";
        Write(AssetSystem::GetResSysPath(texture_uri), "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + texture_guid.ToString() +
            "\",\"_asset_type\":\"Ailu::Render::Texture2D\",\"_asset_name\":\"Origin Texture\",\"_dependencies\":[]},\"_file\":\"unused.tga\"}");
        Require(resources.Authoring().RegisterDocument(texture_uri, Render::Texture2D::StaticType())._success,
                "typed origin fixture registers an unloaded Texture without importing its missing source");
        const auto make_widget = [&](bool second)
        {
            auto widget = MakeRef<WidgetAsset>("Origin Widget");
            widget->Root()->Name("OriginRoot");
            auto *first = widget->Root()->AddChild<UI::Image>();
            first->Name("First");
            first->_texture_guid = texture_guid.ToString();
            if (second)
            {
                auto *image = widget->Root()->AddChild<UI::Image>();
                image->Name("Second");
                image->_texture_guid = texture_guid.ToString();
            }
            return widget;
        };
        const String widget_uri = "project://diagnostics/origin-widget.alasset";
        const auto created = resources.Authoring().CreateAndSave(widget_uri, make_widget(true));
        Require(created._success, "normal Widget authoring saves two distinct field references to the same Texture");
        const auto original = resources.GetHandle<WidgetAsset>(created._guid).Resolve();
        const auto inspect_fields = [&]()
        {
            const auto before = resources.LoadDiagnostics();
            const auto epoch = resources.GetAssetRegistry().ResidencyEpoch();
            const Path path = AssetSystem::GetResSysPath(widget_uri), offline = Path(path.wstring() + L".offline");
            fs::rename(path, offline);
            const auto inspected = Invoke(registry, "asset.inspect", {{"asset_guid", AutomationValue(created._guid.ToString())}},
                                          "origin-client", AutomationPermissionSet::ReadOnly());
            fs::rename(offline, path);
            Require(inspected._success, "dependency-origin inspection works with its document temporarily offline");
            std::vector<String> fields;
            for (const auto &item : inspected._data.AsObject().at("dependency_origins").AsArray())
            {
                const auto &origin = item.AsObject();
                if (!origin.at("asset_guid").IsNull() && origin.at("asset_guid").AsString() == texture_guid.ToString())
                    fields.push_back(origin.at("field").AsString());
            }
            const auto after = resources.LoadDiagnostics();
            Require(before._prepare_count == after._prepare_count && before._commit_count == after._commit_count &&
                        resources.GetAssetRegistry().ResidencyEpoch() == epoch && !FindAsset(resources, texture_guid)->_resident,
                    "reading real field origins performs no load, publication or pin operation");
            return fields;
        };
        auto fields = inspect_fields();
        Require(std::find(fields.begin(), fields.end(), "Root/OriginRoot/First._texture_guid") != fields.end() &&
                    std::find(fields.begin(), fields.end(), "Root/OriginRoot/Second._texture_guid") != fields.end(),
                "Automation retains both real field origins when the Catalog has one merged dependency edge");
        const auto replacement = resources.Authoring().CreateAndSave(widget_uri, make_widget(false), true);
        Require(replacement._success && replacement._guid == created._guid && original &&
                    resources.GetHandle<WidgetAsset>(created._guid).Resolve() != original,
                "normal same-GUID authoring overwrite publishes a distinct exact Widget version");
        fields = inspect_fields();
        Require(std::find(fields.begin(), fields.end(), "Root/OriginRoot/First._texture_guid") != fields.end() &&
                    std::find(fields.begin(), fields.end(), "Root/OriginRoot/Second._texture_guid") == fields.end(),
                "successful save removes stale field origins rather than retaining the previous version's references");
    }

    void CheckReadyAndSessionCleanup(AssetSystem &resources, EditorAutomationRegistry &registry, const Guid &guid)
    {
        const String session = "ready-session";
        const String caller = "test-client";
        const String request_id = LoadRequest(registry, guid, session, caller);
        const auto denied = Invoke(registry, "asset.await_ready", RequestArgs(request_id, session),
                                   "different-client", AutomationPermissionSet::All());
        Require(!denied._success && denied._error._code == "asset_request_not_found", "request tokens are scoped to their transport caller");

        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        AutomationResult ready;
        for (;;)
        {
            resources.Tick(0.0f);
            AutomationAssetService::Tick();
            ready = Invoke(registry, "asset.await_ready", RequestArgs(request_id, session), caller, AutomationPermissionSet::All());
            Require(ready._success, "owning session can poll its request");
            const String state = ready._data.AsObject().at("state").AsString();
            if (state == "ready")
                break;
            Require(state == "queued" || state == "loading", "request remains pending without blocking the owner tick");
            Require(std::chrono::steady_clock::now() < deadline, "real CPU request reaches Ready before deadline");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(FindAsset(resources, guid)->_resident, "await_ready observes the real published payload");
        const auto inspected = Invoke(registry, "asset.inspect", {{"asset_guid", AutomationValue(guid.ToString())}},
                                      caller, AutomationPermissionSet::ReadOnly());
        Require(inspected._success && inspected._data.AsObject().at("last_load_reason").AsString() == "initial_load" &&
                    inspected._data.AsObject().at("last_load_duration_ms").IsFloat() &&
                    inspected._data.AsObject().at("last_load_duration_ms").AsFloat() >= 0.0 &&
                    inspected._data.AsObject().at("artifact_hit_count").IsNull() &&
                    inspected._data.AsObject().at("artifact_miss_count").IsNull(),
                "Automation inspection exposes real load timing while non-DDC Graph assets retain unknown lookup counts");
        const auto released = Invoke(registry, "asset.release", {{"session_id", AutomationValue(session)}},
                                     caller, AutomationPermissionSet::All());
        Require(released._success && released._data.AsObject().at("released_count").AsUInt() == 1u,
                "session-wide release clears the completed request");
        Require(FindAsset(resources, guid)->_residency._pin_count == 0u, "session release drops the automation residency pin");

        const String shutdown_guid_uri = "project://diagnostics/shutdown.alasset";
        const Guid shutdown_guid = RegisterGraph(resources, shutdown_guid_uri);
        const String shutdown_session = "shutdown-session";
        const String shutdown_request = LoadRequest(registry, shutdown_guid, shutdown_session, caller);
        const auto shutdown_state = FindAsset(resources, shutdown_guid);
        Require(shutdown_state->_residency._counts[static_cast<size_t>(EAssetPinReason::kExplicitKeep)] == 1u &&
                    shutdown_state->_residency._counts[static_cast<size_t>(EAssetPinReason::kInFlight)] == 1u,
                "pending request retains separate automation and in-flight residency demands before shutdown");
        AutomationAssetService::Shutdown();
        Require(FindAsset(resources, shutdown_guid)->_residency._pin_count == 0u, "service shutdown cancels tickets and releases all session pins");
        const auto gone = Invoke(registry, "asset.await_ready", RequestArgs(shutdown_request, shutdown_session),
                                 caller, AutomationPermissionSet::All());
        Require(!gone._success && gone._error._code == "asset_request_not_found", "shutdown invalidates all outstanding request tokens");
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
        return 2;
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "AssetDiagnosticsAutomation");

    int result = 0;
    try
    {
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);

        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "CPU-only AssetSystem starts for the automation smoke");
        const Guid query_guid = RegisterGraph(resources, "project://diagnostics/query.alasset");
        const Guid timeout_guid = RegisterGraph(resources, "project://diagnostics/timeout.alasset");
        const Guid ready_guid = RegisterGraph(resources, "project://diagnostics/ready.alasset");
        EditorAutomationRegistry registry;
        AutomationAssetService::Register(registry);
        CheckReadOnlyQueries(resources, registry, query_guid);
        CheckDependencyOrigins(resources, registry);
        CheckTimeoutAndRelease(resources, registry, timeout_guid);
        CheckReadyAndSessionCleanup(resources, registry, ready_guid);
        resources.ReleaseRuntimeResources();
        std::ofstream report(root / "result.json", std::ios::binary);
        report << "{\"passed\":true,\"checks\":" << s_checks << ",\"scope\":\"CPU-only asset automation diagnostics and request ownership\"}";
        Require(report.good(), "persist independent automation smoke result");
        std::cout << "AssetDiagnosticsAutomationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        AutomationAssetService::Shutdown();
        std::cerr << "AssetDiagnosticsAutomationSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
