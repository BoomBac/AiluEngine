#include "AssetDoctor/AssetDoctorReport.h"
#include <algorithm>
#include <cctype>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace Ailu::Editor;
namespace fs = std::filesystem;
namespace
{
    unsigned s_checks = 0;
    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition) throw std::runtime_error(message);
    }
    void Write(const fs::path &path, const std::string &value) { std::ofstream(path, std::ios::binary) << value; }
    std::string Report(const fs::path &project, const fs::path &engine)
    {
        return "{\"schema\":\"ailu.asset_doctor.scan\",\"version\":1,\"inputs\":{\"project_file\":\"" + project.generic_string() +
               "\",\"engine_root\":\"" + engine.generic_string() + "\"},\"assets\":[{\"guid\":\"healthy\"}],\"diagnostics\":[" +
               "{\"rule_id\":\"MISSING_REFERENCE\",\"severity\":\"error\",\"confidence\":\"confirmed\",\"evidence\":{\"guid\":\"a\"}}]," +
               "\"coverage_gaps\":[\"partial\"],\"forward\":{\"a\":[{\"resolved_guid\":\"b\",\"kind\":\"runtime_required\",\"origin\":\"Fixture\"}]," +
               "\"b\":[{\"resolved_guid\":\"a\",\"kind\":\"build_input\",\"origin\":\"Cycle\"}]}}";
    }
}
int wmain(int argc, wchar_t **argv)
{
    try
    {
        Require(argc == 2, "explicit evidence root");
        const fs::path root(argv[1]), project = root / L"ProjectCase/Fixture.ailuproject", engine = root / L"EngineCase";
        fs::create_directories(project.parent_path()); fs::create_directories(engine);
        Write(project, "{}");
        const auto path = root / L"report.json";
        Write(path, Report(project, engine));
        AssetDoctorReport report; std::string error;
        Require(ReadAssetDoctorReport(path.wstring(), project.wstring(), engine.wstring(), report, error), "valid producer-shaped report");
        Require(report._findings.size() == 1 && report._edges.size() == 2 && report._coverage.size() == 1, "evidence/typed cycle rows retained");
        Require(std::find(report._node_guids.begin(), report._node_guids.end(), "healthy") != report._node_guids.end(), "healthy resource independently queryable");
        auto changed = project.wstring();
        std::transform(changed.begin(), changed.end(), changed.begin(), [](wchar_t value) { return std::towupper(value); });
        Require(ReadAssetDoctorReport(path.wstring(), changed, engine.wstring(), report, error), "drive and segment case variants use same file identity");
        const auto other = root / L"other.ailuproject"; Write(other, "{}");
        Require(!ReadAssetDoctorReport(path.wstring(), other.wstring(), engine.wstring(), report, error), "another existing project refused");
        Require(!ReadAssetDoctorReport(path.wstring(), project.wstring(), project.parent_path().wstring(), report, error), "foreign engine root refused");
        const auto asset = project.parent_path() / L"asset.alasset"; Write(asset, "{}");
        const auto external = root / L"outside.alasset"; Write(external, "{}");
        Require(IsAssetDoctorSourceAllowed(asset.generic_string(), project.parent_path().wstring(), engine.wstring()), "local project evidence navigation allowed");
        Require(!IsAssetDoctorSourceAllowed(external.generic_string(), project.parent_path().wstring(), engine.wstring()), "foreign project evidence navigation refused");
        Require(!IsAssetDoctorSourceAllowed("https://example.invalid/test", project.parent_path().wstring(), engine.wstring()), "URL evidence refused");
        Require(!IsAssetDoctorSourceAllowed("//server/share/file", project.parent_path().wstring(), engine.wstring()), "UNC evidence refused");
        Require(!IsAssetDoctorSourceAllowed((engine / L"missing").generic_string(), project.parent_path().wstring(), engine.wstring()), "missing source not navigable");
        Write(path, "{broken");
        Require(!ReadAssetDoctorReport(path.wstring(), project.wstring(), engine.wstring(), report, error), "malformed report refused");
        Require(!ReadAssetDoctorReport((root / L"missing.json").wstring(), project.wstring(), engine.wstring(), report, error), "missing report refused");
        std::cout << "PASS " << s_checks << " native report/model checks\n";
        return 0;
    }
    catch (const std::exception &error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}

