#pragma once

#include "BuildPipeline/BuildAssetGraph.h"

namespace Ailu::Build
{
    class IBuildReporter;

    struct AILU_API PackageVerificationResult
    {
        bool _success = false;
        bool _canceled = false;
        String _structure = "not_run";
        String _runtime_suite = "not_run";
        String _dependencies = "not_run";
        String _runtime = "not_run";
        String _runtime_suite_id;
        WString _player_path;
        u32 _asset_count = 0u;
        u64 _file_count = 0u;
        Vector<BuildDiagnostic> _diagnostics;
    };

    class AILU_API PackageVerifier final
    {
    public:
        static PackageVerificationResult Verify(const WString &package_directory, IBuildReporter *reporter = nullptr, const String &build_id = {});
        static bool IsReportPathSafe(const WString &package_directory, const WString &report_path, String &error);
    };
}
