#pragma once
#include "BuildPipeline/PackageManifest.h"

namespace Ailu::Build
{
    // CPU-only: DXC and root-signature serialization, never a GraphicsContext/device/PSO.
    AILU_API bool CookPackageShaders(const WString &engine_root, const WString &project_root, const BuildGraphResult &graph,
                                    const WString &output_root, Vector<PackageShaderRecord> &shaders, String &error, IBuildReporter *reporter = nullptr, const String &build_id = {});
}
