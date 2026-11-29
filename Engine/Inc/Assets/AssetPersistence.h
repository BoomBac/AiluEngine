#pragma once

#include "Framework/Common/Path.h"

namespace Ailu
{
    class JsonArchive;

    // Replace one serialized document/index only after its complete temporary write succeeds. Sidecars remain separate files.
    AILU_API bool SaveAssetArchiveAtomically(JsonArchive &archive, const Path &path);
    AILU_API bool SaveAssetTextAtomically(StringView text, const Path &path);
}
