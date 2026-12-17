#include "BlenderLiveLinkPlugin.h"
#include "LiveLinkProtocol.h"
#include "LiveLinkServer.h"
#include "LiveLinkSession.h"
#include "LiveLinkDiagnostics.h"
#include "LiveLinkControl.h"
#include <new>
#include <string>
#include <string_view>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <document.h>
#include <stringbuffer.h>
#include <writer.h>

namespace Ailu
{
    namespace
    {
        const PluginDescriptor s_descriptor{
            "com.ailu.blender_livelink", "Blender Live Link", "0.1.0", EPluginType::kEditor};
    }

    bool BlenderLiveLinkPlugin::OnLoad(const PluginContext& context) noexcept
    {
        if (_host || context._api_version != kPluginApiVersion || !context._host || !context._host->IsMainThread())
            return false;
        _host = context._host;
        _progress_host = dynamic_cast<IPluginProgressHost*>(_host);
        try
        {
            _server = MakeScope<LiveLinkServer>();
            char* disable_mesh_cache = nullptr;
            size_t cache_option_size = 0u;
            _dupenv_s(&disable_mesh_cache, &cache_option_size, "AILU_BLENDER_LIVE_LINK_DISABLE_MESH_CACHE");
            const bool share_meshes = disable_mesh_cache == nullptr || std::string_view(disable_mesh_cache) != "1";
            std::free(disable_mesh_cache);
            char *validation_text = nullptr;
            size_t validation_text_size = 0u;
            _dupenv_s(&validation_text, &validation_text_size, "AILU_BLENDER_LIVE_LINK_VALIDATE_MESH_DATA");
            const bool validate_mesh_data = validation_text != nullptr && std::string_view(validation_text) == "1";
            std::free(validation_text);
            _session = MakeScope<LiveLinkSession>(share_meshes, validate_mesh_data);
            _host->LogInfo(validate_mesh_data ? "[BlenderLiveLink] Mesh data validation: enabled" : "[BlenderLiveLink] Mesh data validation: disabled");
            _diagnostics = MakeScope<LiveLinkDiagnostics>();
            _control = MakeScope<LiveLinkControl>();
            _automation = dynamic_cast<IPluginAutomationHost*>(_host);
            if (_automation)
            {
                const std::array<const char*, 9u> methods{"blender_link.status", "blender_link.analyze", "blender_link.sync", "blender_link.analysis",
                    "blender_link.analysis_summary", "blender_link.query_materials", "blender_link.inspect_material", "blender_link.query_material_references",
                    "blender_link.save_assets"};
                const std::array<PluginAutomationHandler, 9u> handlers{&HandleStatus, &HandleAnalyze, &HandleSync, &HandleAnalysis,
                    &HandleAnalysisSummary, &HandleQueryMaterials, &HandleInspectMaterial, &HandleQueryReferences, &HandleSaveAssets};
                const std::array<EPluginAutomationPermission, 9u> permissions{EPluginAutomationPermission::kReadOnly,
                    EPluginAutomationPermission::kExternalEffect, EPluginAutomationPermission::kExternalEffect,
                    EPluginAutomationPermission::kReadOnly, EPluginAutomationPermission::kReadOnly, EPluginAutomationPermission::kReadOnly,
                    EPluginAutomationPermission::kReadOnly,
                    EPluginAutomationPermission::kReadOnly, EPluginAutomationPermission::kSafeWrite};
                for (size_t index = 0u; index < methods.size(); ++index)
                {
                    _automation_registrations[index] = _automation->RegisterAutomationMethod(
                        methods[index], "Blender Link manual control and read-only analysis.", permissions[index], handlers[index], this);
                    if (_automation_registrations[index] == 0u)
                        throw std::runtime_error("Blender Link automation registration failed");
                }
            }
            _full_sync_budget_ms = 32u;
            char* budget_text = nullptr;
            size_t budget_text_size = 0u;
            if (_dupenv_s(&budget_text, &budget_text_size, "AILU_BLENDER_LIVE_LINK_FULL_SYNC_BUDGET_MS") == 0
                && budget_text != nullptr)
            {
                char* end = nullptr;
                const auto budget_ms = std::strtoul(budget_text, &end, 10);
                if (end != budget_text && *end == '\0' && budget_ms >= 4u && budget_ms <= 64u)
                    _full_sync_budget_ms = static_cast<u32>(budget_ms);
            }
            std::free(budget_text);
            u16 port = 17777u;
            char *port_text = nullptr;
            size_t port_text_size = 0u;
            if (_dupenv_s(&port_text, &port_text_size, "AILU_BLENDER_LIVE_LINK_PORT") == 0 && port_text != nullptr)
            {
                char *end = nullptr;
                const auto parsed_port = std::strtoul(port_text, &end, 10);
                if (end != port_text && *end == '\0' && parsed_port > 0u && parsed_port <= 65535u)
                    port = static_cast<u16>(parsed_port);
            }
            std::free(port_text);
            const auto endpoint = std::string("127.0.0.1:") + std::to_string(port);
            if (!_server->Start(port))
            {
                _host->LogError(("[BlenderLiveLink] Failed to start loopback server on " + endpoint).c_str());
                OnUnload();
                return false;
            }
            _host->LogInfo(("[BlenderLiveLink] Server listening on " + endpoint).c_str());
            _host->LogInfo(("[BlenderLiveLink] Full Sync tick budget: "
                + std::to_string(_full_sync_budget_ms) + " ms; incremental: 4 ms").c_str());
            return true;
        }
        catch (...)
        {
            _host->LogError("[BlenderLiveLink] Server startup failed");
            OnUnload();
            return false;
        }
    }

    void BlenderLiveLinkPlugin::ReportProgress(const char* message, EPluginProgressState state) noexcept
    {
        if (_progress_host) _progress_host->ReportProgress("Blender Live Link: Full Sync", message, _progress_completed, state);
        _progress_active = state == EPluginProgressState::kBegin || state == EPluginProgressState::kRunning;
    }

    void BlenderLiveLinkPlugin::OnUnload() noexcept
    {
        // Host scope usually removes these first. Explicit removal also covers a partial OnLoad failure.
        if (_automation)
        {
            for (const auto registration : _automation_registrations)
            {
                if (registration != 0u)
                    _automation->UnregisterAutomationMethod(registration);
            }
        }
        _automation_registrations = {};
        _automation = nullptr;
        if (_progress_active) ReportProgress("Plugin unloaded", EPluginProgressState::kCancelled);
        _progress_host = nullptr;
        if (_server)
        {
            _server->Stop();
            _server.reset();
        }
        _diagnostics.reset();
        _control.reset();
        _deferred_sync_end.reset();
        _session.reset();
        if (_host)
            _host->LogInfo("[BlenderLiveLink] Server stopped");
        _host = nullptr;
    }

    PluginAutomationCallResult BlenderLiveLinkPlugin::InvokeControl(const char* method, const char* arguments_json) noexcept
    {
        try
        {
            if (!_host || !_host->IsMainThread() || !_control || !_server)
                return {false, nullptr, "blender_link_unavailable", "Blender Link is unavailable on this thread"};
            const char* json = arguments_json ? arguments_json : "{}";
            if (strnlen_s(json, 4097u) > 4096u)
                return {false, nullptr, "invalid_arguments", "Control arguments exceed 4096 bytes"};
            rapidjson::Document arguments;
            arguments.Parse<rapidjson::kParseValidateEncodingFlag>(json);
            if (arguments.HasParseError() || !arguments.IsObject())
                return {false, nullptr, "invalid_arguments", "Control arguments must be a JSON object"};
            const auto connection = _server->ConnectionState();
            _control->RefreshConnection(connection);
            _control->Tick();
            _control_error.clear();
            if (std::strcmp(method, "status") == 0)
            {
                _control_response = _control->StatusJson();
                if (_session)
                {
                    rapidjson::Document status;
                    rapidjson::Document persistence;
                    status.Parse(_control_response.c_str());
                    const auto persistence_json = _session->PersistenceStatusJson();
                    persistence.Parse(persistence_json.c_str());
                    if (!status.IsObject() || !persistence.IsObject())
                        return {false, nullptr, "invalid_status", "Blender Link status is invalid"};
                    auto& allocator = status.GetAllocator();
                    for (auto member = persistence.MemberBegin(); member != persistence.MemberEnd(); ++member)
                    {
                        rapidjson::Value key(member->name, allocator);
                        rapidjson::Value value(member->value, allocator);
                        if (_full_sync_metrics._active && std::strcmp(member->name.GetString(), "can_save_assets") == 0)
                            value.SetBool(false);
                        status.AddMember(key, value, allocator);
                    }
                    if (persistence.HasMember("preview_ready") && persistence["preview_ready"].GetBool() && status.HasMember("message"))
                    {
                        const auto pending = persistence["refinement_pending"].GetUint64();
                        const auto failed = persistence["refinement_failed"].GetUint64();
                        const String message = failed ? "Preview ready; original texture refinement failed; save is blocked"
                            : pending ? "Preview ready; refining original textures (" + std::to_string(pending) + " pending)"
                                      : "Preview ready; original textures ready";
                        status["message"].SetString(message.data(), static_cast<rapidjson::SizeType>(message.size()), allocator);
                    }
                    rapidjson::StringBuffer buffer;
                    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                    status.Accept(writer);
                    _control_response.assign(buffer.GetString(), buffer.GetSize());
                }
            }
            else if (std::strcmp(method, "save_assets") == 0)
            {
                rapidjson::Document status;
                const auto status_json = _control->StatusJson();
                status.Parse(status_json.c_str());
                if (!_session || _full_sync_metrics._active || !status.IsObject() || !status.HasMember("state")
                    || !status["state"].IsString() || std::strcmp(status["state"].GetString(), "syncing") == 0
                    || std::strcmp(status["state"].GetString(), "analyzing") == 0)
                    return {false, nullptr, "control_busy", "Blender Link is busy"};
                if (!_session->SaveAssets(_control_response, _control_error))
                    return {false, nullptr, "asset_save_failed", _control_error.c_str()};
            }
            else if (std::strcmp(method, "analysis") == 0)
            {
                if (!_control->AnalysisJson(arguments, _control_response, _control_error))
                    return {false, nullptr, "analysis_unavailable", _control_error.c_str()};
            }
            else if (std::strcmp(method, "analysis_summary") == 0 || std::strcmp(method, "query_materials") == 0
                || std::strcmp(method, "inspect_material") == 0 || std::strcmp(method, "query_material_references") == 0)
            {
                if (!_control->DetailedAnalysisJson(method, arguments, _control_response, _control_error))
                {
                    const char* code = "invalid_arguments";
                    for (const auto* candidate : {"analysis_incomplete", "detailed_analysis_unavailable", "stale_analysis_revision",
                                                 "unknown_material_id", "unknown_identity_id", "unknown_opportunity", "response_too_large"})
                    {
                        if (_control_error.starts_with(candidate))
                        {
                            code = candidate;
                            break;
                        }
                    }
                    return {false, nullptr, code, _control_error.c_str()};
                }
            }
            else
            {
                if (_session && (std::strcmp(method, "sync") == 0 || std::strcmp(method, "analyze") == 0))
                {
                    rapidjson::Document persistence;
                    const auto persistence_json = _session->PersistenceStatusJson();
                    persistence.Parse(persistence_json.c_str());
                    if (persistence.IsObject() && persistence.HasMember("saving") && persistence["saving"].IsBool()
                        && persistence["saving"].GetBool())
                        return {false, nullptr, "control_busy", "Blender Link is saving assets"};
                }
                if (!_control->Request(method, arguments, _control_response, _control_error))
                    return {false, nullptr, "control_unavailable", _control_error.c_str()};
                if (!_server->QueueControlRequest(connection._epoch, _control_response))
                {
                    _control->TransportFailed("Connection changed or the control queue is full");
                    return {false, nullptr, "control_unavailable", "Connection changed or the control queue is full"};
                }
            }
            return {true, _control_response.c_str(), nullptr, nullptr};
        }
        catch (...)
        {
            try
            {
                if (_control)
                    _control->TransportFailed("Blender Link control operation failed");
            }
            catch (...) {}
            return {false, nullptr, "blender_link_failed", "Blender Link control operation failed"};
        }
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleStatus(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("status", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleAnalyze(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("analyze", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleSync(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("sync", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleSaveAssets(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("save_assets", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleAnalysis(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("analysis", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleAnalysisSummary(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("analysis_summary", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleQueryMaterials(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("query_materials", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleInspectMaterial(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("inspect_material", arguments_json) : PluginAutomationCallResult{};
    }

    PluginAutomationCallResult AILU_PLUGIN_CALL BlenderLiveLinkPlugin::HandleQueryReferences(void* user_data, const char* arguments_json) noexcept
    {
        const auto plugin = static_cast<BlenderLiveLinkPlugin*>(user_data);
        return plugin ? plugin->InvokeControl("query_material_references", arguments_json) : PluginAutomationCallResult{};
    }

    void BlenderLiveLinkPlugin::Tick(f32) noexcept
    try
    {
        if (!_host || !_server)
            return;
        if (_session)
        {
            const auto connection = _server->ConnectionState();
            if (_deferred_sync_end && (!connection._connected || connection._epoch != _deferred_sync_end->_connection_epoch))
            {
                _deferred_sync_end.reset();
                _session->Clear();
            }
            _session->TickPreviewTextures();
            _session->TickPersistence();
        }
        if (_control)
        {
            _control->RefreshConnection(_server->ConnectionState());
            _control->Tick();
        }
        const auto tick_start = std::chrono::steady_clock::now();
        if (_diagnostics)
            _diagnostics->TickBoundary(_server->SnapshotDiagnostics());
        bool had_commands = false;
        u32 tick_max_budget_ms = _full_sync_metrics._active ? _full_sync_budget_ms : 4u;
        LiveLinkCommand command{};
        while (true)
        {
            if (_deferred_sync_end)
            {
                if (_session->PreviewMaterialsPending())
                    break;
                command = std::move(*_deferred_sync_end);
                _deferred_sync_end.reset();
            }
            else if (!_server->TryPopCommand(command))
                break;
            if (command._type == ELiveLinkCommandType::kMessage
                && command._message_type == static_cast<unsigned short>(ELiveLinkMessageType::kFullSyncEnd)
                && _session->PreviewMaterialsPending())
            {
                _deferred_sync_end = std::move(command);
                break;
            }
            had_commands = true;
            tick_max_budget_ms = std::max(tick_max_budget_ms, _full_sync_metrics._active ? _full_sync_budget_ms : 4u);
            switch (command._type)
            {
            case ELiveLinkCommandType::kClientConnected:
                _host->LogInfo("[BlenderLiveLink] Client connected");
                break;
            case ELiveLinkCommandType::kClientDisconnected:
                _host->LogInfo("[BlenderLiveLink] Client disconnected");
                if (_progress_active) ReportProgress("Disconnected before Full Sync completed", EPluginProgressState::kFailed);
                _full_sync_metrics._active = false;
                if (_diagnostics)
                {
                    _diagnostics->UpdateQueue(_server->SnapshotDiagnostics());
                    _diagnostics->Finish("incomplete", "client_disconnected");
                }
                _session->Apply(command);
                break;
            case ELiveLinkCommandType::kClientRejected:
                _host->LogWarning("[BlenderLiveLink] Rejected additional client; only one client is supported");
                break;
            case ELiveLinkCommandType::kHelloAccepted:
                _host->LogInfo("[BlenderLiveLink] Protocol v1 accepted");
                break;
            case ELiveLinkCommandType::kProtocolRejected:
                _host->LogWarning("[BlenderLiveLink] Client protocol version mismatch");
                break;
            case ELiveLinkCommandType::kMessage:
            {
                if (_control)
                {
                    _control->RefreshConnection(_server->ConnectionState());
                    if (_control->HandleMessage(command))
                        break;
                }
                const auto message_type = command._message_type;
                const bool is_sync_begin = message_type
                    == static_cast<unsigned short>(ELiveLinkMessageType::kFullSyncBegin);
                const bool is_sync_end = message_type
                    == static_cast<unsigned short>(ELiveLinkMessageType::kFullSyncEnd);
                if (is_sync_begin)
                {
                    if (_diagnostics)
                        _diagnostics->Begin(command);
                    if (_progress_active) ReportProgress("Replaced by a new Full Sync", EPluginProgressState::kCancelled);
                    _progress_completed = 0;
                    _progress_failed = false;
                    ReportProgress("Receiving Blender data", EPluginProgressState::kBegin);
                    _full_sync_metrics = {};
                    _full_sync_metrics._active = true;
                    tick_max_budget_ms = std::max(tick_max_budget_ms, _full_sync_budget_ms);
                    _full_sync_metrics._started = std::chrono::steady_clock::now();
                }
                const auto apply_start = std::chrono::steady_clock::now();
                const auto queue_wait_us = command._queued_at.time_since_epoch().count() == 0
                    ? 0ull : static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::microseconds>(
                        apply_start - command._queued_at).count());
                if (_diagnostics)
                    _diagnostics->BeforeApply(command);
                {
                    PROFILE_BLOCK_CPU("BlenderLiveLink::Apply");
                    CpuDiagnosticScope diagnostic_scope("live_link.apply", command._payload.size());
                    _session->Apply(command);
                }
                if (_control)
                    _control->ObserveApply(command, _session->LastApplySucceeded());
                if (_progress_active)
                {
                    _progress_failed |= !_session->LastApplySucceeded();
                    if (!_session->LastApplySucceeded())
                    {
                        const std::string failure = "[BlenderLiveLink] Apply failed: type=" + std::to_string(message_type)
                            + ", sequence=" + std::to_string(command._sequence);
                        _host->LogWarning(failure.c_str());
                    }
                    if (!is_sync_begin && !is_sync_end) ++_progress_completed;
                    const char* stage = message_type == 20u ? "Applying mesh" : message_type == 21u ? "Applying material"
                        : message_type == 12u ? "Applying object" : "Receiving Blender data";
                    const std::string message = std::string(stage) + " (" + std::to_string(_progress_completed) + " packets applied)";
                    ReportProgress(message.c_str(), EPluginProgressState::kRunning);
                }
                const auto apply_us = static_cast<unsigned long long>(
                    std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - apply_start).count());
                if (_diagnostics)
                    _diagnostics->AfterApply(command, _session->LastApplySucceeded(), apply_us, queue_wait_us);
                if (apply_us >= 50000u)
                {
                    const std::string slow_log = "[BlenderLiveLink] Slow Apply: type=" + std::to_string(message_type)
                        + ", sequence=" + std::to_string(command._sequence)
                        + ", payload_bytes=" + std::to_string(command._payload.size())
                        + ", receive_ms=" + std::to_string(command._receive_us / 1000.0)
                        + ", queue_wait_ms=" + std::to_string(queue_wait_us / 1000.0)
                        + ", apply_ms=" + std::to_string(apply_us / 1000.0);
                    _host->LogWarning(slow_log.c_str());
                }
                if (_full_sync_metrics._active && message_type < _full_sync_metrics._counts.size())
                {
                    auto& metrics = _full_sync_metrics;
                    ++metrics._counts[message_type];
                    metrics._payload_bytes[message_type] += command._payload.size();
                    metrics._receive_us += command._receive_us;
                    metrics._queue_wait_us += queue_wait_us;
                    metrics._apply_us += apply_us;
                    metrics._apply_by_type_us[message_type] += apply_us;
                }
                if (command._message_type == static_cast<unsigned short>(ELiveLinkMessageType::kObjectUpsert)
                    && !_session->LastObjectUpsertSucceeded())
                {
                    const std::string result = std::string("[BlenderLiveLink] ObjectUpsert failed: parented=")
                        + (_session->LastObjectReparentSucceeded() ? "true" : "false")
                        + ", tracked=" + std::to_string(_session->TrackedEntityCount())
                        + ", " + _session->LastObjectReparentDiagnostic();
                    _host->LogWarning(result.c_str());
                }
                if (is_sync_end && _full_sync_metrics._active)
                {
                    const auto elapsed_us = static_cast<unsigned long long>(
                        std::chrono::duration_cast<std::chrono::microseconds>(
                            std::chrono::steady_clock::now() - _full_sync_metrics._started).count());
                    const auto& metrics = _full_sync_metrics;
                    std::string summary = "[BlenderLiveLink] FullSync import: total_ms="
                        + std::to_string(elapsed_us / 1000.0) + ", receive_ms="
                        + std::to_string(metrics._receive_us / 1000.0) + ", queue_wait_ms="
                        + std::to_string(metrics._queue_wait_us / 1000.0) + ", apply_ms="
                        + std::to_string(metrics._apply_us / 1000.0);
                    const std::array<unsigned short, 12u> message_types{10u, 11u, 12u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 31u, 32u};
                    for (const unsigned short type : message_types)
                    {
                        summary += ", type" + std::to_string(type) + "="
                            + std::to_string(metrics._counts[type]) + "/"
                            + std::to_string(metrics._payload_bytes[type]) + "B/"
                            + std::to_string(metrics._apply_by_type_us[type] / 1000.0) + "ms";
                    }
                    _host->LogInfo(summary.c_str());
                    _full_sync_metrics._active = false;
                    ReportProgress(_progress_failed ? "Full Sync completed with apply failures; see log" : "Full Sync completed",
                        _progress_failed ? EPluginProgressState::kFailed : EPluginProgressState::kCompleted);
                }
                break;
            }
            case ELiveLinkCommandType::kQueueOverflow:
                if (_control)
                    _control->TransportFailed("Receive queue overflow; reconnect and Full Sync required");
                _host->LogWarning("[BlenderLiveLink] Incoming queue limit reached; reconnect and full sync required");
                if (_progress_active) ReportProgress("Receive queue overflow; reconnect and Full Sync required", EPluginProgressState::kFailed);
                _full_sync_metrics._active = false;
                if (_diagnostics)
                {
                    _diagnostics->UpdateQueue(_server->SnapshotDiagnostics());
                    _diagnostics->Finish("failed", "receive_queue_overflow");
                }
                _session->Apply(command);
                break;
            }
            // Yield after Begin and between bounded batches so the Editor can display progress.
            if (command._type == ELiveLinkCommandType::kMessage
                && command._message_type == static_cast<unsigned short>(ELiveLinkMessageType::kFullSyncBegin)) break;
            const auto budget_ms = _full_sync_metrics._active ? _full_sync_budget_ms : 4u;
            if (std::chrono::steady_clock::now() - tick_start >= std::chrono::milliseconds(budget_ms)) break;
        }
        if (_diagnostics)
            _diagnostics->TickFinished(static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - tick_start).count()), tick_max_budget_ms, had_commands);
    }
    catch (...)
    {
        if (_host)
            _host->LogError("[BlenderLiveLink] Tick failed; reconnect and Full Sync required");
        if (_progress_active)
            ReportProgress("Import failed; reconnect and Full Sync required", EPluginProgressState::kFailed);
        _full_sync_metrics._active = false;
        try
        {
            if (_control)
                _control->TransportFailed("Import failed; reconnect and Full Sync required");
        }
        catch (...) {}
    }
}

AILU_PLUGIN_EXPORT Ailu::u32 AILU_PLUGIN_CALL AiluPluginGetApiVersion() noexcept
{
    return Ailu::kPluginApiVersion;
}

AILU_PLUGIN_EXPORT const Ailu::PluginDescriptor* AILU_PLUGIN_CALL AiluPluginGetDescriptor() noexcept
{
    return &Ailu::s_descriptor;
}

AILU_PLUGIN_EXPORT Ailu::IPlugin* AILU_PLUGIN_CALL AiluPluginCreate() noexcept
{
    return new (std::nothrow) Ailu::BlenderLiveLinkPlugin;
}

AILU_PLUGIN_EXPORT void AILU_PLUGIN_CALL AiluPluginDestroy(Ailu::IPlugin* plugin) noexcept
{
    delete plugin;
}
