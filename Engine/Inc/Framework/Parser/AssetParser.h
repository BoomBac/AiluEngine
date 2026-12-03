#pragma once

#include "FbxParser.h"
#include "GltfParser.h"

namespace Ailu
{
    inline Scope<IMeshParser> CreateMeshParser(EMeshLoader loader)
    {
        if (loader == EMeshLoader::kFbx) return MakeScope<FbxParser>();
        if (loader == EMeshLoader::kGltf) return MakeScope<GltfParser>();
        return nullptr;
    }


}
