#pragma once

#include "BuildPipeline/BuildAssetGraph.h"
#include "BuildPipeline/PackageManifest.h"

namespace Ailu::Build
{
    enum class EBuildCommand : u8
    {
        kValidate,
        kCollect,
        kBuild,
        kVerify,
    };

    enum class EBuildExitCode : i32
    {
        kSuccess = 0,
        kUsageError = 2,
        kBuildFailed = 3,
        kVerifyFailed = 4,
        kCanceled = 5,
        kInternalError = 10,
    };

    struct AILU_API BuildProgressEvent
    {
        String _build_id;
        String _stage;
        u64 _completed = 0u;
        u64 _total = 0u;
        String _asset_guid;
        String _message;
    };

    class AILU_API IBuildReporter
    {
    public:
        virtual ~IBuildReporter() = default;
        virtual void OnProgress(const BuildProgressEvent &event) = 0;
        virtual void OnDiagnostic(const BuildDiagnostic &diagnostic) = 0;
        virtual bool IsCancellationRequested() const = 0;
    };

    struct AILU_API BuildRequest
    {
        EBuildCommand _command = EBuildCommand::kBuild;
        WString _project_file_path;
        String _profile_name;
        WString _package_directory;
        WString _engine_asset_root;
        WString _artifact_root;
        WString _player_path;
        WString _engine_config_path;
        WString _output_directory;
        WString _report_path;
        String _build_id;
        bool _build_player = true;
        bool _rebuild_assets = false;
        bool _clean = false;
    };

    struct AILU_API BuildStageResult
    {
        String _name;
        bool _success = false;
        u64 _completed = 0u;
        u64 _total = 0u;
        String _message;
    };

    struct AILU_API BuildResult
    {
        bool _success = false;
        EBuildExitCode _exit_code = EBuildExitCode::kInternalError;
        String _build_id;
        String _runtime_suite_id;
        PackageVerificationResult _verification;
        WString _package_path;
        WString _report_path;
        WString _graph_path;
        WString _dependency_report_path;
        u32 _asset_count = 0u;
        u32 _cooked_count = 0u;
        u32 _cache_hit_count = 0u;
        Vector<BuildStageResult> _stages;
        Vector<BuildDiagnostic> _diagnostics;
    };

    class AILU_API BuildPipeline final
    {
    public:
        static BuildResult Execute(const BuildRequest &request, IBuildReporter *reporter = nullptr);
        static bool WriteReport(const BuildRequest &request, const BuildResult &result, const WString &report_path);
        static String VerificationJson(const PackageVerificationResult &verification);
    };
}
