#include "BuildPipeline/BuildPipeline.h"
#include "Framework/Common/CrashHandler.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/LogAppender.h"
#include "Framework/Common/BuildIdentity.h"
#include "Framework/Common/Path.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/Utils.h"
#include "Project/Project.h"

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <set>

#include <Windows.h>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;

    std::atomic_bool s_cancel_requested = false;

    BOOL WINAPI ConsoleControlHandler(DWORD control_type)
    {
        if (control_type == CTRL_C_EVENT || control_type == CTRL_BREAK_EVENT || control_type == CTRL_CLOSE_EVENT ||
            control_type == CTRL_SHUTDOWN_EVENT)
        {
            s_cancel_requested.store(true);
            return TRUE;
        }
        return FALSE;
    }

    struct ParsedArguments
    {
        Build::BuildRequest _request;
        bool _help = false;
        bool _events_jsonl = true;
        String _error;
    };

    void PrintUsage()
    {
        std::cout << "AiluBuild <validate|collect|build|verify> [options]\n"
                     "  --project <file.ailuproject> --profile <name>\n"
                     "  --package <directory>\n"
                     "  --engine-root <Engine/Res> --player <official-suite/Player.exe>\n"
                     "  --engine-config <EngineConfig.json> --output <directory>\n"
                     "  --report <build-report.json> --build-id <id>\n"
                     "  --no-build-player --rebuild-assets --clean --events=jsonl\n"
                     "AiluBuild --version | --version-json\n"
                     "Delivery requires sibling RuntimeSuite.json from package_player; legacy inputs report provenance unknown.\n"
                     "verify performs static checks only; runtime is not_run. Reports must remain outside the package.\n";
    }

    bool ReadValue(int &index, int argc, wchar_t **argv, WString &value, String &error)
    {
        if (index + 1 >= argc || argv[index + 1][0] == L'-')
        {
            error = "missing value for " + ToChar(argv[index]);
            return false;
        }
        value = argv[++index];
        return true;
    }

    bool MarkOption(std::set<String> &seen, const String &name, String &error)
    {
        if (!seen.emplace(name).second)
        {
            error = "duplicate option: " + name;
            return false;
        }
        return true;
    }

    ParsedArguments ParseArguments(int argc, wchar_t **argv)
    {
        ParsedArguments parsed;
        if (argc <= 1)
        {
            parsed._help = true;
            return parsed;
        }
        const WString command = argv[1];
        if (command == L"--help" || command == L"-h")
        {
            parsed._help = true;
            return parsed;
        }
        if (command == L"validate") parsed._request._command = Build::EBuildCommand::kValidate;
        else if (command == L"collect") parsed._request._command = Build::EBuildCommand::kCollect;
        else if (command == L"build") parsed._request._command = Build::EBuildCommand::kBuild;
        else if (command == L"verify") parsed._request._command = Build::EBuildCommand::kVerify;
        else
        {
            parsed._error = "unknown command: " + ToChar(command);
            return parsed;
        }

        std::set<String> seen;
        for (int index = 2; index < argc; ++index)
        {
            const WString argument = argv[index];
            const String name = ToChar(argument);
            if (argument == L"--project")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._project_file_path, parsed._error))
                    return parsed;
            }
            else if (argument == L"--profile")
            {
                WString value;
                if (!MarkOption(seen, name, parsed._error) || !ReadValue(index, argc, argv, value, parsed._error))
                    return parsed;
                parsed._request._profile_name = ToChar(value);
            }
            else if (argument == L"--package")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._package_directory, parsed._error))
                    return parsed;
            }
            else if (argument == L"--engine-root")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._engine_asset_root, parsed._error))
                    return parsed;
            }
            else if (argument == L"--player")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._player_path, parsed._error))
                    return parsed;
            }
            else if (argument == L"--engine-config")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._engine_config_path, parsed._error))
                    return parsed;
            }
            else if (argument == L"--output")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._output_directory, parsed._error))
                    return parsed;
            }
            else if (argument == L"--report")
            {
                if (!MarkOption(seen, name, parsed._error) ||
                    !ReadValue(index, argc, argv, parsed._request._report_path, parsed._error))
                    return parsed;
            }
            else if (argument == L"--build-id")
            {
                WString value;
                if (!MarkOption(seen, name, parsed._error) || !ReadValue(index, argc, argv, value, parsed._error))
                    return parsed;
                parsed._request._build_id = ToChar(value);
            }
            else if (argument == L"--no-build-player")
            {
                if (!MarkOption(seen, name, parsed._error))
                    return parsed;
                parsed._request._build_player = false;
            }
            else if (argument == L"--rebuild-assets")
            {
                if (!MarkOption(seen, name, parsed._error))
                    return parsed;
                parsed._request._rebuild_assets = true;
            }
            else if (argument == L"--clean")
            {
                if (!MarkOption(seen, name, parsed._error))
                    return parsed;
                parsed._request._clean = true;
            }
            else if (argument == L"--events=jsonl")
            {
                if (!MarkOption(seen, name, parsed._error))
                    return parsed;
                parsed._events_jsonl = true;
            }
            else if (argument == L"--events")
            {
                WString value;
                if (!MarkOption(seen, name, parsed._error) || !ReadValue(index, argc, argv, value, parsed._error))
                    return parsed;
                if (value != L"jsonl")
                {
                    parsed._error = "unsupported --events value; expected jsonl";
                    return parsed;
                }
            }
            else
            {
                parsed._error = "unknown option: " + name;
                return parsed;
            }
        }

        const auto command_value = parsed._request._command;
        if (command_value == Build::EBuildCommand::kVerify)
        {
            if (parsed._request._package_directory.empty() || !parsed._request._project_file_path.empty() ||
                !parsed._request._profile_name.empty() || !parsed._request._output_directory.empty())
                parsed._error = "verify requires --package and does not accept --project, --profile or --output";
        }
        else if (!parsed._request._package_directory.empty())
            parsed._error = "--package is valid only for verify";
        if (command_value == Build::EBuildCommand::kValidate &&
            (!parsed._request._player_path.empty() || !parsed._request._build_player))
            parsed._error = "validate does not accept player options";
        return parsed;
    }

    class ConsoleReporter final : public Build::IBuildReporter
    {
    public:
        explicit ConsoleReporter(bool events_jsonl) : _events_jsonl(events_jsonl) {}

        void OnProgress(const Build::BuildProgressEvent &event) override
        {
            if (!_events_jsonl)
                return;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(1u);
            writer.Key("buildId"); writer.String(event._build_id.c_str());
            writer.Key("kind"); writer.String("progress");
            writer.Key("stage"); writer.String(event._stage.c_str());
            writer.Key("completed"); writer.Uint64(event._completed);
            writer.Key("total"); writer.Uint64(event._total);
            writer.Key("assetGuid"); writer.String(event._asset_guid.c_str());
            writer.Key("message"); writer.String(event._message.c_str());
            writer.EndObject();
            std::cout << "AILUBUILD_EVENT:" << buffer.GetString() << '\n' << std::flush;
        }

        void OnDiagnostic(const Build::BuildDiagnostic &diagnostic) override
        {
            std::cerr << diagnostic._code << ": " << diagnostic._message;
            if (!diagnostic._source.empty())
                std::cerr << " [" << ToChar(diagnostic._source) << "]";
            std::cerr << '\n';
            if (!_events_jsonl)
                return;
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("version"); writer.Uint(1u);
            writer.Key("kind"); writer.String("diagnostic");
            writer.Key("code"); writer.String(diagnostic._code.c_str());
            writer.Key("severity"); writer.String(diagnostic._severity == Build::EBuildDiagnosticSeverity::kError
                                                       ? "error" : "warning");
            writer.Key("source"); writer.String(ToChar(diagnostic._source).c_str());
            writer.Key("message"); writer.String(diagnostic._message.c_str());
            writer.EndObject();
            std::cout << "AILUBUILD_EVENT:" << buffer.GetString() << '\n' << std::flush;
        }

        bool IsCancellationRequested() const override
        {
            return s_cancel_requested.load();
        }

    private:
        bool _events_jsonl = true;
    };

    WString DefaultReportPath(const Build::BuildRequest &request, const Build::BuildResult &result)
    {
        if (!request._report_path.empty())
            return request._report_path;
        if (request._command == Build::EBuildCommand::kVerify)
        {
            const auto package = fs::absolute(fs::path(result._package_path.empty() ? request._package_directory : result._package_path)).lexically_normal();
            const auto directory = package.parent_path() / (package.filename().wstring() + L".verify-reports");
            const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
            return (directory / (L"verify-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(tick) + L".json")).wstring();
        }
        std::error_code error;
        if (!fs::is_regular_file(request._project_file_path, error))
            return {};
        Project project;
        if (!project.Load(request._project_file_path))
            return {};
        const wchar_t *name = request._command == Build::EBuildCommand::kCollect ? L"collect-report.json"
                                                                                   : L"build-report.json";
        return (fs::path(project.SavedDirectory()) / L"BuildReports" / name).wstring();
    }

    void EmitFinished(const Build::BuildResult &result, const WString &report_path)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        writer.StartObject();
        writer.Key("version"); writer.Uint(1u);
        writer.Key("buildId"); writer.String(result._build_id.c_str());
        writer.Key("kind"); writer.String("finished");
        writer.Key("success"); writer.Bool(result._success);
        writer.Key("exitCode"); writer.Int(static_cast<i32>(result._exit_code));
        writer.Key("verification");
        const String verification = Build::BuildPipeline::VerificationJson(result._verification);
        writer.RawValue(verification.data(), verification.size(), rapidjson::kObjectType);
        writer.Key("report"); writer.String(ToChar(report_path).c_str());
        writer.EndObject();
        std::cout << "AILUBUILD_EVENT:" << buffer.GetString() << '\n' << std::flush;
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc == 2 && (std::wstring(argv[1]) == L"--version" || std::wstring(argv[1]) == L"--version-json"))
    {
        const auto &component = Ailu::GetAiluBuildBuildIdentity();
        const auto &engine = Ailu::GetEngineBuildIdentity();
        if (std::wstring(argv[1]) == L"--version-json")
            std::cout << "{\"componentIdentity\":" << component._identity_json << ",\"engineIdentity\":" << engine._identity_json << "}\n";
        else
            std::cout << Ailu::DescribeBuildIdentity(component, false) << "\nLoaded " << Ailu::DescribeBuildIdentity(engine, false) << '\n';
        return std::cout.good() ? 0 : 1;
    }
    SetConsoleCtrlHandler(ConsoleControlHandler, TRUE);
    ParsedArguments parsed = ParseArguments(argc, argv);
    if (parsed._help)
    {
        PrintUsage();
        return 0;
    }
    if (!parsed._error.empty())
    {
        std::cerr << parsed._error << '\n';
        PrintUsage();
        return static_cast<int>(Ailu::Build::EBuildExitCode::kUsageError);
    }

    if (parsed._request._command == Ailu::Build::EBuildCommand::kVerify)
    {
        // Resolve relative input before redirecting this tool process's logging cwd outside the inspected package.
        parsed._request._package_directory = fs::absolute(fs::path(parsed._request._package_directory)).lexically_normal().wstring();
        Ailu::Build::BuildResult initial;
        initial._build_id = parsed._request._build_id.empty() ? "verify-input" : parsed._request._build_id;
        initial._package_path = parsed._request._package_directory;
        const WString report = fs::absolute(fs::path(DefaultReportPath(parsed._request, initial))).lexically_normal().wstring();
        const WString log_path = (fs::path(report).parent_path() / ToWChar(Ailu::FileAppender::s_out_path)).wstring();
        String path_error;
        if (!Ailu::Build::PackageVerifier::IsReportPathSafe(initial._package_path, report, path_error) ||
            !Ailu::Build::PackageVerifier::IsReportPathSafe(initial._package_path, log_path, path_error))
        {
            initial._exit_code = Ailu::Build::EBuildExitCode::kUsageError;
            std::cerr << path_error << '\n';
            EmitFinished(initial, {});
            return static_cast<int>(initial._exit_code);
        }
        std::error_code path_status;
        fs::create_directories(fs::path(report).parent_path(), path_status);
        if (!path_status) fs::current_path(fs::path(report).parent_path(), path_status);
        if (path_status)
        {
            initial._exit_code = Ailu::Build::EBuildExitCode::kInternalError;
            std::cerr << "REPORT_DIRECTORY_UNAVAILABLE: " << path_status.message() << '\n';
            EmitFinished(initial, {});
            return static_cast<int>(initial._exit_code);
        }
        parsed._request._report_path = report;
    }
    if (parsed._request._command != Ailu::Build::EBuildCommand::kVerify && parsed._request._engine_asset_root.empty())
    {
#ifdef AILU_SOURCE_ROOT
        parsed._request._engine_asset_root = Ailu::PathUtils::FormatFilePath(
            (std::filesystem::path(Ailu::ToWChar(AILU_SOURCE_ROOT)) / L"Engine/Res").wstring());
#endif
    }
#ifdef AILU_BUILD_ARTIFACT_ROOT
    parsed._request._artifact_root = Ailu::ToWChar(AILU_BUILD_ARTIFACT_ROOT);
#endif
    if (parsed._request._command == Ailu::Build::EBuildCommand::kCollect &&
        parsed._request._output_directory.empty() && !parsed._request._report_path.empty())
        parsed._request._output_directory = std::filesystem::path(parsed._request._report_path).parent_path().wstring();
    if (parsed._request._command == Ailu::Build::EBuildCommand::kCollect &&
        parsed._request._output_directory.empty() && !parsed._request._report_path.empty())
        parsed._request._output_directory = std::filesystem::path(parsed._request._report_path).parent_path().wstring();
    Ailu::InstallCrashHandler();
    ConsoleReporter reporter(parsed._events_jsonl);
    Ailu::LogMgr::Init();
    LOG_INFO("[BuildIdentity] {}", Ailu::DescribeBuildIdentity(Ailu::GetAiluBuildBuildIdentity(), true));
    LOG_INFO("[LoadedEngine] {}", Ailu::DescribeBuildIdentity(Ailu::GetEngineBuildIdentity(), true));
    Ailu::TimeMgr::Init();
    Ailu::TimeMgr::Get().Initialize();
    Ailu::Build::BuildResult result;
    if (parsed._request._command != Ailu::Build::EBuildCommand::kVerify &&
        !std::filesystem::is_regular_file(parsed._request._project_file_path))
    {
        result._build_id = parsed._request._build_id.empty() ? "invalid-input" : parsed._request._build_id;
        result._exit_code = Ailu::Build::EBuildExitCode::kUsageError;
        result._diagnostics.push_back({"PROJECT_NOT_FOUND", Ailu::Build::EBuildDiagnosticSeverity::kError,
                                       Ailu::Guid::EmptyGuid(), parsed._request._project_file_path, {},
                                       "Project file does not exist"});
        reporter.OnDiagnostic(result._diagnostics.back());
    }
    else
    try
    {
        result = Ailu::Build::BuildPipeline::Execute(parsed._request, &reporter);
    }
    catch (const std::exception &exception)
    {
        result._exit_code = Ailu::Build::EBuildExitCode::kInternalError;
        result._build_id = parsed._request._build_id;
        std::cerr << "INTERNAL_EXCEPTION: " << exception.what() << '\n';
    }
    const Ailu::WString report_path = DefaultReportPath(parsed._request, result);
    if (!report_path.empty() && !Ailu::Build::BuildPipeline::WriteReport(parsed._request, result, report_path))
    {
        result._success = false;
        result._exit_code = Ailu::Build::EBuildExitCode::kInternalError;
        std::cerr << "REPORT_WRITE_FAILED: " << Ailu::ToChar(report_path) << '\n';
    }
    EmitFinished(result, report_path);
    Ailu::TimeMgr::Shutdown();
    Ailu::LogMgr::Shutdown();
    return static_cast<int>(result._exit_code);
}
