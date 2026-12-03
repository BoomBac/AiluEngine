#pragma once

#include "BuildPipeline/PackageVerification.h"

namespace Ailu::Editor::BuildVerification
{
    // Consumes a successful static report without rehashing the package on the UI thread or selecting an arbitrary EXE.
    bool ReadPublishedPackageReport(const WString &report_path, WString &package_path, WString &player_path, String &error);
}
