#include "BuildPipeline/BuildPipeline.h"
#include "BuildPipeline/RuntimeSuite.h"

#include "Framework/Common/Path.h"
#include "Framework/Common/Utils.h"
#include "Project/Project.h"

#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <format>
#include <system_error>

#include <Windows.h>

namespace Ailu::Build
{
    namespace
    {
        namespace fs = std::filesystem;

        String CommandName(EBuildCommand command)
        {
            switch (command)
            {
            case EBuildCommand::kValidate: return "validate";
            case EBuildCommand::kCollect: return "collect";
            case EBuildCommand::kBuild: return "build";
            case EBuildCommand::kVerify: return "verify";
            default: return "unknown";
            }
        }

        bool IsError(const BuildDiagnostic &diagnostic)
        {
            return diagnostic._severity == EBuildDiagnosticSeverity::kError;
        }

        void AddDiagnostic(BuildResult &result, String code, EBuildDiagnosticSeverity severity, WString source,
                           String message)
        {
            result._diagnostics.push_back(BuildDiagnostic{std::move(code), severity, Guid::EmptyGuid(), std::move(source),
                                                           {}, std::move(message)});
        }

        void ReportDiagnostic(IBuildReporter *reporter, const BuildDiagnostic &diagnostic)
        {
            if (reporter != nullptr)
                reporter->OnDiagnostic(diagnostic);
        }

        bool IsCanceled(IBuildReporter *reporter)
        {
            return reporter != nullptr && reporter->IsCancellationRequested();
        }

        String NewBuildId()
        {
            const u64 ticks = static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
            return std::format("local-{}", ticks);
        }

        WString DefaultEngineRoot()
        {
#ifdef AILU_SOURCE_ROOT
            return PathUtils::FormatFilePath((fs::path(ToWChar(AILU_SOURCE_ROOT)) / L"Engine/Res").wstring());
#else
            return {};
#endif
        }

        bool IsWithin(const fs::path &root, const fs::path &candidate)
        {
            std::error_code error;
            const fs::path normalized_root = fs::weakly_canonical(root, error);
            if (error)
                return false;
            error.clear();
            const fs::path normalized_candidate = fs::weakly_canonical(candidate, error);
            if (error)
                return false;
            auto root_it = normalized_root.begin();
            auto candidate_it = normalized_candidate.begin();
            for (; root_it != normalized_root.end() && candidate_it != normalized_candidate.end(); ++root_it, ++candidate_it)
            {
                if (_wcsicmp(root_it->c_str(), candidate_it->c_str()) != 0)
                    return false;
            }
            return root_it == normalized_root.end();
        }

        bool IsX64Executable(const WString &path)
        {
            DWORD binary_type = 0u;
            return GetBinaryTypeW(path.c_str(), &binary_type) != FALSE && binary_type == SCS_64BIT_BINARY;
        }

        bool RunPlayerBuild(const BuildRequest &request, IBuildReporter *reporter, const String &build_id,
                            WString &player_path, BuildDiagnostic &diagnostic)
        {
            String configuration = "debug";
            if (!request._profile_name.empty())
            {
                BuildGraphRequest graph_request;
                graph_request._project_file_path = request._project_file_path;
                graph_request._profile_name = request._profile_name;
                graph_request._engine_asset_root = request._engine_asset_root;
                const BuildGraphResult profile = BuildAssetGraphCollector::Collect(graph_request);
                configuration = profile._profile._configuration == "release" ? "release" : "debug";
            }

            const String preset = configuration == "debug" ? "build-debug" : "build-player-release";
            BuildProgressEvent event{build_id, "Build", 0u, 1u, {}, "Building Player"};
            if (reporter != nullptr)
                reporter->OnProgress(event);

#ifdef AILU_SOURCE_ROOT
            const WString source_root = PathUtils::FormatFilePath(ToWChar(AILU_SOURCE_ROOT));
#else
            diagnostic = {"PLAYER_BUILD_FAILED", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), {}, {},
                          "AiluBuild was built without AILU_SOURCE_ROOT"};
            return false;
#endif

            // The build tool can keep its own Engine DLL loaded while producing a new suite from explicit link targets.
            WString command = std::format(L"cmake -E env AILU_SKIP_TEST_ENGINE_DEPLOYMENT=1 cmake --build --preset {} --target package_player -- /m:1",
                                          ToWChar(preset));
            Vector<wchar_t> command_line(command.begin(), command.end());
            command_line.push_back(L'\0');
            STARTUPINFOW startup_info{};
            startup_info.cb = sizeof(startup_info);
            PROCESS_INFORMATION process_info{};
            if (!CreateProcessW(nullptr, command_line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                                source_root.c_str(), &startup_info, &process_info))
            {
                diagnostic = {"PLAYER_BUILD_FAILED", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), source_root,
                              {}, std::format("Could not start cmake ({})", GetLastError())};
                return false;
            }

            bool canceled = false;
            DWORD exit_code = STILL_ACTIVE;
            while (GetExitCodeProcess(process_info.hProcess, &exit_code) && exit_code == STILL_ACTIVE)
            {
                if (IsCanceled(reporter))
                {
                    canceled = true;
                    TerminateProcess(process_info.hProcess, 5u);
                    break;
                }
                WaitForSingleObject(process_info.hProcess, 100u);
            }
            WaitForSingleObject(process_info.hProcess, INFINITE);
            GetExitCodeProcess(process_info.hProcess, &exit_code);
            CloseHandle(process_info.hThread);
            CloseHandle(process_info.hProcess);
            if (canceled)
            {
                diagnostic = {"BUILD_CANCELED", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), {}, {},
                              "Player build was canceled"};
                return false;
            }
            if (exit_code != 0u)
            {
                diagnostic = {"PLAYER_BUILD_FAILED", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), source_root,
                              {}, std::format("cmake player build exited with {}", exit_code)};
                return false;
            }

            if (request._artifact_root.empty())
            {
                diagnostic = {"PLAYER_ARTIFACT_ROOT_REQUIRED", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), {},
                              {}, "Player build requires a runtime artifact root"};
                return false;
            }
            player_path = fs::path(request._artifact_root) / L"player/out/player/package/x64" /
                          ToWChar(configuration) / L"Player.exe";
            std::error_code error;
            if (!fs::is_regular_file(player_path, error) || !IsX64Executable(player_path))
            {
                diagnostic = {"PLAYER_BINARY_MISSING", EBuildDiagnosticSeverity::kError, Guid::EmptyGuid(), player_path,
                              {}, "Official runtime suite build completed without an x64 Player.exe"};
                return false;
            }
            if (reporter != nullptr)
                reporter->OnProgress(BuildProgressEvent{build_id, "Build", 1u, 1u, {}, "Player ready"});
            return true;
        }

        bool LoadManifestFiles(const fs::path &package_path, BuildResult &result, IBuildReporter *reporter)
        {
            const fs::path data_root = package_path / L"Data";
            const fs::path manifest_path = data_root / L"manifest.json";
            PackageManifest manifest;
            String error;
            if (!PackageManifestReader::Load(manifest_path.wstring(), data_root.wstring(), manifest, error))
            {
                AddDiagnostic(result, "MANIFEST_VERIFY_FAILED", EBuildDiagnosticSeverity::kError,
                              manifest_path.wstring(), error);
                ReportDiagnostic(reporter, result._diagnostics.back());
                return false;
            }
            result._asset_count = static_cast<u32>(manifest._assets.size());

            u64 file_count = 0u;
            for (const auto &asset : manifest._assets)
            {
                for (const auto &file : asset._files)
                {
                    u64 size = 0u;
                    const WString path = PackageManifestReader::ResolveDataPath(data_root.wstring(), file._path);
                    if (path.empty() || PackageManifestReader::HashFile(path, &size) != file._hash || size != file._size)
                    {
                        AddDiagnostic(result, "PAYLOAD_VERIFY_FAILED", EBuildDiagnosticSeverity::kError, path,
                                      "Manifest payload hash or size does not match");
                        ReportDiagnostic(reporter, result._diagnostics.back());
                        return false;
                    }
                    ++file_count;
                }
            }
            for (const auto &file : manifest._runtime_support_files)
            {
                u64 size = 0u;
                const WString path = PackageManifestReader::ResolveDataPath(data_root.wstring(), file._path);
                if (path.empty() || PackageManifestReader::HashFile(path, &size) != file._hash || size != file._size)
                {
                    AddDiagnostic(result, "PAYLOAD_VERIFY_FAILED", EBuildDiagnosticSeverity::kError, path,
                                  "Runtime support hash or size does not match");
                    ReportDiagnostic(reporter, result._diagnostics.back());
                    return false;
                }
                ++file_count;
            }
            RuntimeSuite suite;
            const fs::path suite_record = package_path / L"RuntimeSuite.json";
            if (!RuntimeSuiteReader::Load(suite_record.wstring(), suite, error))
            {
                const auto separator = error.find(':');
                const String code = error.starts_with("RUNTIME_") && separator != String::npos
                    ? error.substr(0u, separator) : "RUNTIME_SUITE_INVALID";
                AddDiagnostic(result, code.c_str(), EBuildDiagnosticSeverity::kError, suite_record.wstring(), error);
                ReportDiagnostic(reporter, result._diagnostics.back());
                return false;
            }
            if (manifest._runtime_suite_id.empty() || manifest._runtime_suite_id != suite._suite_id)
            {
                AddDiagnostic(result, "RUNTIME_SUITE_PROVENANCE_UNKNOWN", EBuildDiagnosticSeverity::kError, manifest_path.wstring(),
                              "Manifest runtimeSuiteId is missing or differs from RuntimeSuite.json; rebuild using the official package_player target");
                ReportDiagnostic(reporter, result._diagnostics.back());
                return false;
            }
            result._runtime_suite_id = suite._suite_id;
            if (reporter != nullptr)
                reporter->OnProgress(BuildProgressEvent{result._build_id, "Verify", file_count, file_count,
                                                        {}, "Package verified"});
            return true;
        }

        BuildGraphResult CollectGraph(const BuildRequest &request, IBuildReporter *reporter, const String &build_id,
                                      BuildResult &result)
        {
            BuildGraphRequest graph_request;
            graph_request._project_file_path = request._project_file_path;
            graph_request._profile_name = request._profile_name;
            graph_request._engine_asset_root = request._engine_asset_root.empty() ? DefaultEngineRoot()
                                                                                   : request._engine_asset_root;
            if (request._command == EBuildCommand::kCollect && !request._output_directory.empty())
                graph_request._output_directory = request._output_directory;
            if (reporter != nullptr)
                reporter->OnProgress(BuildProgressEvent{build_id, "Collect", 0u, 1u, {}, "Collecting asset graph"});
            BuildGraphResult graph = BuildAssetGraphCollector::Collect(graph_request);
            result._asset_count = graph._stats._asset_count;
            result._graph_path = graph._graph_path;
            result._dependency_report_path = graph._dependency_report_path;
            for (const auto &diagnostic : graph._diagnostics)
            {
                result._diagnostics.push_back(diagnostic);
                ReportDiagnostic(reporter, diagnostic);
            }
            if (reporter != nullptr)
                reporter->OnProgress(BuildProgressEvent{build_id, "Collect", graph._success ? 1u : 0u, 1u, {},
                                                        graph._success ? "Asset graph collected" : "Asset graph failed"});
            return graph;
        }

        String ReportJson(const BuildRequest &request, const BuildResult &result)
        {
            rapidjson::StringBuffer buffer;
            rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
            writer.StartObject();
            writer.Key("schema"); writer.Uint(1u);
            writer.Key("command"); writer.String(CommandName(request._command).c_str());
            writer.Key("buildId"); writer.String(result._build_id.c_str());
            writer.Key("runtimeSuiteId"); writer.String(result._runtime_suite_id.c_str());
            writer.Key("success"); writer.Bool(result._success);
            writer.Key("exitCode"); writer.Int(static_cast<i32>(result._exit_code));
            writer.Key("profile"); writer.String(request._profile_name.c_str());
            writer.Key("project"); writer.String(ToChar(request._project_file_path).c_str());
            writer.Key("package"); writer.String(ToChar(result._package_path).c_str());
            writer.Key("assetCount"); writer.Uint(result._asset_count);
            writer.Key("cookedCount"); writer.Uint(result._cooked_count);
            writer.Key("cacheHitCount"); writer.Uint(result._cache_hit_count);
            writer.Key("graphReport"); writer.String(ToChar(result._graph_path).c_str());
            writer.Key("dependencyReport"); writer.String(ToChar(result._dependency_report_path).c_str());
            writer.Key("stages"); writer.StartArray();
            for (const auto &stage : result._stages)
            {
                writer.StartObject();
                writer.Key("name"); writer.String(stage._name.c_str());
                writer.Key("success"); writer.Bool(stage._success);
                writer.Key("completed"); writer.Uint64(stage._completed);
                writer.Key("total"); writer.Uint64(stage._total);
                writer.Key("message"); writer.String(stage._message.c_str());
                writer.EndObject();
            }
            writer.EndArray();
            writer.Key("diagnostics"); writer.StartArray();
            for (const auto &diagnostic : result._diagnostics)
            {
                writer.StartObject();
                writer.Key("code"); writer.String(diagnostic._code.c_str());
                writer.Key("severity"); writer.String(IsError(diagnostic) ? "error" : "warning");
                writer.Key("source"); writer.String(ToChar(diagnostic._source).c_str());
                writer.Key("message"); writer.String(diagnostic._message.c_str());
                writer.EndObject();
            }
            writer.EndArray();
            writer.EndObject();
            return buffer.GetString();
        }
    }

    BuildResult BuildPipeline::Execute(const BuildRequest &request, IBuildReporter *reporter)
    {
        BuildResult result;
        result._build_id = request._build_id.empty() ? NewBuildId() : request._build_id;
        if (request._command == EBuildCommand::kVerify)
        {
            result._exit_code = EBuildExitCode::kVerifyFailed;
            if (request._package_directory.empty())
            {
                AddDiagnostic(result, "PACKAGE_REQUIRED", EBuildDiagnosticSeverity::kError, {},
                              "verify requires --package");
                ReportDiagnostic(reporter, result._diagnostics.back());
                return result;
            }
            result._package_path = request._package_directory;
            if (!LoadManifestFiles(fs::path(request._package_directory), result, reporter))
                return result;
            result._success = true;
            result._exit_code = EBuildExitCode::kSuccess;
            result._stages.push_back({"Verify", true, 1u, 1u, "Package verified"});
            return result;
        }

        if (request._project_file_path.empty() || request._profile_name.empty())
        {
            AddDiagnostic(result, "PROJECT_AND_PROFILE_REQUIRED", EBuildDiagnosticSeverity::kError, {},
                          "validate, collect and build require --project and --profile");
            ReportDiagnostic(reporter, result._diagnostics.back());
            result._exit_code = EBuildExitCode::kUsageError;
            return result;
        }
        BuildRequest normalized = request;
        if (normalized._engine_asset_root.empty())
            normalized._engine_asset_root = DefaultEngineRoot();
        Project project;
        if (!project.Load(normalized._project_file_path))
        {
            AddDiagnostic(result, "INVALID_PROJECT", EBuildDiagnosticSeverity::kError, normalized._project_file_path,
                          "Project descriptor could not be loaded");
            ReportDiagnostic(reporter, result._diagnostics.back());
            result._exit_code = EBuildExitCode::kUsageError;
            return result;
        }
        if (normalized._command == EBuildCommand::kBuild && !normalized._output_directory.empty() &&
            !IsWithin(fs::path(project.BuildDirectory()), fs::path(normalized._output_directory)))
        {
            AddDiagnostic(result, "INVALID_OUTPUT_DIRECTORY", EBuildDiagnosticSeverity::kError,
                          normalized._output_directory, "Output directory must be inside the project Build directory");
            ReportDiagnostic(reporter, result._diagnostics.back());
            result._exit_code = EBuildExitCode::kUsageError;
            return result;
        }
        const BuildGraphResult graph = CollectGraph(normalized, reporter, result._build_id, result);
        result._stages.push_back({"Collect", graph._success, graph._success ? 1u : 0u, 1u,
                                  graph._success ? "Asset graph collected" : "Asset graph failed"});
        if (IsCanceled(reporter))
        {
            result._exit_code = EBuildExitCode::kCanceled;
            AddDiagnostic(result, "BUILD_CANCELED", EBuildDiagnosticSeverity::kError, {}, "Build was canceled");
            ReportDiagnostic(reporter, result._diagnostics.back());
            return result;
        }
        if (!graph._success)
        {
            result._exit_code = EBuildExitCode::kUsageError;
            return result;
        }
        if (normalized._command == EBuildCommand::kValidate || normalized._command == EBuildCommand::kCollect)
        {
            result._success = true;
            result._exit_code = EBuildExitCode::kSuccess;
            return result;
        }

        WString player_path = normalized._player_path;
        BuildDiagnostic player_diagnostic;
        if (normalized._build_player)
        {
            if (!RunPlayerBuild(normalized, reporter, result._build_id, player_path, player_diagnostic))
            {
                result._diagnostics.push_back(player_diagnostic);
                ReportDiagnostic(reporter, player_diagnostic);
                result._exit_code = IsCanceled(reporter) ? EBuildExitCode::kCanceled : EBuildExitCode::kBuildFailed;
                return result;
            }
        }
        else if (player_path.empty() || !fs::is_regular_file(fs::path(player_path)) || !IsX64Executable(player_path))
        {
            AddDiagnostic(result, "PLAYER_BINARY_REQUIRED", EBuildDiagnosticSeverity::kError, player_path,
                          "--no-build-player requires an existing x64 Player.exe");
            ReportDiagnostic(reporter, result._diagnostics.back());
            result._exit_code = EBuildExitCode::kBuildFailed;
            return result;
        }

        PackageBuildRequest package_request;
        package_request._project_file_path = normalized._project_file_path;
        package_request._profile_name = normalized._profile_name;
        package_request._engine_asset_root = normalized._engine_asset_root;
        package_request._player_path = player_path;
        package_request._engine_config_path = normalized._engine_config_path;
        package_request._output_directory = normalized._output_directory;
        package_request._build_id = result._build_id;
        package_request._force_rebuild = normalized._rebuild_assets || normalized._clean;
        package_request._reporter = reporter;
        const PackageBuildResult package = PackageBuilder::Execute(package_request);
        result._package_path = package._package_path;
        result._asset_count = package._asset_count;
        result._cooked_count = package._cook_rebuilt_count;
        result._cache_hit_count = package._cook_cache_hit_count;
        result._diagnostics.insert(result._diagnostics.end(), package._diagnostics.begin(), package._diagnostics.end());
        result._stages.push_back({"Cook", package._success, package._cook_rebuilt_count + package._cook_cache_hit_count,
                                  package._asset_count, package._success ? "Cook completed" : "Cook failed"});
        result._stages.push_back({"Stage", package._success, package._success ? 1u : 0u, 1u,
                                  package._success ? "Package staged and committed" : "Package stage failed"});
        if (!package._success)
        {
            for (const auto &diagnostic : package._diagnostics)
                ReportDiagnostic(reporter, diagnostic);
            result._exit_code = IsCanceled(reporter) ? EBuildExitCode::kCanceled : EBuildExitCode::kBuildFailed;
            return result;
        }
        if (!LoadManifestFiles(fs::path(result._package_path), result, reporter))
        {
            result._exit_code = EBuildExitCode::kVerifyFailed;
            return result;
        }
        result._stages.push_back({"Verify", true, 1u, 1u, "Package verified"});
        result._success = true;
        result._exit_code = EBuildExitCode::kSuccess;
        return result;
    }

    bool BuildPipeline::WriteReport(const BuildRequest &request, const BuildResult &result, const WString &report_path)
    {
        if (report_path.empty())
            return false;
        std::error_code error;
        const fs::path path(report_path);
        if (!path.parent_path().empty())
        if (!path.parent_path().empty())
            fs::create_directories(path.parent_path(), error);
        if (error)
            return false;
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        if (!output)
            return false;
        const String json = ReportJson(request, result);
        output.write(json.data(), static_cast<std::streamsize>(json.size()));
        output.put('\n');
        return output.good();
    }
}
