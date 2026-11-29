#pragma once

#include "BuildPipeline/PackageVerification.h"

namespace Ailu::Editor::BuildVerification
{
    // CPU-only adapter; callers own execution and cancellation, and no Editor runtime is required.
    Build::PackageVerificationResult VerifyPackage(const WString &package_directory, Build::IBuildReporter *reporter = nullptr,
                                                   const String &build_id = {});

    // Consumes a successful static report without rehashing the package on the UI thread or selecting an arbitrary EXE.
    bool ReadPublishedPackageReport(const WString &report_path, WString &package_path, WString &player_path, String &error);
}
