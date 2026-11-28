#pragma once

#include "Framework/Common/Path.h"
#include "Framework/Core/Containers/Vector.h"

namespace Ailu::Build
{
    // Shared profile metadata editing for Editor and automation; roots still pass through normal collection/validation.
    class AILU_API BuildProfileStore
    {
    public:
        static bool ReadAdditionalAssets(const Path &path, const String &profile_name, Vector<String> &assets, String &error);
        static bool WriteAdditionalAssets(const Path &path, const String &profile_name, const Vector<String> &assets, String &error);
    };
}
