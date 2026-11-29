#pragma once

#include "Framework/Platform/Api.h"
#include <string>

namespace Ailu
{
    // Immutable strings owned by the defining module, valid until that module unloads.
    struct BuildIdentity
    {
        const char *_component;
        const char *_product_version;
        const char *_source_revision;
        const char *_source_dirty;
        const char *_architecture;
        const char *_configuration;
        const char *_compiler;
        const char *_build_options;
        const char *_identity_json;
    };

    AILU_API const BuildIdentity &GetEngineBuildIdentity();
    const BuildIdentity &GetEditorBuildIdentity();
    const BuildIdentity &GetPlayerBuildIdentity();
    const BuildIdentity &GetAiluBuildBuildIdentity();
    AILU_API std::string DescribeBuildIdentity(const BuildIdentity &identity, bool json);
}
