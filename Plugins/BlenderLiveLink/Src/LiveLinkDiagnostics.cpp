#include <chrono>
#include "LiveLinkDiagnostics.h"
#include "LiveLinkProtocol.h"
#include "Framework/Common/Log.h"
#include "Framework/Math/Guid.h"
#include <document.h>
#include <stringbuffer.h>
#include <writer.h>
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <stdexcept>

namespace Ailu
{
    namespace
    {
        std::string Environment(const char *name)
        {
            char *value = nullptr;
            size_t size = 0u;
            _dupenv_s(&value, &size, name);
            const std::string result = value ? value : "";
            std::free(value);
            return result;
        }
        std::string UtcNow()
        {
            SYSTEMTIME time{};
            GetSystemTime(&time);
            char text[40]{};
            sprintf_s(text, "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", time.wYear, time.wMonth, time.wDay,
                time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
            return text;
        }
        std::string BoundedText(std::string_view value, size_t max_bytes)
        {
            size_t size = std::min(value.size(), max_bytes);
            if (size < value.size())
            {
                while (size != 0u && (static_cast<unsigned char>(value[size]) & 0xc0u) == 0x80u)
                    --size;
            }
            return std::string(value.substr(0u, size));
        }
        std::string Field(const rapidjson::Value &document, const char *name, size_t max_bytes)
        {
            if (!document.IsObject())
                return {};
            const auto field = document.FindMember(name);
            return field != document.MemberEnd() && field->value.IsString()
                ? BoundedText(std::string_view(field->value.GetString(), field->value.GetStringLength()), max_bytes) : std::string{};
        }
        u64 Elapsed(std::chrono::steady_clock::time_point start)
        {
            return static_cast<u64>(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now() - start).count()));
        }
    }

    LiveLinkDiagnostics::~LiveLinkDiagnostics()
    {
        Finish(_end_applied && !_failed ? "completed" : "incomplete", "plugin_unloaded_before_next_tick");
    }

    void LiveLinkDiagnostics::Begin(const LiveLinkCommand &command) noexcept
    {
        Finish(_end_applied_us ? (_failed ? "failed" : "completed") : "cancelled", "replaced_by_begin");
        try
        {
            if (Environment("AILU_BLENDER_DIAGNOSTICS") == "0")
                return;
            _collector = {};
            _message_types.clear();
            _queue = {};
            _end_applied_us = _maintenance_boundary_us = _receive_us = _queue_wait_us = 0u;
            _begin_applied = _end_applied = _failed = false;
            _has_expensive_checkpoint = false;
            rapidjson::Document document;
            document.Parse(reinterpret_cast<const char *>(command._payload.data()), command._payload.size());
            _run_id = Field(document, "run_id", 81u);
            _matched_run_id = !_run_id.empty() && document["run_id"].GetStringLength() <= 80u
                && _run_id.size() <= 80u && std::all_of(_run_id.begin(), _run_id.end(), [](unsigned char ch)
            {
                return std::isalnum(ch) || ch == '-' || ch == '_';
            });
            if (!_matched_run_id)
                _run_id = Guid::Generate().ToString();
            _session_guid = Field(document, "session_guid", 80u);
            _mode = Field(document, "mode", 32u);
            if (_mode.empty())
                _mode = Environment("AILU_BLENDER_DIAGNOSTICS_MODE");
            if (_mode.empty())
                _mode = "unavailable";
            _mode = BoundedText(_mode, 32u);
            const auto directory = Environment("AILU_BLENDER_DIAGNOSTICS_DIR");
            const auto root = directory.empty() ? std::filesystem::current_path() / "Saved/Diagnostics/BlenderLiveLink"
                                               : std::filesystem::u8path(directory);
            _output_path = root / _run_id / "engine_summary.json";
            _started = std::chrono::steady_clock::now();
            _received = command._received_at.time_since_epoch().count() ? command._received_at : command._queued_at;
            _last_write = {};
            _status = "running";
            _reason.clear();
            _start_utc = UtcNow();
            _end_utc.clear();
            _active = true;
            _previous_collector = CpuDiagnosticCollector::Activate(&_collector);
            _collector.SetCheckpoint([](void *context) noexcept { static_cast<LiveLinkDiagnostics *>(context)->Write(); }, this);
            Write(true);
            LOG_INFO("[BlenderLiveLink] Diagnostics run_id={}, path={}", _run_id, _output_path.string());
        }
        catch (...)
        {
            Finish("incomplete", "diagnostic_initialization_failed");
        }
    }

    void LiveLinkDiagnostics::BeforeApply(const LiveLinkCommand &command) noexcept
    {
        if (!_active || _end_applied_us != 0u)
            return;
        try
        {
            std::string resource;
            if (command._message_type == 20u || command._message_type == 24u || command._message_type == 32u)
                resource.assign(command._payload.begin(), command._payload.begin() + std::min<size_t>(36u, command._payload.size()));
            else if (command._payload.size() <= 65536u)
            {
                rapidjson::Document document;
                document.Parse(reinterpret_cast<const char *>(command._payload.data()), command._payload.size());
                resource = Field(document, "name", 512u);
                if (resource.empty())
                    resource = Field(document, "material_guid", 512u);
                if (resource.empty())
                    resource = Field(document, "guid", 512u);
            }
            _collector.SetResource(std::move(resource), command._sequence);
            _collector.Enter("live_link.apply");
            if (!_has_expensive_checkpoint && (command._message_type == 20u || command._message_type == 21u
                || command._message_type == 24u || command._message_type == 26u || command._message_type == 32u))
            {
                _has_expensive_checkpoint = true;
                Write(true);
            }
        }
        catch (...) {}
    }

    void LiveLinkDiagnostics::AfterApply(const LiveLinkCommand &command, bool success, u64 apply_us, u64 queue_wait_us) noexcept
    {
        if (!_active || _end_applied_us != 0u)
            return;
        try
        {
            _failed |= !success;
            if (!success)
                CpuDiagnosticCollector::Count("apply_failures");
            // Reserve capacity for every normal Apply kind even if unknown kinds arrive before its first packet.
            static constexpr std::array<unsigned short, 13u> kKnownMessageKinds{10u, 11u, 12u, 13u, 20u, 21u, 22u, 23u, 24u, 25u, 26u, 31u, 32u};
            static constexpr size_t kMaxMetricKinds = 64u;
            const bool known_kind = std::find(kKnownMessageKinds.begin(), kKnownMessageKinds.end(), command._message_type) != kKnownMessageKinds.end();
            if (_message_types.contains(command._message_type) || known_kind || _message_types.size() < kMaxMetricKinds - kKnownMessageKinds.size())
            {
                auto &type = _message_types[command._message_type];
                ++type._count;
                type._bytes += command._payload.size();
                type._total_us += apply_us;
                type._max_us = std::max(type._max_us, apply_us);
            }
            else
            {
                CpuDiagnosticCollector::Count("diagnostic.message_types.dropped_packets");
                CpuDiagnosticCollector::Count("diagnostic.message_types.dropped_payload_bytes", command._payload.size());
            }
            _receive_us += command._receive_us;
            _queue_wait_us += queue_wait_us;
            if (command._message_type == 10u)
                _begin_applied = success;
            if (command._message_type == 11u)
            {
                _end_applied = success;
                _end_applied_us = Elapsed(_started);
                _status = "awaiting_maintenance";
                Write(true);
            }
            else
                Write();
        }
        catch (...) {}
    }

    void LiveLinkDiagnostics::TickBoundary(const LiveLinkCommandQueue::Diagnostics &queue) noexcept
    {
        if (!_active)
            return;
        _queue = queue;
        if (_end_applied_us)
        {
            _maintenance_boundary_us = Elapsed(_started);
            Finish(_failed || !_end_applied ? "failed" : "completed", _failed ? "apply_failure" : "end_applied_next_tick_boundary");
        }
        else
            Write();
    }

    void LiveLinkDiagnostics::TickFinished(u64 duration_us, u32 budget_ms, bool had_commands) noexcept
    {
        if (!_active)
            return;
        _collector.Record("live_link.tick", duration_us);
        CpuDiagnosticCollector::Count(had_commands ? "ticks_with_commands" : "ticks_without_commands");
        if (duration_us > budget_ms * 1000ull)
        {
            CpuDiagnosticCollector::Count("tick_budget_overshoots");
            CpuDiagnosticCollector::Count("tick_budget_overshoot_us", duration_us - budget_ms * 1000ull);
        }
    }

    void LiveLinkDiagnostics::Finish(const char *status, const char *reason) noexcept
    {
        if (!_active)
            return;
        try
        {
            if (_end_applied_us && std::string_view(status) == "incomplete")
                status = _failed || !_end_applied ? "failed" : "completed";
            _status = status;
            _reason = reason;
            _end_utc = UtcNow();
            Write(true);
        }
        catch (...) {}
        _collector.SetCheckpoint(nullptr, nullptr);
        CpuDiagnosticCollector::Activate(_previous_collector);
        _previous_collector = nullptr;
        _active = false;
    }

    void LiveLinkDiagnostics::Write(bool force) noexcept
    {
        if (!_active || (!force && Elapsed(_last_write) < 5000000u))
            return;
        _last_write = std::chrono::steady_clock::now();
        try
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            const auto text = [&writer](const char *key, const std::string &value)
            {
                writer.Key(key);
                writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
            };
            const auto number = [&writer](const char *key, u64 value) { writer.Key(key); writer.Uint64(value); };
            const auto boolean = [&writer](const char *key, bool value) { writer.Key(key); writer.Bool(value); };
            writer.StartObject();
            number("schema_version", 1u);
            text("run_id", _run_id);
            text("source_session_guid", _session_guid);
            text("mode", _mode);
            text("status", _status);
            text("reason", _reason);
            text("start_utc", _start_utc);
            text("end_utc", _end_utc);
            number("host_pid", GetCurrentProcessId());
            boolean("matched_run_id", _matched_run_id);
            boolean("apply_failure_observed", _failed);
            number("wall_us", Elapsed(_started));
            text("completion_definition", "completed means successful Engine-applied FullSyncEnd; optional maintenance boundary is separately reported");
            text("last_entered_phase", _collector.CurrentPhase());
            text("current_resource", BoundedText(_collector.Resource(), 512u));
            number("current_sequence", _collector.Sequence());
            writer.Key("boundaries");
            writer.StartObject();
            boolean("begin_applied", _begin_applied);
            boolean("end_applied", _end_applied);
            writer.Key("receive_complete_to_begin_apply_us");
            if (_received.time_since_epoch().count())
                writer.Uint64(static_cast<u64>(std::max<int64_t>(0,
                    std::chrono::duration_cast<std::chrono::microseconds>(_started - _received).count())));
            else
                writer.Null();
            writer.Key("end_applied_us");
            if (_end_applied_us)
                writer.Uint64(_end_applied_us);
            else
                writer.Null();
            writer.Key("next_tick_maintenance_boundary_us");
            if (_maintenance_boundary_us)
                writer.Uint64(_maintenance_boundary_us);
            else
                writer.Null();
            writer.EndObject();
            writer.Key("phases");
            writer.StartObject();
            for (const auto &[name, phase] : _collector.Phases())
            {
                writer.Key(name.c_str());
                writer.StartObject();
                number("count", phase._count);
                number("total_us", phase._total_us);
                number("max_us", phase._max_us);
                number("bytes", phase._bytes);
                text("semantics", "inclusive_wall");
                writer.EndObject();
            }
            writer.EndObject();
            writer.Key("counters");
            writer.StartObject();
            for (const auto &[name, value] : _collector.Counters())
                number(name.c_str(), value);
            writer.EndObject();
            const auto dropped_types = _collector.Counters().find("diagnostic.message_types.dropped_packets");
            boolean("message_type_metrics_complete", dropped_types == _collector.Counters().end() || dropped_types->second == 0u);
            writer.Key("message_types");
            writer.StartObject();
            for (const auto &[type, phase] : _message_types)
            {
                writer.Key(std::to_string(type).c_str());
                writer.StartObject();
                number("count", phase._count);
                number("bytes", phase._bytes);
                number("apply_us", phase._total_us);
                number("max_apply_us", phase._max_us);
                writer.EndObject();
            }
            writer.EndObject();
            writer.Key("queue");
            writer.StartObject();
            // Every accepted Begin was pushed, so a real process-lifetime snapshot has a nonzero count highwater.
            const bool queue_sampled = _queue._highwater_count != 0u;
            const auto queue_number = [&writer, queue_sampled](const char *key, u64 value)
            {
                writer.Key(key);
                if (queue_sampled)
                    writer.Uint64(value);
                else
                    writer.Null();
            };
            boolean("available", queue_sampled);
            text("counter_scope", "server_process_lifetime; no reset at applied Begin because current-run packets may already be queued");
            queue_number("queued_count", _queue._queued_count);
            queue_number("queued_bytes", _queue._queued_bytes);
            queue_number("highwater_count", _queue._highwater_count);
            queue_number("highwater_bytes", _queue._highwater_bytes);
            queue_number("receiver_capacity_wait_count", _queue._capacity_wait_count);
            queue_number("receiver_capacity_wait_us", _queue._capacity_wait_us);
            queue_number("receiver_capacity_wait_max_us", _queue._capacity_wait_max_us);
            queue_number("coalesced", _queue._coalesced);
            queue_number("overflows", _queue._overflows);
            number("per_message_queue_wait_sum_us", _queue_wait_us);
            number("per_message_receive_wall_sum_us", _receive_us);
            text("semantics", "queue excludes popped in-flight Apply; waits are cumulative overlapping wall; receive includes producer/socket idle");
            writer.EndObject();
            writer.Key("slow_items");
            writer.StartArray();
            for (const auto &item : _collector.SlowItems())
            {
                writer.StartObject();
                text("kind", item._phase);
                text("resource", BoundedText(item._resource, 512u));
                number("sequence", item._sequence);
                number("duration_us", item._duration_us);
                number("bytes", item._bytes);
                text("reason", "inclusive_wall_top10");
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("limitations");
            writer.StartArray();
            writer.String("Nested scopes overlap and must not be added; CPU time, worker attribution and GPU completion unavailable in this collector.");
            writer.String("Marked Main-thread operations include normal Editor upkeep during this window; only per-message Apply windows are directly linked work.");
            writer.String("Next Tick is an observable Main maintenance boundary, not proof every deferred maintenance task or GPU upload has completed.");
            writer.String("Partial reports update at safe scope/message boundaries; a blocking operation cannot emit a heartbeat until another safe boundary.");
            writer.String("last_entered_phase is the most recently entered safe checkpoint, retained after scope exit; "
                          "it does not prove an operation is still running.");
            writer.String("Scopes spanning collector activation, deactivation or replacement are omitted; "
                          "unrelated worker threads never inherit run attribution.");
            writer.String("Telemetry strings are bounded in bytes: source_session_guid 80, mode 32, resource 512; "
                          "message kinds are capped at 64 with explicit drop counters.");
            writer.EndArray();
            writer.EndObject();
            std::error_code error;
            std::filesystem::create_directories(_output_path.parent_path(), error);
            if (error)
                throw std::runtime_error("create diagnostic directory failed");
            auto temporary_path = _output_path;
            temporary_path += ".tmp";
            {
                std::ofstream stream(temporary_path, std::ios::binary | std::ios::trunc);
                stream.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
                stream.close();
                if (!stream)
                    throw std::runtime_error("write diagnostic report failed");
            }
            if (!MoveFileExW(temporary_path.c_str(), _output_path.c_str(), MOVEFILE_REPLACE_EXISTING))
                throw std::runtime_error("replace diagnostic report failed");
        }
        catch (...)
        {
            try { LOG_WARNING("[BlenderLiveLink] Failed to write diagnostic report; synchronization continues"); }
            catch (...) {}
        }
    }
}
