#include "AssetDoctor/AssetDoctorReport.h"
#include <Ext/rapidjson/inc/document.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <filesystem>
#include <fstream>
#include <Windows.h>
namespace Ailu::Editor
{
    namespace
    {
        std::string TextField(const rapidjson::Value &value, const char *name)
        {
            return value.IsObject() && value.HasMember(name) && value[name].IsString()
                ? std::string(value[name].GetString(), value[name].GetStringLength()) : std::string{};
        }
        std::string JsonText(const rapidjson::Value &value)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            value.Accept(writer);
            return {buffer.GetString(), buffer.GetSize()};
        }
    }
    bool IsAssetDoctorSourceAllowed(const std::string &source, const std::wstring &project_root, const std::wstring &engine_root)
    {
        namespace fs = std::filesystem;
        if (source.empty() || source.find('\0') != std::string::npos) return false;
        const auto path = fs::u8path(source);
        if (!path.is_absolute() || path.native().starts_with(L"\\\\")) return false;
        std::error_code code;
        const auto canonical = fs::weakly_canonical(path, code);
        if (code || !fs::is_regular_file(canonical, code) || code) return false;
        for (const auto &root : {project_root, engine_root})
        {
            const auto base = fs::weakly_canonical(fs::path(root), code);
            if (code || base.empty()) continue;
            const auto prefix = base.wstring() + L"\\";
            const auto value = canonical.wstring();
            if (value.size() > prefix.size() && CompareStringOrdinal(value.c_str(), static_cast<int>(prefix.size()),
                prefix.c_str(), static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL) return true;
        }
        return false;
    }
    bool ReadAssetDoctorReport(const std::wstring &path, const std::wstring &expected_project, const std::wstring &expected_engine, AssetDoctorReport &out_report, std::string &error)
    {
        namespace fs = std::filesystem;
        std::error_code code;
        const auto bytes = fs::file_size(path, code);
        constexpr size_t kMaxReportBytes = 32u * 1024u * 1024u;
        if (code || bytes > kMaxReportBytes)
        {
            error = code ? "Report file is unavailable" : "Report exceeds 32 MiB; use the offline HTML report";
            return false;
        }
        std::ifstream stream(fs::path(path), std::ios::binary);
        std::string data(static_cast<size_t>(bytes), '\0');
        if (!stream.read(data.data(), static_cast<std::streamsize>(bytes))) { error = "Incomplete report read"; return false; }
        rapidjson::Document document;
        document.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(data.data(), data.size());
        if (document.HasParseError() || !document.IsObject() || TextField(document, "schema") != "ailu.asset_doctor.scan" ||
            !document.HasMember("version") || !document["version"].IsUint() || document["version"].GetUint() != 1u ||
            !document.HasMember("inputs") || !document["inputs"].IsObject() ||
            !document.HasMember("assets") || !document["assets"].IsArray() ||
            !document.HasMember("diagnostics") || !document["diagnostics"].IsArray() ||
            !document.HasMember("coverage_gaps") || !document["coverage_gaps"].IsArray())
        {
            error = "Invalid Asset Doctor v1 report schema";
            return false;
        }
        AssetDoctorReport result;
        result._project_file = TextField(document["inputs"], "project_file");
        const auto expected = fs::weakly_canonical(fs::path(expected_project), code);
        if (code || expected_project.empty() || result._project_file.empty()) { error = "Missing report project identity"; return false; }
        const auto actual = fs::weakly_canonical(fs::u8path(result._project_file), code);
        if (code || !fs::equivalent(actual, expected, code) || code) { error = "Report belongs to a different project"; return false; }
        const auto engine = TextField(document["inputs"], "engine_root");
        if (engine.empty() || !fs::equivalent(fs::u8path(engine), fs::path(expected_engine), code) || code)
        {
            error = "Report engine root does not match the explicitly selected engine root";
            return false;
        }
        constexpr size_t kMaxRows = 100000u;
        if (document["diagnostics"].Size() > kMaxRows) { error = "Too many report rows"; return false; }
        for (const auto &value : document["diagnostics"].GetArray())
        {
            AssetDoctorFinding finding;
            finding._rule = TextField(value, "rule_id");
            finding._severity = TextField(value, "severity");
            finding._confidence = TextField(value, "confidence");
            if (finding._rule.empty() || (finding._severity != "error" && finding._severity != "warning") || !value.HasMember("evidence"))
            {
                error = "Invalid diagnostic row";
                return false;
            }
            const auto &evidence = value["evidence"];
            finding._evidence = JsonText(evidence);
            finding._source = TextField(evidence, "source");
            if (finding._source.empty() && evidence.IsObject() && evidence.HasMember("sources") && evidence["sources"].IsArray())
                for (const auto &source : evidence["sources"].GetArray())
                    if (source.IsString()) { finding._source = source.GetString(); break; }
            finding._guid = TextField(evidence, "source_guid");
            if (finding._guid.empty()) finding._guid = TextField(evidence, "guid");
            result._findings.push_back(std::move(finding));
        }
        for (const auto &value : document["coverage_gaps"].GetArray())
        {
            if (!value.IsString()) { error = "Invalid coverage row"; return false; }
            result._coverage.emplace_back(value.GetString(), value.GetStringLength());
        }
        if (document.HasMember("forward"))
        {
            const auto &forward = document["forward"];
            if (!forward.IsObject()) { error = "Invalid forward index"; return false; }
            for (auto it = forward.MemberBegin(); it != forward.MemberEnd(); ++it)
            {
                if (!it->value.IsArray()) { error = "Invalid dependency rows"; return false; }
                for (const auto &value : it->value.GetArray())
                {
                    AssetDoctorEdge edge{std::string(it->name.GetString(), it->name.GetStringLength()), TextField(value, "resolved_guid"),
                                         TextField(value, "kind"), TextField(value, "origin")};
                    if (edge._target_guid.empty() || (edge._kind != "runtime_required" && edge._kind != "build_input" && edge._kind != "optional_runtime"))
                    {
                        error = "Invalid typed dependency edge";
                        return false;
                    }
                    if (result._edges.size() >= kMaxRows) { error = "Too many dependency rows"; return false; }
                    result._edges.push_back(std::move(edge));
                }
            }
        }
        for (const auto &asset : document["assets"].GetArray())
        {
            const auto guid = TextField(asset, "guid");
            if (!guid.empty()) result._node_guids.push_back(guid);
        }
        for (const auto &edge : result._edges)
        {
            result._node_guids.push_back(edge._source_guid);
            result._node_guids.push_back(edge._target_guid);
        }
        result._asset_count = document["assets"].Size();
        out_report = std::move(result);
        error.clear();
        return true;
    }
}
