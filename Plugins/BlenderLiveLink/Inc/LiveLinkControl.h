#pragma once

#include "LiveLinkCommandQueue.h"
#include "LiveLinkServer.h"
#include <chrono>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <document.h>

namespace Ailu
{
    // Owner-thread metadata only. Socket state/requests cross threads through LiveLinkServer's bounded queue.
    class LiveLinkControl final
    {
    public:
        void RefreshConnection(const LiveLinkConnectionState& connection);
        void Tick();
        bool HandleMessage(const LiveLinkCommand& command);
        void ObserveApply(const LiveLinkCommand& command, bool succeeded);
        void TransportFailed(const char* message);
        bool Request(const char* action, std::string& response, std::string& error);
        bool Request(const char* action, const rapidjson::Value& arguments, std::string& response, std::string& error);
        std::string StatusJson() const;
        bool AnalysisJson(const rapidjson::Value& arguments, std::string& response, std::string& error) const;
        bool DetailedAnalysisJson(const char* method, const rapidjson::Value& arguments, std::string& response, std::string& error) const;

    private:
        struct Row
        {
            u64 _id = 0u;
            u64 _parent_id = 0u;
            std::string _kind;
            std::string _name;
            std::string _details;
            std::string _bake_status;
            std::string _reason;
            std::string _path;
            std::string _source_id;
            u32 _slot = 0u;
        };
        struct DetailedSnapshot
        {
            DetailedSnapshot();
            rapidjson::Document _data;
            std::unordered_map<std::string, rapidjson::SizeType> _materials;
            std::unordered_map<std::string, rapidjson::SizeType> _identities;
            std::unordered_set<std::string> _binding_ids;
            std::unordered_map<std::string, std::vector<rapidjson::SizeType>> _references;
            std::unordered_set<std::string> _reason_codes;
            std::unordered_map<std::string, std::unordered_set<std::string>> _opportunity_codes;
            mutable std::string _query_key;
            mutable std::vector<rapidjson::SizeType> _query_rows;
            bool _has_summary = false;
            size_t _record_count = 0u;
        };
        struct Counts
        {
            u64 _meshes = 0u;
            u64 _materials = 0u;
            u64 _textures = 0u;
            u64 _bakes = 0u;
        };

        void Fail(const char* message);
        void ClearPending();
        void AppendObjects(const rapidjson::Value& objects);
        void AppendDetails(const rapidjson::Value& details);
        void ValidateDetails() const;
        bool Busy() const noexcept;

        LiveLinkConnectionState _connection;
        u64 _revision = 0u;
        u64 _analysis_revision = 0u;
        std::string _state = "disconnected";
        std::string _message;
        std::string _error;
        std::string _scene_name;
        std::string _pending_scene;
        std::string _pending_source_path;
        std::string _request_id;
        std::string _action;
        std::string _requested_sync_mode;
        std::string _active_sync_mode;
        // Only a successful Engine-applied End advances this value; a failed target mode never replaces it.
        std::string _last_sync_mode;
        std::vector<Row> _rows;
        std::vector<Row> _pending_rows;
        std::unordered_map<std::string, u64> _pending_object_rows;
        std::unique_ptr<DetailedSnapshot> _details;
        std::unique_ptr<DetailedSnapshot> _pending_details;
        Counts _counts;
        Counts _pending_counts;
        size_t _pending_bytes = 0u;
        u64 _next_chunk = 0u;
        bool _analysis_started = false;
        bool _has_completed_analysis = false;
        bool _sync_started = false;
        bool _sync_failed = false;
        bool _external_sync = false;
        std::chrono::steady_clock::time_point _last_progress{};
    };
}
