#include "LiveLinkControl.h"
#include "LiveLinkProtocol.h"
#include "Framework/Math/Guid.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <stringbuffer.h>
#include <writer.h>

namespace Ailu
{
    namespace
    {
        constexpr size_t kMaxAnalysisBytes = 64u * 1024u * 1024u;
        constexpr size_t kMaxAnalysisRows = 200000u;
        constexpr size_t kMaxAnalysisObjects = 50000u;
        constexpr size_t kMaxDetailRecords = 200000u;
        constexpr size_t kMaxResponseBytes = 1024u * 1024u;
        constexpr size_t kMaxDetailBytes = 256u * 1024u;

        std::string ReadText(const rapidjson::Value& value, const char* key, size_t limit, bool required = true)
        {
            if (!value.IsObject())
                throw std::runtime_error("Expected analysis object");
            const auto found = value.FindMember(key);
            if (found == value.MemberEnd() && !required)
                return {};
            if (found == value.MemberEnd() || !found->value.IsString() || found->value.GetStringLength() > limit)
                throw std::runtime_error("Invalid or oversized analysis string");
            const std::string_view text(found->value.GetString(), found->value.GetStringLength());
            if (text.find('\0') != std::string_view::npos)
                throw std::runtime_error("Analysis strings cannot contain null bytes");
            return std::string(text);
        }

        const rapidjson::Value& ReadArray(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject())
                throw std::runtime_error("Expected analysis object");
            const auto found = value.FindMember(key);
            if (found == value.MemberEnd() || !found->value.IsArray())
                throw std::runtime_error("Expected analysis array");
            return found->value;
        }

        using JsonWriter = rapidjson::Writer<rapidjson::StringBuffer>;

        void Text(JsonWriter& writer, const char* key, const std::string& value)
        {
            writer.Key(key);
            writer.String(value.data(), static_cast<rapidjson::SizeType>(value.size()));
        }

        const rapidjson::Value& ReadObject(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject())
                throw std::runtime_error("Expected analysis object");
            const auto found = value.FindMember(key);
            if (found == value.MemberEnd() || !found->value.IsObject())
                throw std::runtime_error("Expected analysis object");
            return found->value;
        }

        u64 ReadCount(const rapidjson::Value& value, const char* key)
        {
            if (!value.IsObject())
                throw std::runtime_error("Expected analysis object");
            const auto found = value.FindMember(key);
            if (found == value.MemberEnd() || !found->value.IsUint64())
                throw std::runtime_error("Expected nonnegative analysis integer");
            return found->value.GetUint64();
        }

        std::string ReadId(const rapidjson::Value& value, const char* key)
        {
            auto result = ReadText(value, key, 256u);
            if (result.empty())
                throw std::runtime_error("Analysis identity cannot be empty");
            return result;
        }

        void ValidateMetadata(const rapidjson::Value& value, size_t depth = 0u)
        {
            if (depth > 32u)
                throw std::runtime_error("Analysis JSON nesting exceeds 32");
            if (value.IsString())
            {
                if (value.GetStringLength() > 8192u || std::string_view(value.GetString(), value.GetStringLength()).find('\0') != std::string_view::npos)
                    throw std::runtime_error("Invalid or oversized detailed analysis string");
            }
            else if (value.IsObject())
            {
                std::unordered_set<std::string> keys;
                for (const auto& member : value.GetObject())
                {
                    if (member.name.GetStringLength() > 128u || !keys.emplace(member.name.GetString(), member.name.GetStringLength()).second)
                        throw std::runtime_error("Duplicate or oversized detailed analysis field");
                    ValidateMetadata(member.value, depth + 1u);
                }
            }
            else if (value.IsArray())
            {
                if (value.Size() > kMaxDetailRecords)
                    throw std::runtime_error("Detailed analysis array exceeds record limit");
                for (const auto& item : value.GetArray())
                    ValidateMetadata(item, depth + 1u);
            }
            else if (value.IsDouble() && !std::isfinite(value.GetDouble()))
                throw std::runtime_error("Detailed analysis number must be finite");
        }

        void ValidateReasons(const rapidjson::Value& reasons, bool objects)
        {
            if (!reasons.IsArray() || reasons.Size() > 4096u)
                throw std::runtime_error("Invalid detailed reason list");
            for (const auto& reason : reasons.GetArray())
            {
                if (objects)
                    (void)ReadId(reason, "code");
                else if (!reason.IsString() || reason.GetStringLength() == 0u || reason.GetStringLength() > 128u)
                    throw std::runtime_error("Invalid detailed reason code");
            }
        }

        void ValidateTextList(const rapidjson::Value& value, size_t count, size_t bytes)
        {
            if (!value.IsArray() || value.Size() > count)
                throw std::runtime_error("Invalid or oversized detailed text list");
            for (const auto& text : value.GetArray())
            {
                if (!text.IsString() || text.GetStringLength() > bytes)
                    throw std::runtime_error("Invalid or oversized detailed text");
            }
        }

        std::string Lower(std::string value)
        {
            for (auto& character : value)
                character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
            return value;
        }

        bool ContainsReason(const rapidjson::Value& reasons, const std::string& code)
        {
            return std::any_of(reasons.Begin(), reasons.End(), [&](const auto& value)
            {
                return std::string_view(value.GetString(), value.GetStringLength()) == code;
            });
        }
    }

    LiveLinkControl::DetailedSnapshot::DetailedSnapshot()
    {
        _data.SetObject();
        auto& allocator = _data.GetAllocator();
        _data.AddMember("summary", rapidjson::Value(rapidjson::kNullType), allocator);
        _data.AddMember("materials", rapidjson::Value(rapidjson::kArrayType), allocator);
        _data.AddMember("bindings", rapidjson::Value(rapidjson::kArrayType), allocator);
        _data.AddMember("identities", rapidjson::Value(rapidjson::kArrayType), allocator);
    }

    bool LiveLinkControl::Busy() const noexcept
    {
        return !_request_id.empty() || _external_sync;
    }

    void LiveLinkControl::ClearPending()
    {
        _pending_rows.clear();
        _pending_object_rows.clear();
        _pending_details.reset();
        _pending_counts = {};
        _pending_bytes = 0u;
        _next_chunk = 0u;
        _analysis_started = false;
        _pending_scene.clear();
        _pending_source_path.clear();
    }

    void LiveLinkControl::Fail(const char* message)
    {
        ClearPending();
        _rows.clear();
        _details.reset();
        _counts = {};
        _has_completed_analysis = false;
        ++_analysis_revision;
        _request_id.clear();
        _action.clear();
        _requested_sync_mode.clear();
        _active_sync_mode.clear();
        _sync_started = false;
        _sync_failed = false;
        _external_sync = false;
        _state = _connection._connected ? "failed" : "disconnected";
        _error = message;
        _message = message;
        ++_revision;
    }

    void LiveLinkControl::TransportFailed(const char* message)
    {
        Fail(message);
    }

    void LiveLinkControl::RefreshConnection(const LiveLinkConnectionState& connection)
    {
        if (_connection._epoch == connection._epoch && _connection._connected == connection._connected
            && _connection._control_supported == connection._control_supported
            && _connection._sync_modes_supported == connection._sync_modes_supported)
            return;
        const bool new_session = _connection._epoch != connection._epoch || _connection._connected != connection._connected;
        _connection = connection;
        if (new_session)
        {
            ClearPending();
            _rows.clear();
            _details.reset();
            _counts = {};
            _has_completed_analysis = false;
            _scene_name.clear();
            _request_id.clear();
            _action.clear();
            _requested_sync_mode.clear();
            _active_sync_mode.clear();
            _last_sync_mode.clear();
            _sync_started = _sync_failed = _external_sync = false;
            ++_analysis_revision;
        }
        _state = connection._connected ? "idle" : "disconnected";
        _error.clear();
        _message = !connection._connected ? "Blender is disconnected" : connection._control_supported
            ? "Connected; waiting for Analyze or Sync" : "Waiting for a client supporting manual_control_v1";
        ++_revision;
    }

    void LiveLinkControl::Tick()
    {
        if (_action == "analyze" && std::chrono::steady_clock::now() - _last_progress > std::chrono::seconds(60))
            Fail("Analysis timed out; retry Analyze");
    }

    bool LiveLinkControl::Request(const char* action, std::string& response, std::string& error)
    {
        rapidjson::Document arguments;
        arguments.SetObject();
        return Request(action, arguments, response, error);
    }

    bool LiveLinkControl::Request(const char* action, const rapidjson::Value& arguments, std::string& response, std::string& error)
    {
        if (!_connection._connected || !_connection._control_supported)
        {
            error = "No connected Blender client supporting manual_control_v1";
            return false;
        }
        if (Busy())
        {
            error = "Blender Link is busy";
            return false;
        }
        if (!action || (std::string_view(action) != "analyze" && std::string_view(action) != "sync"))
        {
            error = "Unknown Blender control action";
            return false;
        }
        const bool is_sync = std::string_view(action) == "sync";
        if (!arguments.IsObject() || (is_sync ? arguments.MemberCount() > 1u : !arguments.ObjectEmpty())
            || (is_sync && !arguments.ObjectEmpty() && !arguments.HasMember("mode")))
        {
            error = "Sync accepts only an optional mode; Analyze accepts no arguments";
            return false;
        }
        std::string_view sync_mode = "full";
        if (arguments.HasMember("mode"))
        {
            if (!arguments["mode"].IsString())
            {
                error = "Sync mode must be a string: preview or full";
                return false;
            }
            sync_mode = {arguments["mode"].GetString(), arguments["mode"].GetStringLength()};
        }
        if (sync_mode != "preview" && sync_mode != "full")
        {
            error = "Unknown Sync mode; expected preview or full";
            return false;
        }
        if (is_sync && sync_mode == "preview" && !_connection._sync_modes_supported)
        {
            // A legacy manual-control peer can ignore unknown fields and run Full bake, so Preview must fail before enqueue.
            error = "Preview requires a Blender client supporting sync_modes_v1; no request was sent";
            return false;
        }
        const std::string request_id = Guid::Generate().ToString();
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        writer.StartObject();
        Text(writer, "request_id", request_id);
        writer.Key("action");
        writer.String(action);
        if (is_sync)
        {
            writer.Key("mode");
            writer.String(sync_mode.data(), static_cast<rapidjson::SizeType>(sync_mode.size()));
        }
        writer.EndObject();
        const std::string payload(buffer.GetString(), buffer.GetSize());
        // Prepare owner state before the caller queues this payload for the captured connection epoch.
        std::string next_action(action);
        std::string next_state(next_action == "analyze" ? "analyzing" : "syncing");
        std::string next_message(is_sync ? "Sync requested (" + std::string(sync_mode) + "); waiting for Blender export" : "Analysis requested");
        std::string next_sync_mode(is_sync ? sync_mode : std::string_view{});
        std::string next_request(request_id);
        response = payload;
        ClearPending();
        _request_id.swap(next_request);
        _action.swap(next_action);
        _state.swap(next_state);
        _message.swap(next_message);
        _requested_sync_mode.swap(next_sync_mode);
        _active_sync_mode.clear();
        _error.clear();
        _sync_started = _sync_failed = false;
        if (_action == "analyze")
        {
            _rows.clear();
            _details.reset();
            _counts = {};
            _has_completed_analysis = false;
            ++_analysis_revision;
        }
        _last_progress = std::chrono::steady_clock::now();
        ++_revision;
        return true;
    }

    void LiveLinkControl::AppendObjects(const rapidjson::Value& objects)
    {
        const auto append = [this](Row row)
        {
            if (_pending_rows.size() >= kMaxAnalysisRows)
                throw std::runtime_error("Analysis exceeds 200000 tree rows");
            row._id = _pending_rows.size() + 1u;
            _pending_rows.push_back(std::move(row));
        };
        for (const auto& object : objects.GetArray())
        {
            if (!object.IsObject() || _pending_counts._meshes >= kMaxAnalysisObjects)
                throw std::runtime_error("Invalid analysis object or more than 50000 objects");
            const auto object_id = ReadText(object, "id", 256u);
            if (object_id.empty() || !object.HasMember("instance_count") || !object["instance_count"].IsUint64())
                throw std::runtime_error("Invalid analysis object identity or instance count");
            Row mesh;
            mesh._source_id = object_id;
            mesh._kind = "mesh";
            mesh._name = ReadText(object, "name", 1024u);
            mesh._details = "Mesh: " + ReadText(object, "mesh_name", 1024u)
                + "; instances: " + std::to_string(object["instance_count"].GetUint64());
            const u64 mesh_id = _pending_rows.size() + 1u;
            if (!_pending_object_rows.emplace(object_id, mesh_id).second)
                throw std::runtime_error("Duplicate analysis object identity");
            append(std::move(mesh));
            ++_pending_counts._meshes;
            std::unordered_set<u32> slots;
            for (const auto& material : ReadArray(object, "materials").GetArray())
            {
                if (!material.IsObject() || !material.HasMember("slot") || !material["slot"].IsUint())
                    throw std::runtime_error("Invalid analysis material slot");
                if (!slots.insert(material["slot"].GetUint()).second)
                    throw std::runtime_error("Duplicate analysis material slot");
                Row slot;
                slot._source_id = ReadText(material, "id", 256u);
                slot._slot = material["slot"].GetUint();
                slot._parent_id = mesh_id;
                slot._kind = "material";
                slot._name = ReadText(material, "name", 1024u);
                slot._details = "Slot " + std::to_string(material["slot"].GetUint());
                slot._bake_status = ReadText(material, "bake_status", 16u);
                if (slot._bake_status != "bake" && slot._bake_status != "direct" && slot._bake_status != "unknown")
                    throw std::runtime_error("Invalid analysis bake status");
                slot._reason = ReadText(material, "reason", 4096u);
                _pending_counts._bakes += slot._bake_status == "bake" ? 1u : 0u;
                const u64 slot_id = _pending_rows.size() + 1u;
                append(std::move(slot));
                ++_pending_counts._materials;
                for (const auto& texture : ReadArray(material, "textures").GetArray())
                {
                    if (!texture.IsObject())
                        throw std::runtime_error("Invalid analysis texture");
                    Row image;
                    image._parent_id = slot_id;
                    image._kind = "texture";
                    image._name = ReadText(texture, "name", 1024u);
                    image._path = ReadText(texture, "path", 8192u);
                    const auto kind = ReadText(texture, "kind", 16u);
                    if (kind != "source" && kind != "planned")
                        throw std::runtime_error("Invalid analysis texture kind");
                    image._details = kind + "; " + ReadText(texture, "usage", 1024u);
                    if (texture.HasMember("exists"))
                    {
                        if (!texture["exists"].IsBool() || (kind == "planned" && texture["exists"].GetBool()))
                            throw std::runtime_error("Invalid source/planned texture existence");
                        image._details += texture["exists"].GetBool() ? "; exists" : "; missing";
                    }
                    else if (kind == "planned")
                        image._details += "; not generated";
                    append(std::move(image));
                    ++_pending_counts._textures;
                }
            }
        }
    }

    void LiveLinkControl::AppendDetails(const rapidjson::Value& details)
    {
        if (!_pending_details || !details.IsArray())
            throw std::runtime_error("Detailed analysis requires analyzer_schema 1 in Begin");
        auto& snapshot = *_pending_details;
        auto& allocator = snapshot._data.GetAllocator();
        for (const auto& record : details.GetArray())
        {
            if (++snapshot._record_count > kMaxDetailRecords || !record.IsObject())
                throw std::runtime_error("Invalid detailed record or more than 200000 records");
            ValidateMetadata(record);
            rapidjson::StringBuffer size_buffer;
            JsonWriter size_writer(size_buffer);
            record.Accept(size_writer);
            if (size_buffer.GetSize() > kMaxDetailBytes)
                throw std::runtime_error("One detailed record exceeds 256 KiB");
            const auto kind = ReadText(record, "kind", 16u);
            const char* collection = nullptr;
            if (kind == "summary")
            {
                if (snapshot._has_summary)
                    throw std::runtime_error("Duplicate detailed summary");
                const auto& header = ReadObject(record, "header");
                if (ReadCount(header, "schema_version") != 1u)
                    throw std::runtime_error("Unsupported detailed schema version");
                if (ReadText(header, "source_path", 8192u) != _pending_source_path)
                    throw std::runtime_error("Detailed summary source does not match Begin");
                if (ReadText(header, "scene_name", 1024u) != _pending_scene)
                    throw std::runtime_error("Detailed summary scene does not match Begin");
                const auto& modes = ReadArray(header, "available_modes");
                if (modes.Size() != 2u || !modes[0u].IsString() || !modes[1u].IsString()
                    || std::string_view(modes[0u].GetString()) != "full" || std::string_view(modes[1u].GetString()) != "preview")
                    throw std::runtime_error("Detailed schema 1 requires Full and Preview modes");
                (void)ReadObject(header, "coverage");
                (void)ReadArray(header, "warnings");
                if (!header.HasMember("duration_ms") || !header["duration_ms"].IsNumber() || header["duration_ms"].GetDouble() < 0.0)
                    throw std::runtime_error("Invalid detailed analysis duration");
                const auto& statistics = ReadObject(record, "modes");
                for (const auto* mode : {"full", "preview"})
                {
                    const auto& counts = ReadObject(statistics, mode);
                    for (const auto* key : {"source_material_count", "object_count", "instance_count", "slot_ref_count", "bake_binding_count",
                                           "unique_bake_identity_count", "unknown_binding_count"})
                        (void)ReadCount(counts, key);
                    if (!counts.HasMember("identity_amplification_ratio") || (!counts["identity_amplification_ratio"].IsNull()
                        && (!counts["identity_amplification_ratio"].IsNumber() || counts["identity_amplification_ratio"].GetDouble() < 0.0)))
                        throw std::runtime_error("Invalid identity amplification ratio");
                    for (const auto& reason : ReadArray(counts, "reason_histogram").GetArray())
                    {
                        snapshot._reason_codes.insert(ReadId(reason, "code"));
                        (void)ReadCount(reason, "material_count");
                        (void)ReadCount(reason, "binding_count");
                        (void)ReadCount(reason, "identity_count");
                    }
                }
                if (record.HasMember("opportunities"))
                {
                    const auto& opportunities = ReadArray(record, "opportunities");
                    if (opportunities.Size() > 20u)
                        throw std::runtime_error("Detailed analysis supports at most ten opportunities per mode");
                    for (const auto& opportunity : opportunities.GetArray())
                    {
                        const auto code = ReadId(opportunity, "code");
                        const auto mode = ReadText(opportunity, "mode", 16u);
                        const auto classification = ReadText(opportunity, "classification", 32u);
                        if ((mode != "full" && mode != "preview") || (classification != "proven_lower_bound" && classification != "candidate")
                            || !snapshot._opportunity_codes[mode].insert(code).second || snapshot._opportunity_codes[mode].size() > 10u)
                            throw std::runtime_error("Invalid or duplicate opportunity mode/code/classification");
                        (void)ReadCount(opportunity, "affected_material_count");
                        (void)ReadCount(opportunity, "affected_identity_count");
                        for (const auto* key : {"provable_removed_identity_count", "remaining_bake_count"})
                        {
                            const auto found = opportunity.FindMember(key);
                            if (found == opportunity.MemberEnd() || (classification == "candidate" ? !found->value.IsNull() : !found->value.IsUint64()))
                                throw std::runtime_error("Candidate opportunity counts must be null; proven lower bounds require nonnegative integers");
                        }
                        ValidateTextList(ReadArray(opportunity, "unknown_scope"), 64u, 4096u);
                        ValidateTextList(ReadArray(opportunity, "representative_evidence"), 16u, 4096u);
                        (void)ReadText(opportunity, "required_engine_changes", 4096u);
                        (void)ReadText(opportunity, "limitations", 4096u);
                    }
                }
                if (record.HasMember("timing"))
                {
                    const auto& timing = ReadObject(record, "timing");
                    const auto status = ReadText(timing, "status", 16u);
                    const auto run_id = ReadText(timing, "run_id", 256u);
                    if ((status != "unavailable" && status != "matched") || (status == "matched" && run_id.empty()))
                        throw std::runtime_error("Invalid timing status or matched run identity");
                    (void)ReadText(timing, "reason", 4096u);
                    const auto& coverage = ReadObject(timing, "coverage");
                    if (status == "matched" && ReadText(coverage, "mode", 16u) != "full" && ReadText(coverage, "mode", 16u) != "preview")
                        throw std::runtime_error("Matched timing requires an explicit analysis mode");
                    const auto& batches = ReadArray(timing, "batches");
                    if (batches.Size() > 10u || (status == "unavailable" && !batches.Empty()))
                        throw std::runtime_error("Unavailable timing cannot publish batches; ranking is capped at ten");
                    for (const auto& batch : batches.GetArray())
                    {
                        if (ReadText(batch, "semantics", 32u) != "inclusive_batch_wall")
                            throw std::runtime_error("Invalid inclusive batch timing");
                        if (batch.HasMember("inclusive_batch_wall_us"))
                        {
                            (void)ReadId(batch, "batch_id");
                            if (ReadText(batch, "run_id", 256u) != run_id || ReadCount(batch, "resolution") == 0u)
                                throw std::runtime_error("Batch timing run/resolution mismatch");
                            const auto& ids = ReadArray(batch, "identity_ids");
                            ValidateTextList(ids, 256u, 256u);
                            if (ids.Empty() || !batch["inclusive_batch_wall_us"].IsNumber() || batch["inclusive_batch_wall_us"].GetDouble() < 0.0
                                || !batch.HasMember("executed") || !batch["executed"].IsBool() || !batch.HasMember("cache_hit")
                                || !batch["cache_hit"].IsBool() || !batch.HasMember("per_material_wall_us") || !batch["per_material_wall_us"].IsNull())
                                throw std::runtime_error("Shared timing batch cannot invent per-material durations");
                            const auto passes = ReadCount(batch, "pass_count");
                            if ((batch["executed"].GetBool() && (batch["cache_hit"].GetBool() || passes == 0u))
                                || (!batch["executed"].GetBool() && passes != 0u))
                                throw std::runtime_error("Batch cache/execution semantics mismatch");
                        }
                        else
                        {
                            (void)ReadText(batch, "label", 1024u);
                            if (ReadCount(batch, "material_count") == 0u || !batch.HasMember("wall_seconds")
                                || !batch["wall_seconds"].IsNumber() || batch["wall_seconds"].GetDouble() < 0.0)
                                throw std::runtime_error("Invalid inclusive batch timing");
                        }
                    }
                }
                snapshot._data["summary"].CopyFrom(record, allocator);
                snapshot._has_summary = true;
                continue;
            }
            const auto id = ReadId(record, "id");
            if (kind == "material")
            {
                (void)ReadText(record, "name", 1024u);
                (void)ReadText(record, "library", 8192u);
                const auto& diagnostic = ReadObject(record, "diagnostic");
                (void)ReadText(diagnostic, "export_mode", 32u);
                (void)ReadArray(diagnostic, "channels");
                const auto& modes = ReadObject(record, "modes");
                for (const auto* mode : {"full", "preview"})
                {
                    const auto& value = ReadObject(modes, mode);
                    const auto route = ReadText(value, "route", 32u);
                    if ((std::string_view(mode) == "full" && route != "direct" && route != "bake" && route != "mixed" && route != "unknown")
                        || (std::string_view(mode) == "preview" && route != "approximation"))
                        throw std::runtime_error("Invalid material mode route");
                    (void)ReadCount(value, "object_ref_count");
                    (void)ReadCount(value, "slot_ref_count");
                    (void)ReadCount(value, "bake_identity_count");
                    const auto& reasons = ReadArray(value, "reasons");
                    ValidateReasons(reasons, false);
                    for (const auto& code : reasons.GetArray())
                        snapshot._reason_codes.emplace(code.GetString(), code.GetStringLength());
                    if (value.HasMember("opportunities"))
                    {
                        const auto& opportunities = ReadArray(value, "opportunities");
                        ValidateReasons(opportunities, false);
                        if (opportunities.Size() > 10u)
                            throw std::runtime_error("Material has more than ten opportunities in one mode");
                        std::unordered_set<std::string> codes;
                        for (const auto& code : opportunities.GetArray())
                        {
                            if (!codes.emplace(code.GetString(), code.GetStringLength()).second)
                                throw std::runtime_error("Duplicate material opportunity code");
                        }
                    }
                }
                if (record.HasMember("opportunity_details"))
                {
                    const auto& details = ReadArray(record, "opportunity_details");
                    if (details.Size() > 20u)
                        throw std::runtime_error("Material opportunity detail list exceeds twenty across both modes");
                    std::unordered_set<std::string> codes;
                    for (const auto& detail : details.GetArray())
                    {
                        const auto mode = ReadText(detail, "mode", 16u, false);
                        if ((!mode.empty() && mode != "full" && mode != "preview") ||
                            !codes.insert((mode.empty() ? "full" : mode) + ":" + ReadId(detail, "code")).second)
                            throw std::runtime_error("Duplicate material opportunity detail");
                        ValidateTextList(ReadArray(detail, "conditions"), 64u, 4096u);
                        ValidateTextList(ReadArray(detail, "remaining_blockers"), 64u, 4096u);
                    }
                }
                collection = "materials";
                if (!snapshot._materials.emplace(id, snapshot._data[collection].Size()).second)
                    throw std::runtime_error("Duplicate detailed material identity");
            }
            else if (kind == "binding")
            {
                (void)ReadId(record, "material_id");
                (void)ReadId(record, "object_id");
                (void)ReadText(record, "object_name", 1024u);
                (void)ReadCount(record, "slot");
                (void)ReadCount(record, "instance_count");
                (void)ReadCount(record, "scene_row_id");
                for (const auto* mode : {"full", "preview"})
                {
                    const auto& value = ReadObject(record, mode);
                    const auto route = ReadText(value, "route", 32u);
                    if ((std::string_view(mode) == "full" && route != "direct" && route != "bake" && route != "unknown")
                        || (std::string_view(mode) == "preview" && route != "approximation"))
                        throw std::runtime_error("Invalid binding mode route");
                    (void)ReadText(value, "identity_id", 256u);
                    ValidateReasons(ReadArray(value, "reasons"), true);
                }
                collection = "bindings";
                if (!snapshot._binding_ids.insert(id).second)
                    throw std::runtime_error("Duplicate binding identity");
            }
            else if (kind == "identity")
            {
                (void)ReadId(record, "material_id");
                if (ReadText(record, "mode", 16u) != "full")
                    throw std::runtime_error("Preview cannot claim a required material bake identity");
                const auto resolution = ReadCount(record, "resolution");
                if (resolution == 0u || resolution > 65536u)
                    throw std::runtime_error("Invalid bake identity resolution");
                const auto identity_kind = ReadText(record, "identity_kind", 64u);
                if (identity_kind != "MODIFIER_IDENTITY" && identity_kind != "SPATIAL_IDENTITY" && identity_kind != "MESH_SLOT_SCALE_IDENTITY")
                    throw std::runtime_error("Invalid bake identity kind");
                if (ReadCount(record, "ref_count") == 0u)
                    throw std::runtime_error("Bake identity must have a reference");
                collection = "identities";
                if (!snapshot._identities.emplace(id, snapshot._data[collection].Size()).second)
                    throw std::runtime_error("Duplicate bake identity");
            }
            else
                throw std::runtime_error("Unknown detailed analysis record kind");
            snapshot._data[collection].PushBack(rapidjson::Value(record, allocator), allocator);
        }
    }

    void LiveLinkControl::ValidateDetails() const
    {
        if (!_pending_details)
            return;
        const auto& snapshot = *_pending_details;
        if (!snapshot._has_summary)
            throw std::runtime_error("Detailed AnalysisEnd requires a summary");
        std::unordered_map<std::string, u64> identity_refs;
        std::unordered_map<std::string, u64> material_refs;
        std::unordered_map<std::string, std::unordered_set<std::string>> material_objects;
        std::unordered_map<std::string, std::unordered_set<std::string>> material_identities;
        std::unordered_map<std::string, std::unordered_set<std::string>> material_routes;
        std::unordered_set<u64> bound_rows;
        u64 bake_bindings = 0u;
        u64 unknown_bindings = 0u;
        for (const auto& binding : snapshot._data["bindings"].GetArray())
        {
            const auto material_id = ReadId(binding, "material_id");
            const auto object_id = ReadId(binding, "object_id");
            const auto object = _pending_object_rows.find(object_id);
            const auto row_id = ReadCount(binding, "scene_row_id");
            if (!snapshot._materials.contains(material_id) || object == _pending_object_rows.end() || row_id == 0u || row_id > _pending_rows.size())
                throw std::runtime_error("Dangling material/object/scene-row reference");
            const auto& row = _pending_rows[static_cast<size_t>(row_id - 1u)];
            if (!bound_rows.insert(row_id).second)
                throw std::runtime_error("Duplicate binding for one Scene material row");
            if (row._kind != "material" || row._parent_id != object->second || row._source_id != material_id || row._slot != ReadCount(binding, "slot"))
                throw std::runtime_error("Binding Scene row does not match its object/material/slot");
            ++material_refs[material_id];
            material_objects[material_id].insert(object_id);
            const auto& full = binding["full"];
            const auto route = ReadText(full, "route", 32u);
            material_routes[material_id].insert(route);
            const auto identity_id = ReadText(full, "identity_id", 256u);
            if (route == "bake")
            {
                const auto found = snapshot._identities.find(identity_id);
                if (found == snapshot._identities.end() || ReadId(snapshot._data["identities"][found->second], "material_id") != material_id)
                    throw std::runtime_error("Dangling or mismatched bake identity reference");
                ++identity_refs[identity_id];
                material_identities[material_id].insert(identity_id);
                ++bake_bindings;
            }
            else if (!identity_id.empty())
                throw std::runtime_error("Non-bake binding cannot claim a bake identity");
            unknown_bindings += route == "unknown" ? 1u : 0u;
            if (!ReadText(binding["preview"], "identity_id", 256u).empty())
                throw std::runtime_error("Preview binding cannot claim a bake identity");
        }
        if (bound_rows.size() != static_cast<size_t>(std::count_if(_pending_rows.begin(), _pending_rows.end(), [](const auto& row)
            { return row._kind == "material" && !row._source_id.empty(); })))
            throw std::runtime_error("Detailed bindings do not cover all nonempty Scene material rows");
        for (const auto& identity : snapshot._data["identities"].GetArray())
        {
            if (!snapshot._materials.contains(ReadId(identity, "material_id")) || identity_refs[ReadId(identity, "id")] != ReadCount(identity, "ref_count"))
                throw std::runtime_error("Bake identity material/ref count mismatch");
        }
        for (const auto& material : snapshot._data["materials"].GetArray())
        {
            const auto id = ReadId(material, "id");
            if (material.HasMember("opportunity_details"))
            {
                for (const auto& detail : material["opportunity_details"].GetArray())
                {
                    auto mode = ReadText(detail, "mode", 16u, false);
                    if (mode.empty())
                        mode = "full";
                    const auto catalog = snapshot._opportunity_codes.find(mode);
                    if (catalog == snapshot._opportunity_codes.end() || !catalog->second.contains(ReadId(detail, "code")))
                        throw std::runtime_error("Material opportunity detail is not present in this mode's catalog");
                }
            }
            for (const auto* mode : {"full", "preview"})
            {
                const auto& counts = material["modes"][mode];
                if (counts.HasMember("opportunities"))
                {
                    const auto catalog = snapshot._opportunity_codes.find(mode);
                    for (const auto& code : counts["opportunities"].GetArray())
                    {
                        if (catalog == snapshot._opportunity_codes.end() || !catalog->second.contains(std::string(code.GetString(), code.GetStringLength())))
                            throw std::runtime_error("Material opportunity is not present in this mode's catalog");
                    }
                }
                if (ReadCount(counts, "slot_ref_count") != material_refs[id] || ReadCount(counts, "object_ref_count") != material_objects[id].size()
                    || ReadCount(counts, "bake_identity_count") != (std::string_view(mode) == "full" ? material_identities[id].size() : 0u))
                    throw std::runtime_error("Detailed material reference counts mismatch");
                const auto& routes = material_routes[id];
                if (std::string_view(mode) == "full" && (routes.empty() || ReadText(counts, "route", 32u) != (routes.size() == 1u ? *routes.begin() : "mixed")))
                    throw std::runtime_error("Detailed material aggregate route mismatch");
            }
        }
        if (snapshot._data["summary"].HasMember("timing"))
        {
            const auto& timing = snapshot._data["summary"]["timing"];
            std::unordered_set<std::string> batch_ids;
            for (const auto& batch : timing["batches"].GetArray())
            {
                if (!batch.HasMember("identity_ids"))
                    continue;
                if (!batch_ids.insert(ReadId(batch, "batch_id")).second)
                    throw std::runtime_error("Duplicate timing batch identity");
                std::unordered_set<std::string> identities;
                for (const auto& value : batch["identity_ids"].GetArray())
                {
                    const std::string id(value.GetString(), value.GetStringLength());
                    const auto found = snapshot._identities.find(id);
                    if (!identities.insert(id).second || found == snapshot._identities.end()
                        || ReadCount(snapshot._data["identities"][found->second], "resolution") != ReadCount(batch, "resolution"))
                        throw std::runtime_error("Timing batch has an unknown/duplicate identity or mismatched resolution");
                }
            }
        }
        for (const auto* mode : {"full", "preview"})
        {
            const auto& counts = snapshot._data["summary"]["modes"][mode];
            const bool full = std::string_view(mode) == "full";
            if (ReadCount(counts, "source_material_count") != snapshot._materials.size() || ReadCount(counts, "object_count") != _pending_counts._meshes
                || ReadCount(counts, "slot_ref_count") != snapshot._binding_ids.size()
                || ReadCount(counts, "bake_binding_count") != (full ? bake_bindings : 0u)
                || ReadCount(counts, "unique_bake_identity_count") != (full ? snapshot._identities.size() : 0u)
                || ReadCount(counts, "unknown_binding_count") != (full ? unknown_bindings : 0u))
                throw std::runtime_error("Detailed summary counts mismatch");
        }
    }

    bool LiveLinkControl::HandleMessage(const LiveLinkCommand& command)
    {
        if (command._message_type < 40u || command._message_type > 44u)
            return false;
        // A stale/unsolicited response never creates a completed snapshot or enters Session::Apply.
        if (_request_id.empty() || !_connection._control_supported
            || (command._connection_epoch != 0u && command._connection_epoch != _connection._epoch))
            return true;
        try
        {
            if (command._payload.size() > 1024u * 1024u)
                throw std::runtime_error("Analysis message exceeds 1 MiB");
            rapidjson::Document document;
            document.Parse<rapidjson::kParseValidateEncodingFlag | rapidjson::kParseIterativeFlag>(
                command._payload.empty() ? "" : reinterpret_cast<const char*>(command._payload.data()), command._payload.size());
            if (document.HasParseError() || !document.IsObject())
                throw std::runtime_error("Invalid control JSON");
            if (ReadText(document, "request_id", 80u) != _request_id)
                return true;
            if (_pending_details || document.HasMember("analyzer_schema"))
                ValidateMetadata(document);
            _last_progress = std::chrono::steady_clock::now();
            if (command._message_type == 44u)
            {
                if (ReadText(document, "action", 16u) != _action)
                    throw std::runtime_error("Control result action mismatch");
                const auto status = ReadText(document, "status", 32u);
                const auto message = ReadText(document, "message", 4096u, false);
                if (status == "failed")
                    Fail(message.empty() ? "Blender control request failed" : message.c_str());
                else if (status == "started" || (status == "export_complete" && _action == "sync"))
                {
                    _message = status == "export_complete" ? "Blender export complete; waiting for successful Engine End apply"
                        : _action == "sync" ? "Blender export started; waiting for Engine End apply" : "Blender analysis started";
                    ++_revision;
                }
                else
                    throw std::runtime_error("Invalid control result status");
                return true;
            }
            if (_action != "analyze")
                throw std::runtime_error("Analysis response does not belong to an Analyze request");
            if (command._payload.size() > kMaxAnalysisBytes - _pending_bytes)
                throw std::runtime_error("Analysis exceeds 64 MiB");
            _pending_bytes += command._payload.size();
            if (command._message_type == 41u)
            {
                if (_analysis_started)
                    throw std::runtime_error("Duplicate AnalysisBegin");
                _pending_scene = ReadText(document, "scene_name", 1024u);
                _pending_source_path = ReadText(document, "source_path", 8192u);
                if (document.HasMember("analyzer_schema"))
                {
                    if (!document["analyzer_schema"].IsUint() || document["analyzer_schema"].GetUint() != 1u)
                        throw std::runtime_error("Unsupported analyzer_schema; expected 1");
                    _pending_details = std::make_unique<DetailedSnapshot>();
                }
                _analysis_started = true;
            }
            else if (command._message_type == 42u)
            {
                if (!_analysis_started || !document.HasMember("index") || !document["index"].IsUint64()
                    || document["index"].GetUint64() != _next_chunk)
                    throw std::runtime_error("Analysis chunks must be contiguous from index zero");
                AppendObjects(ReadArray(document, "objects"));
                if (document.HasMember("details"))
                {
                    const auto& details = ReadArray(document, "details");
                    if (!details.Empty())
                        AppendDetails(details);
                }
                ++_next_chunk;
            }
            else if (command._message_type == 43u)
            {
                const auto status = ReadText(document, "status", 32u);
                if (status == "failed")
                {
                    const auto message = ReadText(document, "message", 4096u, false);
                    Fail(message.empty() ? "Blender analysis failed" : message.c_str());
                    return true;
                }
                if (!_analysis_started || status != "completed")
                    throw std::runtime_error("AnalysisEnd requires a matching successful AnalysisBegin");
                ValidateDetails();
                if (_pending_details)
                {
                    const auto& bindings = _pending_details->_data["bindings"];
                    for (rapidjson::SizeType index = 0u; index < bindings.Size(); ++index)
                        _pending_details->_references[ReadId(bindings[index], "material_id")].push_back(index);
                }
                _rows.swap(_pending_rows);
                _details.swap(_pending_details);
                _counts = _pending_counts;
                _scene_name.swap(_pending_scene);
                ClearPending();
                _has_completed_analysis = true;
                _request_id.clear();
                _action.clear();
                _state = "ready";
                _message = "Analysis complete; no assets were exported";
                _error.clear();
                ++_analysis_revision;
            }
            else
                throw std::runtime_error("Unexpected control message direction");
            ++_revision;
        }
        catch (const std::exception& exception)
        {
            Fail(exception.what());
        }
        catch (...)
        {
            Fail("Control response failed");
        }
        return true;
    }

    void LiveLinkControl::ObserveApply(const LiveLinkCommand& command, bool succeeded)
    {
        if (!_connection._connected || (command._connection_epoch != 0u && command._connection_epoch != _connection._epoch))
            return;
        if (command._message_type == 10u)
        {
            if (_action == "analyze")
                Fail("Analysis interrupted by a Full Sync");
            try
            {
                rapidjson::Document document;
                document.Parse<rapidjson::kParseValidateEncodingFlag>(
                    command._payload.empty() ? "" : reinterpret_cast<const char*>(command._payload.data()), command._payload.size());
                if (document.HasParseError() || !document.IsObject())
                    throw std::runtime_error("Invalid Full Sync Begin metadata");
                const auto sync_mode = document.HasMember("sync_mode") ? ReadText(document, "sync_mode", 16u) : "full";
                if (sync_mode != "preview" && sync_mode != "full")
                    throw std::runtime_error("Unknown Full Sync Begin mode");
                if (sync_mode == "preview" && !_connection._sync_modes_supported)
                    throw std::runtime_error("Preview Begin requires sync_modes_v1 capability");
                if (_action == "sync")
                {
                    if (ReadText(document, "request_id", 80u) != _request_id)
                        throw std::runtime_error("Full Sync Begin did not match the requested Sync");
                    if (_sync_started)
                        throw std::runtime_error("Requested Sync was replaced by another Begin");
                    if (sync_mode != _requested_sync_mode)
                        throw std::runtime_error("Full Sync Begin mode did not match the requested Sync mode");
                    _sync_started = true;
                }
                else
                    _external_sync = true;
                _active_sync_mode = sync_mode;
            }
            catch (const std::exception& exception)
            {
                Fail(exception.what());
                _external_sync = true;
                _sync_failed = true;
                return;
            }
            _sync_failed = !succeeded;
            _state = "syncing";
            _message = "Engine is applying " + _active_sync_mode + " Full Sync; waiting for successful End";
            ++_revision;
        }
        else if (_sync_started || _external_sync)
        {
            _sync_failed |= !succeeded;
            if (command._message_type == 11u)
            {
                if (_sync_failed)
                    Fail("Engine Full Sync End completed with apply failures; a new Sync is required");
                else
                {
                    _request_id.clear();
                    _action.clear();
                    _requested_sync_mode.clear();
                    _last_sync_mode.swap(_active_sync_mode);
                    _active_sync_mode.clear();
                    _sync_started = _external_sync = false;
                    _state = _has_completed_analysis ? "ready" : "idle";
                    _message = "Engine " + _last_sync_mode + " Full Sync End applied successfully";
                    _error.clear();
                    ++_revision;
                }
            }
        }
    }

    std::string LiveLinkControl::StatusJson() const
    {
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        writer.StartObject();
        writer.Key("connected"); writer.Bool(_connection._connected);
        writer.Key("control_supported"); writer.Bool(_connection._control_supported);
        writer.Key("sync_modes_supported"); writer.Bool(_connection._sync_modes_supported);
        writer.Key("detailed_analysis_supported"); writer.Bool(_has_completed_analysis && _details != nullptr);
        writer.Key("analysis_schema_version"); writer.Uint(_has_completed_analysis && _details ? 1u : 0u);
        const auto& active_mode = _action == "sync" && !_requested_sync_mode.empty() ? _requested_sync_mode : _active_sync_mode;
        const bool has_active_mode = Busy() && !active_mode.empty();
        Text(writer, "sync_mode", has_active_mode ? active_mode : _last_sync_mode);
        writer.Key("sync_mode_state");
        writer.String(has_active_mode ? "active" : !_last_sync_mode.empty() ? "last_successful" : "none");
        Text(writer, "state", _state);
        writer.Key("revision"); writer.Uint64(_revision);
        writer.Key("analysis_revision"); writer.Uint64(_has_completed_analysis ? _analysis_revision : 0u);
        writer.Key("has_completed_analysis"); writer.Bool(_has_completed_analysis);
        Text(writer, "scene_name", _analysis_started ? _pending_scene : _scene_name);
        const auto& counts = _action == "analyze" ? _pending_counts : _counts;
        writer.Key("mesh_count"); writer.Uint64(counts._meshes);
        writer.Key("material_count"); writer.Uint64(counts._materials);
        writer.Key("texture_count"); writer.Uint64(counts._textures);
        writer.Key("bake_count"); writer.Uint64(counts._bakes);
        writer.Key("row_count"); writer.Uint64(_action == "analyze" ? _pending_rows.size() : _rows.size());
        Text(writer, "message", _message);
        Text(writer, "error", _error);
        Text(writer, "request_id", _request_id);
        writer.EndObject();
        return {buffer.GetString(), buffer.GetSize()};
    }

    bool LiveLinkControl::AnalysisJson(const rapidjson::Value& arguments, std::string& response, std::string& error) const
    {
        if (!_has_completed_analysis || !arguments.IsObject() || !arguments.HasMember("analysis_revision")
            || !arguments["analysis_revision"].IsUint64()
            || arguments["analysis_revision"].GetUint64() != _analysis_revision || _action == "analyze")
        {
            error = "Analysis revision changed or analysis is incomplete";
            return false;
        }
        if ((arguments.HasMember("offset") && !arguments["offset"].IsUint64())
            || (arguments.HasMember("limit") && !arguments["limit"].IsUint64()))
        {
            error = "offset and limit must be nonnegative integers";
            return false;
        }
        const u64 offset = arguments.HasMember("offset") ? arguments["offset"].GetUint64() : 0u;
        const u64 limit = arguments.HasMember("limit") ? arguments["limit"].GetUint64() : 256u;
        if (offset > _rows.size() || limit == 0u || limit > 1024u)
        {
            error = "Invalid analysis page; maximum limit is 1024";
            return false;
        }
        const auto end = std::min<u64>(_rows.size(), offset + limit);
        rapidjson::StringBuffer buffer;
        JsonWriter writer(buffer);
        writer.StartObject();
        writer.Key("analysis_revision"); writer.Uint64(_analysis_revision);
        writer.Key("rows"); writer.StartArray();
        for (auto index = offset; index < end; ++index)
        {
            const auto& row = _rows[static_cast<size_t>(index)];
            writer.StartObject();
            writer.Key("id"); writer.Uint64(row._id);
            writer.Key("parent_id"); writer.Uint64(row._parent_id);
            Text(writer, "kind", row._kind);
            if (row._kind == "material")
                Text(writer, "material_id", row._source_id);
            else if (row._kind == "mesh")
                Text(writer, "object_id", row._source_id);
            Text(writer, "name", row._name);
            Text(writer, "details", row._details);
            Text(writer, "bake_status", row._bake_status);
            Text(writer, "reason", row._reason);
            Text(writer, "path", row._path);
            writer.EndObject();
        }
        writer.EndArray();
        writer.Key("has_more"); writer.Bool(end < _rows.size());
        writer.Key("next_offset"); writer.Uint64(end);
        writer.EndObject();
        response.assign(buffer.GetString(), buffer.GetSize());
        return true;
    }

    bool LiveLinkControl::DetailedAnalysisJson(const char* method, const rapidjson::Value& arguments, std::string& response, std::string& error) const
    {
        try
        {
            error.clear();
            if (!_has_completed_analysis || _action == "analyze")
                throw std::runtime_error("analysis_incomplete: no completed analysis snapshot");
            if (!_details)
                throw std::runtime_error("detailed_analysis_unavailable: peer did not publish analyzer_schema 1");
            if (ReadCount(arguments, "analysis_revision") != _analysis_revision)
                throw std::runtime_error("stale_analysis_revision: analyze again or use the current revision");
            const auto mode = ReadText(arguments, "mode", 16u);
            if (mode != "full" && mode != "preview")
                throw std::runtime_error("invalid_mode: expected full or preview");
            const std::string_view action = method ? method : "";
            const bool summary = action == "analysis_summary";
            const bool materials = action == "query_materials";
            const bool inspect = action == "inspect_material";
            const bool references = action == "query_material_references";
            if (!summary && !materials && !inspect && !references)
                throw std::runtime_error("Unknown detailed analysis query");
            std::unordered_set<std::string> seen;
            for (const auto& member : arguments.GetObject())
            {
                const std::string key(member.name.GetString(), member.name.GetStringLength());
                const bool common = key == "analysis_revision" || key == "mode";
                const bool page = (materials || references) && (key == "offset" || key == "limit");
                const bool material_filter = materials && (key == "search" || key == "route" || key == "reason" || key == "opportunity"
                    || key == "sort_by" || key == "descending");
                const bool identity = references && key == "identity_id";
                if (!seen.insert(key).second || (!common && !page && !material_filter && !identity && !((inspect || references) && key == "material_id")))
                    throw std::runtime_error("invalid_arguments: unknown or duplicate query field");
            }
            const auto& snapshot = *_details;
            rapidjson::StringBuffer buffer;
            JsonWriter writer(buffer);
            writer.StartObject();
            writer.Key("analysis_revision"); writer.Uint64(_analysis_revision);
            writer.Key("connection_epoch"); writer.Uint64(_connection._epoch);
            Text(writer, "mode", mode);
            if (summary)
            {
                writer.Key("header"); snapshot._data["summary"]["header"].Accept(writer);
                const auto& record = snapshot._data["summary"];
                writer.Key("summary"); writer.StartObject();
                for (const auto& member : record["modes"][mode.c_str()].GetObject())
                {
                    writer.Key(member.name.GetString(), member.name.GetStringLength());
                    member.value.Accept(writer);
                }
                if (record.HasMember("opportunities"))
                {
                    writer.Key("opportunities"); writer.StartArray();
                    for (const auto& opportunity : record["opportunities"].GetArray())
                    {
                        if (ReadText(opportunity, "mode", 16u) == mode)
                            opportunity.Accept(writer);
                    }
                    writer.EndArray();
                }
                if (record.HasMember("timing"))
                {
                    writer.Key("timing"); record["timing"].Accept(writer);
                }
                writer.EndObject();
            }
            else
            {
                const auto& material_records = snapshot._data["materials"];
                const auto& binding_records = snapshot._data["bindings"];
                std::string material_id;
                rapidjson::SizeType material_index = 0u;
                if (inspect || references)
                {
                    material_id = ReadId(arguments, "material_id");
                    const auto found = snapshot._materials.find(material_id);
                    if (found == snapshot._materials.end())
                        throw std::runtime_error("unknown_material_id: material does not belong to this snapshot");
                    material_index = found->second;
                }
                if (inspect)
                {
                    writer.Key("material"); material_records[material_index].Accept(writer);
                }
                else
                {
                    const auto offset = arguments.HasMember("offset") ? ReadCount(arguments, "offset") : 0u;
                    const auto limit = arguments.HasMember("limit") ? ReadCount(arguments, "limit") : 256u;
                    if (limit == 0u || limit > 256u)
                        throw std::runtime_error("invalid_page: limit must be between 1 and 256");
                    std::vector<rapidjson::SizeType> reference_rows;
                    const std::vector<rapidjson::SizeType>* rows = nullptr;
                    if (materials)
                    {
                        const auto search = Lower(ReadText(arguments, "search", 1024u, false));
                        const auto route = ReadText(arguments, "route", 32u, false);
                        const auto reason = ReadText(arguments, "reason", 128u, false);
                        const auto opportunity = ReadText(arguments, "opportunity", 128u, false);
                        auto sort_by = ReadText(arguments, "sort_by", 32u, false);
                        if (sort_by.empty())
                            sort_by = "name";
                        if (sort_by != "name" && sort_by != "object_ref_count" && sort_by != "slot_ref_count" && sort_by != "bake_identity_count")
                            throw std::runtime_error("invalid_sort: unsupported sort_by field");
                        if (!route.empty() && route != "direct" && route != "bake" && route != "mixed" && route != "unknown" && route != "approximation")
                            throw std::runtime_error("invalid_route: unsupported route filter");
                        if (!reason.empty() && !snapshot._reason_codes.contains(reason))
                            throw std::runtime_error("unknown_reason: reason is not present in this snapshot");
                        if (!opportunity.empty())
                        {
                            const auto catalog = snapshot._opportunity_codes.find(mode);
                            if (catalog == snapshot._opportunity_codes.end() || !catalog->second.contains(opportunity))
                                throw std::runtime_error("unknown_opportunity: opportunity is not present in this snapshot and mode");
                        }
                        if (arguments.HasMember("descending") && !arguments["descending"].IsBool())
                            throw std::runtime_error("invalid_sort: descending must be boolean");
                        const bool descending = arguments.HasMember("descending") && arguments["descending"].GetBool();
                        std::string query_key;
                        for (const auto& key : {mode, search, route, reason, opportunity, sort_by})
                            query_key += std::to_string(key.size()) + ":" + key;
                        query_key += descending ? "1" : "0";
                        if (snapshot._query_key != query_key)
                        {
                            std::vector<rapidjson::SizeType> sorted;
                            sorted.reserve(material_records.Size());
                            for (rapidjson::SizeType index = 0u; index < material_records.Size(); ++index)
                            {
                                const auto& material = material_records[index];
                                const auto& values = material["modes"][mode.c_str()];
                                const auto searchable = search.empty() ? std::string{} :
                                    Lower(ReadText(material, "name", 1024u) + "\n" + ReadText(material, "library", 8192u));
                                if ((!search.empty() && searchable.find(search) == std::string::npos)
                                    || (!route.empty() && ReadText(values, "route", 32u) != route)
                                    || (!reason.empty() && !ContainsReason(values["reasons"], reason))
                                    || (!opportunity.empty() && (!values.HasMember("opportunities") ||
                                        !ContainsReason(values["opportunities"], opportunity))))
                                    continue;
                                sorted.push_back(index);
                            }
                            std::sort(sorted.begin(), sorted.end(), [&](auto first, auto second)
                            {
                                const auto& a = material_records[first];
                                const auto& b = material_records[second];
                                if (sort_by == "name")
                                {
                                    const auto name_a = ReadText(a, "name", 1024u);
                                    const auto name_b = ReadText(b, "name", 1024u);
                                    if (name_a != name_b)
                                        return descending ? name_a > name_b : name_a < name_b;
                                }
                                else
                                {
                                    const auto count_a = ReadCount(a["modes"][mode.c_str()], sort_by.c_str());
                                    const auto count_b = ReadCount(b["modes"][mode.c_str()], sort_by.c_str());
                                    if (count_a != count_b)
                                        return descending ? count_a > count_b : count_a < count_b;
                                }
                                return ReadId(a, "id") < ReadId(b, "id");
                            });
                            snapshot._query_rows.swap(sorted);
                            snapshot._query_key = query_key;
                        }
                        rows = &snapshot._query_rows;
                    }
                    else
                    {
                        const auto identity_id = ReadText(arguments, "identity_id", 256u, false);
                        if (!identity_id.empty())
                        {
                            const auto identity = snapshot._identities.find(identity_id);
                            if (mode != "full" || identity == snapshot._identities.end()
                                || ReadId(snapshot._data["identities"][identity->second], "material_id") != material_id)
                                throw std::runtime_error("unknown_identity_id: identity does not belong to this material and mode");
                        }
                        const auto found = snapshot._references.find(material_id);
                        if (found != snapshot._references.end())
                        {
                            if (identity_id.empty())
                                rows = &found->second;
                            else
                            {
                                for (const auto index : found->second)
                                {
                                    if (ReadText(binding_records[index][mode.c_str()], "identity_id", 256u) == identity_id)
                                        reference_rows.push_back(index);
                                }
                            }
                        }
                        if (!rows)
                            rows = &reference_rows;
                    }
                    if (offset > rows->size())
                        throw std::runtime_error("invalid_page: offset exceeds filtered result size");
                    const auto end = std::min<u64>(rows->size(), offset + limit);
                    writer.Key(materials ? "materials" : "bindings"); writer.StartArray();
                    for (auto index = offset; index < end; ++index)
                    {
                        const auto row_index = (*rows)[static_cast<size_t>(index)];
                        if (!materials)
                        {
                            binding_records[row_index].Accept(writer);
                            if (buffer.GetSize() > kMaxResponseBytes)
                                throw std::runtime_error("response_too_large: use a smaller page limit");
                            continue;
                        }
                        const auto& material = material_records[row_index];
                        const auto& values = material["modes"][mode.c_str()];
                        writer.StartObject();
                        for (const auto* key : {"id", "name", "library"})
                        {
                            writer.Key(key); material[key].Accept(writer);
                        }
                        const auto& diagnostic = material["diagnostic"];
                        writer.Key("export_mode"); diagnostic["export_mode"].Accept(writer);
                        writer.Key("active_shader");
                        if (diagnostic.HasMember("surface") && diagnostic["surface"].IsObject() && diagnostic["surface"].HasMember("node_type"))
                            diagnostic["surface"]["node_type"].Accept(writer);
                        else
                            writer.String("");
                        writer.Key("first_failure");
                        if (diagnostic.HasMember("first_failure"))
                            diagnostic["first_failure"].Accept(writer);
                        else
                            writer.Null();
                        for (const auto* key : {"route", "object_ref_count", "slot_ref_count", "bake_identity_count", "reasons"})
                        {
                            writer.Key(key); values[key].Accept(writer);
                        }
                        if (values.HasMember("opportunities"))
                        {
                            writer.Key("opportunities"); values["opportunities"].Accept(writer);
                        }
                        writer.EndObject();
                        if (buffer.GetSize() > kMaxResponseBytes)
                            throw std::runtime_error("response_too_large: use a smaller page limit");
                    }
                    writer.EndArray();
                    writer.Key("total_count"); writer.Uint64(rows->size());
                    writer.Key("next_offset"); writer.Uint64(end);
                    writer.Key("has_more"); writer.Bool(end < rows->size());
                }
            }
            writer.EndObject();
            if (buffer.GetSize() > kMaxResponseBytes)
                throw std::runtime_error("response_too_large: use a smaller page limit");
            response.assign(buffer.GetString(), buffer.GetSize());
            return true;
        }
        catch (const std::exception& exception)
        {
            error = exception.what();
            response.clear();
            return false;
        }
    }
}
