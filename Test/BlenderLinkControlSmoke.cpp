#include "../Plugins/BlenderLiveLink/Inc/LiveLinkControl.h"

#include <algorithm>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <stringbuffer.h>
#include <writer.h>

namespace
{
    using namespace Ailu;

    u32 s_checks = 0u;

    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    rapidjson::Document Parse(const std::string &json)
    {
        rapidjson::Document value;
        value.Parse(json.data(), json.size());
        Require(!value.HasParseError() && value.IsObject(), "Public model JSON must be a valid object");
        return value;
    }

    std::string Text(const rapidjson::Value &value, const char *key)
    {
        Require(value.HasMember(key) && value[key].IsString(), "Expected a JSON string field");
        return {value[key].GetString(), value[key].GetStringLength()};
    }

    std::string State(const LiveLinkControl &model)
    {
        return Text(Parse(model.StatusJson()), "state");
    }

    u64 Revision(const LiveLinkControl &model)
    {
        return Parse(model.StatusJson())["analysis_revision"].GetUint64();
    }

    LiveLinkCommand Command(u16 type, const std::string &json, u64 epoch = 1u)
    {
        LiveLinkCommand command;
        command._type = ELiveLinkCommandType::kMessage;
        command._protocol_version = 1u;
        command._message_type = type;
        command._connection_epoch = epoch;
        command._payload.assign(json.begin(), json.end());
        return command;
    }

    std::string Request(LiveLinkControl &model, const char *action)
    {
        std::string response, error;
        Require(model.Request(action, response, error), "A supported idle connection must accept a control request");
        const auto wire = Parse(response);
        Require(Text(wire, "action") == action, "Wire action must match the requested action");
        if (std::string_view(action) == "sync")
            Require(Text(wire, "mode") == "full", "Default Sync must explicitly request the compatible Full mode");
        else
            Require(!wire.HasMember("mode"), "Analyze must never send a Sync mode field");
        const std::string id = Text(wire, "request_id");
        Require(id.size() == 36u && id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-', "Requests need UUID identities");
        Require(Text(Parse(model.StatusJson()), "request_id") == id, "Pending status must correlate to the outgoing request");
        return id;
    }

    bool RejectRequest(LiveLinkControl &model, const char *action)
    {
        std::string response, error;
        const bool accepted = model.Request(action, response, error);
        Require(accepted || !error.empty(), "Rejected requests must explain why");
        return !accepted;
    }

    void Deliver(LiveLinkControl &model, u16 type, const std::string &id, const std::string &body, u64 epoch = 1u)
    {
        Require(model.HandleMessage(Command(type, "{\"request_id\":\"" + id + "\"," + body + "}", epoch)), "Control messages must be intercepted");
    }

    void Begin(LiveLinkControl &model, const std::string &id)
    {
        Deliver(model, 41u, id, R"("scene_name":"CPU control fixture","source_path":"F:/fixtures/source.blend")");
    }

    void Chunk(LiveLinkControl &model, const std::string &id, u64 index, const std::string &objects)
    {
        Deliver(model, 42u, id, "\"index\":" + std::to_string(index) + ",\"objects\":" + objects);
    }

    bool Page(const LiveLinkControl &model, u64 revision, u64 offset, u64 limit, std::string &response)
    {
        const auto arguments = Parse(std::format(R"({{"analysis_revision":{},"offset":{},"limit":{}}})", revision, offset, limit));
        std::string error;
        const bool success = model.AnalysisJson(arguments, response, error);
        Require(success || !error.empty(), "Rejected pages must explain why");
        return success;
    }

    void RequireNoPublishedRows(const LiveLinkControl &model)
    {
        const auto status = Parse(model.StatusJson());
        Require(!status["has_completed_analysis"].GetBool() && status["analysis_revision"].GetUint64() == 0u,
                "An invalid or incomplete snapshot must not advertise a completed analysis revision");
        Require(status["row_count"].GetUint64() == 0u && status["mesh_count"].GetUint64() == 0u &&
                status["material_count"].GetUint64() == 0u && status["texture_count"].GetUint64() == 0u,
                "Failed or reset analysis must not expose pending rows/counts");
        std::string response;
        Require(!Page(model, Revision(model), 0u, 256u, response), "Failed or reset analysis must not publish even an empty partial tree");
    }

    const char *kObjectWithRoutes = R"([{"id":"mesh-a","name":"Mesh A","mesh_name":"Shared geometry","instance_count":23,"materials":[
        {"slot":3,"id":"baked","name":"Baked","bake_status":"bake","reason":"Object coordinates require current bake route","textures":[
            {"name":"Baked color","path":"F:/cache/planned.png","usage":"color","kind":"planned"}]},
        {"slot":7,"id":"direct","name":"Direct","bake_status":"direct","reason":"Direct image","textures":[
            {"name":"Source color","path":"F:/fixtures/source.png","usage":"color","kind":"source","exists":true}]},
        {"slot":9,"id":"unknown","name":"Unknown","bake_status":"unknown","reason":"Unsupported closure","textures":[]}]}])";

    void PublishFixture(LiveLinkControl &model)
    {
        const std::string id = Request(model, "analyze");
        Require(State(model) == "analyzing", "Analyze must enter the busy state");
        Require(RejectRequest(model, "analyze") && RejectRequest(model, "sync"), "Busy Analyze must reject both repeated actions");
        Begin(model, id);
        Chunk(model, id, 0u, kObjectWithRoutes);
        std::string response;
        Require(!Page(model, Revision(model), 0u, 256u, response), "Pending chunks must not be pageable as a completed tree");
        Chunk(model, id, 1u, R"([{"id":"mesh-b","name":"Mesh B","mesh_name":"Geometry B","instance_count":0,"materials":[]}])");
        Deliver(model, 43u, id, R"("status":"completed")");
        const auto status = Parse(model.StatusJson());
        Require(Text(status, "state") == "ready" && status["row_count"].GetUint64() == 7u, "Only a complete correlated End publishes all seven rows");
        Require(status["mesh_count"].GetUint64() == 2u && status["material_count"].GetUint64() == 3u &&
                status["texture_count"].GetUint64() == 2u && status["bake_count"].GetUint64() == 1u,
                "Counts must preserve actual meshes, sparse slots, source/planned textures and bake classifications");
        Require(Text(status, "scene_name") == "CPU control fixture", "The completed snapshot must retain its scene identity");
    }

    void CheckSnapshotAndPages()
    {
        LiveLinkControl model;
        Require(State(model) == "disconnected" && RejectRequest(model, "analyze"), "Disconnected requests must fail");
        model.RefreshConnection({1u, true, false});
        Require(State(model) == "idle" && RejectRequest(model, "sync"), "Legacy peers must not enable manual control");
        model.RefreshConnection({1u, true, true});
        Require(RejectRequest(model, "unexpected"), "Unknown actions must fail without starting work");
        RequireNoPublishedRows(model);
        PublishFixture(model);
        const u64 revision = Revision(model);
        std::string response;
        Require(Page(model, revision, 0u, 2u, response), "The first bounded page must be readable");
        const auto first = Parse(response);
        Require(first["has_more"].GetBool() && first["next_offset"].GetUint64() == 2u && first["rows"].Size() == 2u,
                "Pagination must preserve a contiguous next offset");
        Require(first["rows"][0]["id"].GetUint64() == 1u && first["rows"][0]["parent_id"].GetUint64() == 0u &&
                Text(first["rows"][0], "kind") == "mesh" && Text(first["rows"][0], "details").find("23") != std::string::npos,
                "A mesh row must preserve instance metadata without expanding instances");
        Require(first["rows"][1]["parent_id"].GetUint64() == 1u && Text(first["rows"][1], "bake_status") == "bake" &&
                Text(first["rows"][1], "details") == "Slot 3", "Sparse material bindings must remain children of the actual mesh");
        Require(Page(model, revision, 2u, 1024u, response), "The remaining bounded page must be readable");
        const auto rest = Parse(response);
        Require(!rest["has_more"].GetBool() && rest["next_offset"].GetUint64() == 7u && rest["rows"].Size() == 5u,
                "The final page must terminate exactly at the committed row count");
        Require(rest["rows"][0]["parent_id"].GetUint64() == 2u && Text(rest["rows"][0], "path") == "F:/cache/planned.png" &&
                Text(rest["rows"][0], "details").find("not generated") != std::string::npos,
                "Planned texture paths must remain distinct from existing source files");
        Require(Text(rest["rows"][1], "bake_status") == "direct" && Text(rest["rows"][3], "bake_status") == "unknown" &&
                Text(rest["rows"][3], "reason") == "Unsupported closure", "Direct and Unknown routes must retain their independent evidence");
        Require(!Page(model, revision - 1u, 0u, 256u, response) && !Page(model, revision, 8u, 1u, response) &&
                !Page(model, revision, 0u, 0u, response) && !Page(model, revision, 0u, 1025u, response),
                "Stale revisions and invalid offsets/limits must be rejected");
        Require(Page(model, revision, 7u, 1u, response) && Parse(response)["rows"].Empty(), "An exact end-offset page must be empty and valid");
        const std::string before = model.StatusJson();
        model.RefreshConnection({1u, true, true});
        Require(model.StatusJson() == before, "An unchanged connection must not invalidate a completed snapshot");
        Require(!model.HandleMessage(Command(20u, "{}")), "Mesh payloads must remain available to the normal Session apply path");

        const std::string empty_id = Request(model, "analyze");
        RequireNoPublishedRows(model);
        Begin(model, empty_id);
        Chunk(model, empty_id, 0u, "[]");
        Deliver(model, 43u, empty_id, R"("status":"completed")");
        Require(State(model) == "ready" && Revision(model) > revision && Parse(model.StatusJson())["has_completed_analysis"].GetBool(),
                "A completed empty scene is a valid snapshot, unlike an unperformed analysis");
        Require(Page(model, Revision(model), 0u, 256u, response) && Parse(response)["rows"].Empty(), "A completed empty snapshot is pageable");
        const std::string sync_id = Request(model, "sync");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + sync_id + "\"}"), true);
        model.ObserveApply(Command(11u, "{}"), true);
        Require(State(model) == "ready", "Successful Sync must preserve ready state for a valid empty analysis");
    }

    void CheckCorrelationAndFailures()
    {
        LiveLinkControl model;
        model.RefreshConnection({1u, true, true});
        std::string id = Request(model, "analyze");
        const std::string pending = model.StatusJson();
        Deliver(model, 41u, "stale-request", R"("scene_name":"Stale","source_path":"F:/stale.blend")");
        Deliver(model, 43u, "stale-request", R"("status":"completed")");
        Require(model.StatusJson() == pending, "Stale responses must not alter the active request");
        Begin(model, id);
        Chunk(model, id, 1u, "[]");
        Require(State(model) == "failed", "A skipped first chunk must fail instead of publishing a partial tree");
        RequireNoPublishedRows(model);
        Deliver(model, 43u, id, R"("status":"completed")");
        Require(State(model) == "failed", "A late End must not resurrect a failed request");

        id = Request(model, "analyze");
        Begin(model, id);
        Chunk(model, id, 0u, kObjectWithRoutes);
        Deliver(model, 43u, id, R"("status":"failed","message":"Read-only analysis failed")");
        Require(State(model) == "failed", "A failed AnalysisEnd must discard all staged rows");
        RequireNoPublishedRows(model);

        id = Request(model, "analyze");
        Deliver(model, 43u, id, R"("status":"completed")");
        Require(State(model) == "failed", "A completed End without Begin is invalid");
        id = Request(model, "analyze");
        Begin(model, id);
        Begin(model, id);
        Require(State(model) == "failed", "A duplicate Begin must fail");
        id = Request(model, "analyze");
        Begin(model, id);
        Chunk(model, id, 0u, "[]");
        Chunk(model, id, 0u, "[]");
        Require(State(model) == "failed", "A duplicate chunk index must fail");
        id = Request(model, "analyze");
        Deliver(model, 44u, id, R"("action":"sync","status":"started")");
        Require(State(model) == "failed", "A correlated request with the wrong action must fail");

        PublishFixture(model);
        const u64 old_revision = Revision(model);
        id = Request(model, "analyze");
        Begin(model, id);
        Chunk(model, id, 0u, kObjectWithRoutes);
        model.RefreshConnection({1u, false, false});
        Require(State(model) == "disconnected", "Disconnect must abandon in-flight analysis");
        RequireNoPublishedRows(model);
        model.RefreshConnection({2u, true, true});
        const std::string new_id = Request(model, "analyze");
        Require(new_id != id, "A new epoch must receive a fresh request identity");
        Deliver(model, 43u, id, R"("status":"completed")", 2u);
        Require(State(model) == "analyzing", "A previous epoch's End must not finish a new request");
        const std::string after_reconnect = model.StatusJson();
        Deliver(model, 41u, new_id, R"("scene_name":"Old epoch","source_path":"F:/old.blend")", 1u);
        Deliver(model, 43u, new_id, R"("status":"completed")", 1u);
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + new_id + "\"}", 1u), true);
        model.ObserveApply(Command(11u, "{}", 1u), true);
        Require(model.StatusJson() == after_reconnect, "Old-epoch responses and Begin/End must be ignored even with the active request identity");
        std::string response;
        Require(!Page(model, old_revision, 0u, 256u, response), "Disconnect/reconnect must invalidate old page revisions");
        model.TransportFailed("Outgoing control queue rejected request");
        Require(State(model) == "failed" && RejectRequest(model, "unexpected"), "Transport failure must release the request and report failure");
        Request(model, "sync");
    }

    void CheckSyncCompletion()
    {
        LiveLinkControl model;
        model.RefreshConnection({1u, true, true});
        PublishFixture(model);
        std::string id = Request(model, "sync");
        Require(RejectRequest(model, "sync") && RejectRequest(model, "analyze"), "Pending Sync must reject repeated actions");
        Deliver(model, 44u, id, R"("action":"sync","status":"export_complete")");
        Require(State(model) == "syncing", "Sender export_complete is not Engine End apply evidence");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + id + "\"}", 99u), true);
        model.ObserveApply(Command(11u, "{}"), true);
        Require(State(model) == "syncing", "An End without the correlated Begin must not complete requested Sync");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + id + "\"}"), true);
        model.ObserveApply(Command(20u, "{}"), true);
        Deliver(model, 44u, id, R"("action":"sync","status":"export_complete")");
        Require(State(model) == "syncing", "Successful non-End apply and sender drain still cannot complete Sync");
        model.ObserveApply(Command(11u, "{}", 99u), true);
        Require(State(model) == "syncing", "A stale-epoch applied End cannot complete a new-epoch Sync");
        model.ObserveApply(Command(11u, "{}"), true);
        Require(State(model) == "ready", "Only a successful applied End completes Sync and retains the previous analysis");
        Deliver(model, 44u, id, R"("action":"sync","status":"failed","message":"Late old failure")");
        Require(State(model) == "ready", "Late sender results must not replace an applied End outcome");

        id = Request(model, "sync");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + id + "\"}"), true);
        model.ObserveApply(Command(20u, "{}"), false);
        model.ObserveApply(Command(11u, "{}"), true);
        Require(State(model) == "failed", "An earlier apply failure must survive a successful End callback");
        id = Request(model, "sync");
        model.ObserveApply(Command(10u, R"({"request_id":"wrong-request"})"), true);
        Require(State(model) == "failed" && RejectRequest(model, "sync"), "Uncorrelated Begin cannot satisfy the request or allow overlapping work");
        model.ObserveApply(Command(11u, "{}"), true);
        Require(State(model) == "failed", "An uncorrelated sync must not be relabeled successful on End");
        model.RefreshConnection({2u, true, false});
        model.ObserveApply(Command(10u, "{}", 2u), true);
        Require(State(model) == "syncing", "Legacy explicit FullSync still exposes real apply progress");
        model.ObserveApply(Command(11u, "{}", 2u), true);
        Require(State(model) == "idle", "Legacy explicit FullSync can finish without enabling manual-control capability");
    }

    std::string RequestMode(LiveLinkControl &model, const char *mode)
    {
        const auto arguments = Parse(std::format(R"({{"mode":"{}"}})", mode));
        std::string response, error;
        Require(model.Request("sync", arguments, response, error), "A negotiated idle connection must accept the requested Sync mode");
        const auto wire = Parse(response);
        Require(Text(wire, "action") == "sync" && Text(wire, "mode") == mode, "The real control wire payload must preserve the requested mode");
        const auto status = Parse(model.StatusJson());
        Require(Text(status, "sync_mode") == mode && Text(status, "sync_mode_state") == "active",
                "A requested mode is active, not already successfully applied");
        return Text(wire, "request_id");
    }

    void ApplySync(LiveLinkControl &model, const std::string &id, const char *mode, u64 epoch, bool end_succeeded = true)
    {
        model.ObserveApply(Command(10u, std::format(R"({{"request_id":"{}","sync_mode":"{}"}})", id, mode), epoch), true);
        model.ObserveApply(Command(11u, "{}", epoch), end_succeeded);
    }

    void CheckSyncModes()
    {
        LiveLinkControl model;
        auto status = Parse(model.StatusJson());
        Require(!status["sync_modes_supported"].GetBool() && Text(status, "sync_mode").empty()
                    && Text(status, "sync_mode_state") == "none", "An unsynchronized connection must not advertise a successful mode");
        model.RefreshConnection({1u, true, true});
        std::string response, error;
        const auto preview = Parse(R"({"mode":"preview"})");
        const auto before_preview = model.StatusJson();
        Require(!model.Request("sync", preview, response, error) && error.find("sync_modes_v1") != std::string::npos,
                "A legacy manual-control peer must reject Preview before any request can be sent");
        Require(model.StatusJson() == before_preview, "Unsupported Preview must not start work or change mode state");
        const std::string legacy_full = Request(model, "sync");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + legacy_full + "\"}"), true);
        model.ObserveApply(Command(11u, "{}"), true);
        status = Parse(model.StatusJson());
        Require(Text(status, "sync_mode") == "full" && Text(status, "sync_mode_state") == "last_successful",
                "A legacy Begin without sync_mode remains compatible with an explicitly Full request");

        const char *invalid_arguments[] = {R"({"mode":null})", R"({"mode":true})", R"({"mode":1})", R"({"mode":[]})",
            R"({"mode":{}})", R"({"mode":""})", R"({"mode":"PREVIEW"})", R"({"mode":"unknown"})",
            R"({"mode":"full\u0000preview"})", R"({"mode":"full","extra":true})", R"({"extra":"full"})",
            R"({"mode":"full","mode":"preview"})"};
        for (const auto json : invalid_arguments)
        {
            const auto arguments = Parse(json);
            const auto before = model.StatusJson();
            Require(!model.Request("sync", arguments, response, error) && !error.empty(), "Invalid Sync arguments must be rejected by the real model");
            Require(model.StatusJson() == before, "Rejected arguments must not mutate the last successful mode or request identity");
        }
        rapidjson::Document non_object;
        non_object.SetArray();
        Require(!model.Request("sync", non_object, response, error), "Non-object Sync arguments must be rejected");
        Require(!model.Request("analyze", preview, response, error), "Analyze cannot accept a Sync mode argument");
        model.RefreshConnection({2u, true, false, true});
        Require(Parse(model.StatusJson())["sync_modes_supported"].GetBool() && !model.Request("sync", preview, response, error),
                "Mode capability is independent and cannot substitute for manual control capability");
        model.RefreshConnection({3u, true, true, true});
        std::string id = RequestMode(model, "preview");
        Require(RejectRequest(model, "sync") && RejectRequest(model, "analyze"), "Changing mode while a Sync is active requires finishing that Sync");
        Deliver(model, 44u, id, R"("action":"sync","status":"export_complete")", 3u);
        Require(State(model) == "syncing" && Text(Parse(model.StatusJson()), "sync_mode_state") == "active",
                "Preview export_complete must not count as an applied Engine End");
        model.ObserveApply(Command(10u, "{\"request_id\":\"" + id + "\"}", 3u), true);
        Require(State(model) == "failed", "A Preview request receiving a legacy default-Full Begin must fail closed");
        model.ObserveApply(Command(11u, "{}", 3u), true);
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "sync_mode").empty(),
                "A mismatched mode cannot be relabeled successful by a later applied End");

        id = RequestMode(model, "preview");
        ApplySync(model, id, "preview", 2u);
        Require(State(model) == "syncing", "An old-epoch Preview Begin/End cannot complete the current request");
        ApplySync(model, id, "preview", 3u);
        status = Parse(model.StatusJson());
        Require(State(model) == "idle" && Text(status, "sync_mode") == "preview" && Text(status, "sync_mode_state") == "last_successful",
                "Only a matching successful Engine End records Preview as the last successful mode");
        id = RequestMode(model, "full");
        ApplySync(model, id, "full", 3u, false);
        status = Parse(model.StatusJson());
        Require(State(model) == "failed" && Text(status, "sync_mode") == "preview" && Text(status, "sync_mode_state") == "last_successful",
                "A failed Full switch must retain the previous successful Preview mode without advertising the failed target");
        id = RequestMode(model, "full");
        ApplySync(model, id, "full", 3u);
        Require(Text(Parse(model.StatusJson()), "sync_mode") == "full", "Switching to Full requires a new correlated Full Sync and applied End");
        id = RequestMode(model, "preview");
        ApplySync(model, id, "full", 3u);
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "sync_mode") == "full",
                "An explicit Begin mode mismatch must not replace the previous successful mode");
        model.ObserveApply(Command(10u, R"({"sync_mode":"preview"})", 3u), true);
        model.ObserveApply(Command(11u, "{}", 3u), true);
        Require(Text(Parse(model.StatusJson()), "sync_mode") == "preview", "An external Blender operator can identify its actual Preview Begin mode");
        model.ObserveApply(Command(10u, "{}", 3u), true);
        model.ObserveApply(Command(11u, "{}", 3u), true);
        Require(Text(Parse(model.StatusJson()), "sync_mode") == "full", "External legacy Begin metadata defaults to Full");
        model.ObserveApply(Command(10u, R"({"sync_mode":"unexpected"})", 3u), true);
        model.ObserveApply(Command(11u, "{}", 3u), true);
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "sync_mode") == "full",
                "Unknown external Begin modes must not overwrite the last successful mode");
        model.ObserveApply(Command(10u, R"({"sync_mode":true})", 3u), true);
        model.ObserveApply(Command(11u, "{}", 3u), true);
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "sync_mode") == "full",
                "Non-string external Begin modes must not be silently treated as Full");
        model.RefreshConnection({3u, false, false, false});
        status = Parse(model.StatusJson());
        Require(Text(status, "sync_mode").empty() && Text(status, "sync_mode_state") == "none" && !status["sync_modes_supported"].GetBool(),
                "Disconnect must clear both capability and last successful mode");
        model.RefreshConnection({4u, true, true, false});
        Require(!model.Request("sync", preview, response, error), "A new legacy epoch must renegotiate before Preview is allowed");
        const auto disconnected = model.StatusJson();
        ApplySync(model, "old-request", "preview", 3u);
        Require(model.StatusJson() == disconnected, "Stale previous-epoch mode completion must not restore a cleared mode");
        model.ObserveApply(Command(10u, R"({"sync_mode":"preview"})", 4u), true);
        model.ObserveApply(Command(11u, "{}", 4u), true);
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "sync_mode").empty(),
                "An unnegotiated external Preview must not be advertised as completed by the control model");
    }

    std::string EmptyObjects(u32 first, u32 count, u32 slots)
    {
        std::string objects = "[";
        for (u32 index = first; index < first + count; ++index)
        {
            if (index != first)
                objects += ',';
            objects += std::format(R"({{"id":"object-{}","name":"Bounded object","mesh_name":"CPU geometry","instance_count":0,"materials":[)", index);
            for (u32 slot = 0u; slot < slots; ++slot)
            {
                if (slot != 0u)
                    objects += ',';
                objects += std::format(R"({{"slot":{},"id":"mat","name":"Material","bake_status":"unknown","reason":"Bound fixture","textures":[]}})", slot);
            }
            objects += "]}";
        }
        return objects + ']';
    }

    void CheckBounds()
    {
        LiveLinkControl model;
        model.RefreshConnection({1u, true, true});
        std::string id = Request(model, "analyze");
        Require(model.HandleMessage(Command(41u, std::string(1024u * 1024u + 1u, ' '))), "Oversized control payload must be intercepted");
        Require(State(model) == "failed", "A payload above one MiB must fail closed");
        id = Request(model, "analyze");
        Deliver(model, 41u, id, "\"scene_name\":\"" + std::string(1025u, 'x') + "\",\"source_path\":\"F:/fixture.blend\"");
        Require(State(model) == "failed", "Oversized metadata strings must fail closed");
        id = Request(model, "analyze");
        Begin(model, id);
        std::string invalid = kObjectWithRoutes;
        const size_t planned = invalid.find("\"kind\":\"planned\"");
        invalid.insert(planned + std::string_view("\"kind\":\"planned\"").size(), ",\"exists\":true");
        Chunk(model, id, 0u, invalid);
        Require(State(model) == "failed", "Planned outputs cannot claim an existing generated file");
        RequireNoPublishedRows(model);

        id = Request(model, "analyze");
        Begin(model, id);
        for (u32 chunk = 0u; chunk < 50u; ++chunk)
            Chunk(model, id, chunk, EmptyObjects(chunk * 1000u, 1000u, 0u));
        Require(State(model) == "analyzing", "Exactly 50000 object metadata entries must stay within the declared object bound");
        Chunk(model, id, 50u, EmptyObjects(50000u, 1u, 0u));
        Require(State(model) == "failed", "The 50001st object must invalidate the entire pending snapshot");
        RequireNoPublishedRows(model);

        id = Request(model, "analyze");
        Begin(model, id);
        for (u32 chunk = 0u; chunk < 49u; ++chunk)
            Chunk(model, id, chunk, EmptyObjects(chunk * 1000u, 1000u, 3u));
        Chunk(model, id, 49u, EmptyObjects(49000u, 999u, 3u));
        Require(State(model) == "analyzing", "A bounded snapshot below 200000 logical tree rows must remain pending");
        Chunk(model, id, 50u, EmptyObjects(49999u, 1u, 4u));
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "error").find("200000") != std::string::npos,
                "A single object crossing the tree-row cap must fail independently of the object cap");
        RequireNoPublishedRows(model);

        id = Request(model, "analyze");
        Begin(model, id);
        // Padding is otherwise valid JSON metadata: aggregate wire bytes must still be bounded even with no object rows.
        const std::string padding(1024u * 1024u - 256u, 'x');
        for (u32 chunk = 0u; chunk < 65u && State(model) == "analyzing"; ++chunk)
            Deliver(model, 42u, id, std::format(R"("index":{},"objects":[],"padding":"{}")", chunk, padding));
        Require(State(model) == "failed" && Text(Parse(model.StatusJson()), "error").find("64 MiB") != std::string::npos,
                "Aggregate metadata must fail above 64 MiB even when individual chunks and row counts fit");
        RequireNoPublishedRows(model);
    }

    std::string DetailedRecords(u32 count, const char* fault = "", bool opportunities = false)
    {
        const std::string_view failure(fault);
        auto summary = Parse(R"({"kind":"summary","header":{"schema_version":1,"source_path":"F:/fixture.blend","scene_name":"Detailed fixture",
            "available_modes":["full","preview"],"coverage":{"complete":true},"duration_ms":1.0,"warnings":[]},"modes":{}})");
        auto& allocator = summary.GetAllocator();
        for (const auto* mode : {"full", "preview"})
        {
            const bool full = std::string_view(mode) == "full";
            auto counts = Parse(R"({"source_material_count":0,"object_count":1,"instance_count":0,"slot_ref_count":0,"bake_binding_count":0,
                "unique_bake_identity_count":0,"unknown_binding_count":0,"identity_amplification_ratio":null,"reason_histogram":[]})");
            counts["source_material_count"].SetUint(count);
            counts["slot_ref_count"].SetUint(count);
            const u32 bake_count = failure == "matched-timing" ? std::min(count, 2u) : count ? 1u : 0u;
            counts["bake_binding_count"].SetUint(full ? bake_count : 0u);
            counts["unique_bake_identity_count"].SetUint(full ? bake_count : 0u);
            if (full && count)
                counts["identity_amplification_ratio"].SetDouble(1.0);
            summary["modes"].AddMember(rapidjson::Value(mode, allocator), rapidjson::Value(counts, allocator), allocator);
        }
        if (opportunities)
        {
            auto extension = Parse(R"({"opportunities":[
                {"code":"CONSTANT_FOLDING","classification":"proven_lower_bound","mode":"full","affected_material_count":1,
                 "affected_identity_count":1,"provable_removed_identity_count":1,"remaining_bake_count":0,"unknown_scope":[],
                 "representative_evidence":["Constant Math fixture"],"required_engine_changes":"None","limitations":"Bounded fixture proof"},
                {"code":"NORMAL_STRENGTH","classification":"candidate","mode":"full","affected_material_count":1,
                 "affected_identity_count":1,"provable_removed_identity_count":null,"remaining_bake_count":null,"unknown_scope":["Engine support"],
                 "representative_evidence":[],"required_engine_changes":"Normal strength support","limitations":"Candidate only"}],
                "timing":{"status":"unavailable","reason":"No verified source/identity run match","run_id":"","coverage":{},"batches":[]}})");
            if (failure == "candidate-numeric-claim")
                extension["opportunities"][1u]["provable_removed_identity_count"].SetUint(1u);
            if (failure == "duplicate-opportunity")
                extension["opportunities"].PushBack(rapidjson::Value(extension["opportunities"][0u], extension.GetAllocator()), extension.GetAllocator());
            if (failure == "timing-unavailable-with-batch")
            {
                const auto batch = Parse(R"({"label":"Shared batch","wall_seconds":4.0,"semantics":"inclusive_batch_wall","material_count":2})");
                extension["timing"]["batches"].PushBack(rapidjson::Value(batch, extension.GetAllocator()), extension.GetAllocator());
            }
            if (failure == "matched-timing")
            {
                const auto timing = Parse(R"({"status":"matched","reason":"Verified batch fixture","run_id":"run-1","coverage":{"mode":"full"},
                    "batches":[{"batch_id":"batch-1","run_id":"run-1","identity_ids":["identity","identity-extra"],"resolution":2048,
                    "inclusive_batch_wall_us":4000000.0,"semantics":"inclusive_batch_wall","executed":true,"cache_hit":false,"pass_count":2,
                    "per_material_wall_us":null}]})");
                extension["timing"].CopyFrom(timing, extension.GetAllocator());
            }
            summary.AddMember("opportunities", rapidjson::Value(extension["opportunities"], allocator), allocator);
            summary.AddMember("timing", rapidjson::Value(extension["timing"], allocator), allocator);
        }
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartArray();
        if (failure != "missing-summary")
            summary.Accept(writer);
        for (u32 index = 0u; index < count; ++index)
        {
            const auto id = std::format("mat-{:03}", index);
            auto material = Parse(R"({"kind":"material","id":"","name":"Repeated","library":"","diagnostic":{"export_mode":"AUTO","channels":[],
                "first_failure":null},"modes":{"full":{"route":"direct","object_ref_count":1,"slot_ref_count":1,"bake_identity_count":0,"reasons":[]},
                "preview":{"route":"approximation","object_ref_count":1,"slot_ref_count":1,"bake_identity_count":0,"reasons":[]}}})");
            material["id"].SetString(id.c_str(), material.GetAllocator());
            if (index == 0u || (failure == "matched-timing" && index == 1u))
            {
                material["modes"]["full"]["route"].SetString("bake");
                material["modes"]["full"]["bake_identity_count"].SetUint(1u);
                material["modes"]["full"]["reasons"].PushBack("MATH_OPERATION", material.GetAllocator());
                if (opportunities)
                {
                    rapidjson::Value codes(rapidjson::kArrayType);
                    codes.PushBack(failure == "unknown-opportunity-material" ? rapidjson::Value("UNKNOWN_OPPORTUNITY") :
                        rapidjson::Value("CONSTANT_FOLDING"), material.GetAllocator());
                    codes.PushBack("NORMAL_STRENGTH", material.GetAllocator());
                    material["modes"]["full"].AddMember("opportunities", codes, material.GetAllocator());
                    const auto details = Parse(R"({"opportunity_details":[{"code":"CONSTANT_FOLDING","mode":"full",
                        "conditions":["All arithmetic inputs constant"],"remaining_blockers":[]}]})");
                    material.AddMember("opportunity_details", rapidjson::Value(details["opportunity_details"], material.GetAllocator()),
                        material.GetAllocator());
                }
            }
            material.Accept(writer);
            if (failure == "duplicate-material" && index == 0u)
                material.Accept(writer);
            auto binding = Parse(R"({"kind":"binding","id":"","material_id":"","object_id":"object","object_name":"Object","slot":0,
                "instance_count":0,"scene_row_id":2,"full":{"route":"direct","identity_id":"","reasons":[]},
                "preview":{"route":"approximation","identity_id":"","reasons":[]}})");
            binding["id"].SetString(std::format("binding-{}", index).c_str(), binding.GetAllocator());
            binding["material_id"].SetString(failure == "dangling-material" && index == 0u ? "missing" : id.c_str(), binding.GetAllocator());
            binding["slot"].SetUint(index);
            binding["scene_row_id"].SetUint(index + (failure == "wrong-scene-row" ? 1u : 2u));
            if (index == 0u || (failure == "matched-timing" && index == 1u))
            {
                binding["full"]["route"].SetString("bake");
                binding["full"]["identity_id"].SetString(index == 0u ? "identity" : "identity-extra", binding.GetAllocator());
            }
            binding.Accept(writer);
        }
        if (count)
        {
            auto identity = Parse(R"({"kind":"identity","id":"identity","material_id":"mat-000","mode":"full","resolution":2048,
                "identity_kind":"MESH_SLOT_SCALE_IDENTITY","ref_count":1})");
            if (failure == "wrong-ref-count")
                identity["ref_count"].SetUint(2u);
            identity.Accept(writer);
            if (failure == "matched-timing" && count > 1u)
            {
                identity["id"].SetString("identity-extra");
                identity["material_id"].SetString("mat-001");
                identity.Accept(writer);
            }
        }
        writer.EndArray();
        return {buffer.GetString(), buffer.GetSize()};
    }

    void PublishDetailed(LiveLinkControl& model, u32 count, const char* fault = "", bool opportunities = false)
    {
        const auto id = Request(model, "analyze");
        Deliver(model, 41u, id, R"("scene_name":"Detailed fixture","source_path":"F:/fixture.blend","analyzer_schema":1)");
        std::string objects = R"([{"id":"object","name":"Object","mesh_name":"Mesh","instance_count":0,"materials":[)";
        for (u32 index = 0u; index < count; ++index)
        {
            if (index)
                objects += ',';
            objects += std::format(R"({{"slot":{},"id":"mat-{:03}","name":"Repeated","bake_status":"{}","reason":"fixture","textures":[]}})",
                index, index, index == 0u || (std::string_view(fault) == "matched-timing" && index == 1u) ? "bake" : "direct");
        }
        objects += "]}]";
        Chunk(model, id, 0u, objects);
        Deliver(model, 42u, id, "\"index\":1,\"objects\":[],\"details\":" + DetailedRecords(count, fault, opportunities));
        if (std::string_view(fault) != "incomplete")
            Deliver(model, 43u, id, R"("status":"completed")");
    }

    bool DetailQuery(const LiveLinkControl& model, const char* method, const std::string& extra, std::string& response, u64 revision = 0u)
    {
        const auto arguments = Parse(std::format(R"({{"analysis_revision":{},"mode":"full"{}}})", revision ? revision : Revision(model), extra));
        std::string error;
        const bool result = model.DetailedAnalysisJson(method, arguments, response, error);
        Require(result || !error.empty(), "Detailed queries must explain rejection");
        return result;
    }

    void CheckDetailedAnalysis()
    {
        LiveLinkControl model;
        model.RefreshConnection({1u, true, true});
        std::string response;
        Require(!DetailQuery(model, "analysis_summary", "", response), "No snapshot cannot return detailed summary");
        PublishFixture(model);
        Require(!Parse(model.StatusJson())["detailed_analysis_supported"].GetBool(), "Legacy tree remains a valid non-detailed snapshot");
        Require(!DetailQuery(model, "query_materials", "", response), "Legacy peer cannot fabricate detailed rows");
        PublishDetailed(model, 257u);
        Require(State(model) == "ready" && Parse(model.StatusJson())["detailed_analysis_supported"].GetBool(), "Detailed End publishes both models atomically");
        Require(DetailQuery(model, "analysis_summary", "", response), "Detailed summary must be queryable");
        Require(Parse(response)["summary"]["source_material_count"].GetUint() == 257u, "Summary must come from the same detailed snapshot");
        Require(DetailQuery(model, "query_materials", ",\"limit\":256", response), "First 256 rows must be available");
        auto page = Parse(response);
        Require(page["materials"].Size() == 256u && page["has_more"].GetBool() && Text(page["materials"][0u], "id") == "mat-000",
            "Stable name sorting uses source ID as tie-break");
        Require(DetailQuery(model, "query_materials", ",\"offset\":256,\"limit\":256", response), "Row 257 must be reachable");
        page = Parse(response);
        Require(page["materials"].Size() == 1u && !page["has_more"].GetBool(), "Final detailed page must report exact count");
        Require(DetailQuery(model, "query_materials",
            ",\"route\":\"bake\",\"reason\":\"MATH_OPERATION\",\"sort_by\":\"bake_identity_count\",\"descending\":true", response)
            && Parse(response)["total_count"].GetUint() == 1u, "Route, reason and numeric sorting share one stable snapshot");
        Require(DetailQuery(model, "query_materials", ",\"search\":\"REPEATED\",\"limit\":1", response)
            && Parse(response)["total_count"].GetUint() == 257u, "Name/library search must be ASCII case-insensitive");
        Require(DetailQuery(model, "inspect_material", ",\"material_id\":\"mat-000\"", response)
            && Parse(response)["material"]["diagnostic"].IsObject(), "Inspect returns bounded channel diagnostics");
        Require(DetailQuery(model, "query_material_references", ",\"material_id\":\"mat-000\",\"identity_id\":\"identity\"", response)
            && Parse(response)["bindings"][0u]["scene_row_id"].GetUint() == 2u, "Reference pages preserve validated Scene jump row IDs");
        for (const auto* extra : {",\"limit\":0", ",\"limit\":257", ",\"offset\":258", ",\"mode\":\"preview\"", ",\"unknown\":1",
            ",\"reason\":\"not-present\"", ",\"sort_by\":\"pixels\"", ",\"descending\":1", ",\"route\":\"invalid\""})
            Require(!DetailQuery(model, "query_materials", extra, response), "Invalid detailed query arguments must fail without mutation");
        Require(!DetailQuery(model, "inspect_material", ",\"material_id\":\"missing\"", response), "Unknown material cannot return empty success");
        Require(!DetailQuery(model, "analysis_summary", "", response, Revision(model) + 1u), "Every detailed query pins the analysis revision");
        const auto current = Revision(model);
        PublishDetailed(model, 1u, "incomplete");
        Require(!DetailQuery(model, "analysis_summary", "", response, current), "New incomplete analysis must revoke old detailed data");
        model.TransportFailed("test reset");
        for (const auto* fault : {"missing-summary", "duplicate-material", "dangling-material", "wrong-scene-row", "wrong-ref-count"})
        {
            PublishDetailed(model, 1u, fault);
            Require(State(model) == "failed", "Invalid details must fail closed before publication");
            RequireNoPublishedRows(model);
        }
        auto bad_id = Request(model, "analyze");
        Deliver(model, 41u, bad_id, R"("scene_name":"Detailed fixture","source_path":"F:/fixture.blend","analyzer_schema":2)");
        Require(State(model) == "failed", "Unknown detailed schema must not be silently interpreted as schema 1");
        for (const auto& invalid : {std::string(R"([{"kind":"summary","kind":"material"}])"),
            std::string(R"([{"kind":"material","id":"bad","name":")") + std::string(8193u, 'x') + R"("}])",
            std::string("[{\"kind\":\"material\",\"nested\":") + std::string(34u, '[') + "0" + std::string(34u, ']') + "}]"})
        {
            bad_id = Request(model, "analyze");
            Deliver(model, 41u, bad_id, R"("scene_name":"Detailed fixture","source_path":"F:/fixture.blend","analyzer_schema":1)");
            Deliver(model, 42u, bad_id, "\"index\":0,\"objects\":[],\"details\":" + invalid);
            Require(State(model) == "failed", "Duplicate fields, oversized strings and excessive JSON depth must fail closed");
            RequireNoPublishedRows(model);
        }
        bad_id = Request(model, "analyze");
        Begin(model, bad_id);
        Deliver(model, 42u, bad_id, "\"index\":0,\"objects\":[],\"details\":" + DetailedRecords(0u));
        Require(State(model) == "failed", "Legacy Begin cannot publish unnegotiated details");
        PublishDetailed(model, 0u);
        Require(DetailQuery(model, "analysis_summary", "", response)
            && Parse(response)["summary"]["identity_amplification_ratio"].IsNull(), "Empty material set keeps zero-denominator statistics null");
        model.RefreshConnection({2u, false, false});
        Require(!DetailQuery(model, "analysis_summary", "", response), "Disconnect must revoke detailed snapshot ownership");
    }

    void CheckOpportunities()
    {
        LiveLinkControl model;
        model.RefreshConnection({1u, true, true});
        PublishDetailed(model, 2u, "", true);
        Require(State(model) == "ready", "Valid opportunity catalog must publish with the same snapshot");
        std::string response;
        Require(DetailQuery(model, "analysis_summary", "", response), "Opportunity summary must be queryable");
        const auto summary = Parse(response);
        Require(summary["summary"]["opportunities"].Size() == 2u
            && Text(summary["summary"]["timing"], "status") == "unavailable", "Summary preserves typed opportunities and unavailable timing");
        Require(summary["summary"]["opportunities"][1u]["provable_removed_identity_count"].IsNull(), "Candidates cannot claim proven removal");
        Require(DetailQuery(model, "query_materials", ",\"opportunity\":\"CONSTANT_FOLDING\"", response)
            && Parse(response)["total_count"].GetUint() == 1u, "Opportunity filters use explicit mode-specific membership");
        Require(DetailQuery(model, "query_materials", ",\"opportunity\":\"NORMAL_STRENGTH\",\"reason\":\"MATH_OPERATION\"", response)
            && Parse(response)["total_count"].GetUint() == 1u, "Opportunity and reason filters combine independently");
        Require(DetailQuery(model, "query_materials", "", response) && Parse(response)["total_count"].GetUint() == 2u,
            "Resetting opportunity filter changes the cached query result");
        const auto before = model.StatusJson();
        Require(!DetailQuery(model, "query_materials", ",\"opportunity\":\"UNKNOWN_OPPORTUNITY\"", response), "Unknown opportunity must explicitly fail");
        Require(model.StatusJson() == before, "Rejected opportunity query must preserve snapshot/control state");
        auto preview = Parse(std::format(R"({{"analysis_revision":{},"mode":"preview"}})", Revision(model)));
        std::string error;
        Require(model.DetailedAnalysisJson("analysis_summary", preview, response, error)
            && Parse(response)["summary"]["opportunities"].Empty(), "Full opportunities cannot leak into Preview summary");
        preview.AddMember("opportunity", "CONSTANT_FOLDING", preview.GetAllocator());
        Require(!model.DetailedAnalysisJson("query_materials", preview, response, error), "A Full-only opportunity is unknown in Preview");
        Require(DetailQuery(model, "inspect_material", ",\"material_id\":\"mat-000\"", response)
            && Parse(response)["material"]["opportunity_details"].Size() == 1u, "Inspect preserves actual conditions and remaining blockers");
        for (const auto* fault : {"candidate-numeric-claim", "duplicate-opportunity", "unknown-opportunity-material", "timing-unavailable-with-batch"})
        {
            PublishDetailed(model, 2u, fault, true);
            Require(State(model) == "failed", "Malformed opportunity/timing metadata must not publish");
            RequireNoPublishedRows(model);
        }
        PublishDetailed(model, 2u, "matched-timing", true);
        Require(DetailQuery(model, "analysis_summary", "", response), "Verified timing batch must be queryable without allocation to materials");
        const auto timing = Parse(response);
        Require(timing["summary"]["timing"]["batches"][0u]["identity_ids"].Size() == 2u
            && timing["summary"]["timing"]["batches"][0u]["per_material_wall_us"].IsNull(), "One shared batch remains one unallocated wall duration");
        PublishDetailed(model, 2u);
        Require(DetailQuery(model, "analysis_summary", "", response)
            && !Parse(response)["summary"].HasMember("opportunities"), "Older detailed snapshots without opportunities remain queryable");
        Require(!DetailQuery(model, "query_materials", ",\"opportunity\":\"CONSTANT_FOLDING\"", response),
            "Legacy missing opportunity catalog is explicit unavailable");
    }
}

int main()
{
    try
    {
        CheckSnapshotAndPages();
        CheckCorrelationAndFailures();
        CheckSyncCompletion();
        CheckSyncModes();
        CheckBounds();
        CheckDetailedAnalysis();
        CheckOpportunities();
        std::cout << "BlenderLinkControlSmoke PASS " << s_checks
                  << " checks: CPU owner model only; no socket, bpy, Session apply, persistence or GPU completion claim\n";
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "BlenderLinkControlSmoke FAIL after " << s_checks << " checks: " << error.what() << '\n';
        return 1;
    }
}
