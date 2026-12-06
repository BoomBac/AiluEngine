#include <Windows.h>

#include <filesystem>
#include <chrono>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    namespace fs = std::filesystem;

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            std::cerr << "FAIL: " << message << '\n';
            std::exit(1);
        }
    }

    void WriteText(const fs::path &path, const std::string &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
        Require(output.good(), "write fixture");
    }

    std::wstring QuoteArgument(const std::wstring &value)
    {
        std::wstring quoted = L"\"";
        for (const wchar_t character : value)
            quoted += character == L'\"' ? L"\\\"" : std::wstring(1, character);
        quoted += L"\"";
        return quoted;
    }

    DWORD RunTool(const fs::path &tool_path, const fs::path &working_directory, const std::wstring &arguments)
    {
        std::wstring command = QuoteArgument(tool_path.wstring()) + L" " + arguments;
        std::vector<wchar_t> command_line(command.begin(), command.end());
        command_line.push_back(L'\0');
        STARTUPINFOW startup_info{};
        startup_info.cb = sizeof(startup_info);
        PROCESS_INFORMATION process_info{};
        Require(CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                               working_directory.wstring().c_str(), &startup_info, &process_info) != FALSE,
                "launch AiluBuild");
        WaitForSingleObject(process_info.hProcess, INFINITE);
        DWORD exit_code = 10u;
        GetExitCodeProcess(process_info.hProcess, &exit_code);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        return exit_code;
    }
}

int main(int argc, char **argv)
{
    const bool preserve_artifacts = argc >= 2;
    const fs::path artifact_parent = preserve_artifacts ? fs::absolute(fs::path(argv[1])) : fs::temp_directory_path();
    const fs::path root = artifact_parent / (L"BuildCliSmoke_" + std::to_wstring(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    std::error_code error;
    if (!preserve_artifacts)
        fs::remove_all(root, error);
    fs::create_directories(root / L"Assets/Scenes");
    fs::create_directories(root / L"Library");
    fs::create_directories(root / L"Config");
    WriteText(root / L"Smoke.ailuproject", R"({
        "_file_version": 1,
        "_project_name": "BuildCliSmoke",
        "_engine_version": "0.0.0-legacy-fixture",
        "_project_guid": "10000000-0000-0000-0000-000000000001",
        "_startup_scene": "project://Scenes/main.almap"
    })");
    WriteText(root / L"Config/BuildProfiles.json", R"({
        "version": 1,
        "profiles": {
            "windows_development": {
                "platform": "windows_x64",
                "configuration": "development",
                "scenes": ["project://Scenes/main.almap"],
                "additionalAssets": [],
                "dynamicReferencePolicy": "warn",
                "packageFormat": "loose"
            }
        }
    })");
    WriteText(root / L"Library/AssetDatabase.json", R"({"assets":[
        {"guid":"10000000-0000-0000-0000-000000000002","path":"project://Scenes/main.almap",
         "type":"Ailu::SceneManagement::Scene"}
    ]})");
    WriteText(root / L"Assets/Scenes/main.almap", R"({
        "_header": {
            "_format_version": 1,
            "_guid": "10000000-0000-0000-0000-000000000002",
            "_asset_type": "Ailu::SceneManagement::Scene",
            "_asset_name": "main",
            "_dependencies": []
        },
        "_scene_format_version": 4,
        "_entities": []
    })");

#ifdef AILU_BUILD_ARTIFACT_ROOT
#ifdef _DEBUG
    const fs::path tool_path = fs::path(AILU_BUILD_ARTIFACT_ROOT) / L"out/test/bin/x64/debug/AiluBuild.exe";
#else
    const fs::path tool_path = fs::path(AILU_BUILD_ARTIFACT_ROOT) / L"out/test/bin/x64/release/AiluBuild.exe";
#endif
#else
    const fs::path tool_path = L"AiluBuild.exe";
#endif
    const fs::path project_path = root / L"Smoke.ailuproject";
    const fs::path report_path = root / L"Reports/collect report.json";
    const std::wstring collect_arguments = L"collect --project " + QuoteArgument(project_path.wstring()) +
        L" --profile windows_development --report " + QuoteArgument(report_path.wstring()) + L" --events=jsonl";
    Require(RunTool(tool_path, root, collect_arguments) == 0u, "collect succeeds for Unicode/space project path");
    Require(fs::is_regular_file(report_path), "collect report exists");
    Require(fs::is_regular_file(root / L"Reports/build-graph.json"), "graph report exists");
    Require(fs::is_regular_file(root / L"Reports/dependency-report.json"), "dependency report exists");

    const std::wstring bad_profile_arguments = L"validate --project " + QuoteArgument(project_path.wstring()) +
        L" --profile missing --report " + QuoteArgument((root / L"Reports/invalid.json").wstring());
    Require(RunTool(tool_path, root, bad_profile_arguments) == 2u, "invalid profile returns usage exit code");
    const std::wstring default_report_arguments = L"validate --project " + QuoteArgument(project_path.wstring()) + L" --profile missing";
    Require(RunTool(tool_path, root, default_report_arguments) == 2u,
            "default failure report preserves project-version logging until completion");
    Require(fs::is_regular_file(root / L"Saved/BuildReports/build-report.json"), "default failure report exists without explicit report option");
    const std::wstring missing_player_arguments = L"build --project " + QuoteArgument(project_path.wstring()) +
        L" --profile windows_development --no-build-player --report " +
        QuoteArgument((root / L"Reports/no-player.json").wstring());
    Require(RunTool(tool_path, root, missing_player_arguments) == 3u, "missing no-build-player binary fails build");

    if (!preserve_artifacts)
        fs::remove_all(root, error);
    std::cout << "PASS: AiluBuild CLI parsing, Unicode path, reports and exit codes\n";
    return 0;
}
