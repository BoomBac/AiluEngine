#pragma once
#include <string>
#include <vector>
namespace Ailu::Editor
{
    struct AssetDoctorFinding
    {
        std::string _rule, _severity, _confidence, _evidence, _source, _guid;
    };
    struct AssetDoctorEdge
    {
        std::string _source_guid, _target_guid, _kind, _origin;
    };
    struct AssetDoctorReport
    {
        std::string _project_file;
        std::vector<AssetDoctorFinding> _findings;
        std::vector<AssetDoctorEdge> _edges;
        std::vector<std::string> _coverage;
        std::vector<std::string> _node_guids;
        size_t _asset_count = 0;
    };
    bool IsAssetDoctorSourceAllowed(const std::string &source, const std::wstring &project_root, const std::wstring &engine_root);
    // Immutable file reader: no UI, Scene, resource loading or Editor service access.
    bool ReadAssetDoctorReport(const std::wstring &path, const std::wstring &expected_project, const std::wstring &expected_engine, AssetDoctorReport &out_report, std::string &error);
}
