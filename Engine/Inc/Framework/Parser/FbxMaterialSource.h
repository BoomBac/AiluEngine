#pragma once

#include "Framework/Common/Path.h"
#include "Framework/Core/Containers/Map.h"

namespace Ailu
{
    // Reads only source Material records, not geometry. Ambiguous names are rejected, never guessed.
    AILU_API bool ReadFbxMaterialSourceIds(const Path &path, Map<String, u64> &ids, String &error);
}
