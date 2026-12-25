#pragma once

#include "Framework/Core/String.h"
#include "Framework/Platform/Api.h"
#include <memory>

namespace Ailu
{
    class Guid;
    namespace SceneManagement { class Scene; }

    namespace Render
    {
        // One viewport stroke at a time. Null means no override; a non-null empty string restores source.
        // The immutable payload is shared across render preparation and editor without altering the scene.
        using CloudCoveragePreview = std::shared_ptr<const String>;
        AILU_API CloudCoveragePreview ReadCloudCoveragePreview(const SceneManagement::Scene &scene, const Guid &entity);
        AILU_API bool ReplaceCloudCoveragePreview(const SceneManagement::Scene &scene, const Guid &entity,
                                                  const CloudCoveragePreview &expected, CloudCoveragePreview value);
    }
}
