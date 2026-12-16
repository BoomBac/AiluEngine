#include "Framework/Parser/AssetParser.h"
#include "Framework/Parser/FbxParser.h"
#include "Framework/Parser/GltfParser.h"

namespace Ailu
{
    Scope<IMeshParser> CreateMeshParser(EMeshLoader loader)
    {
        if (loader == EMeshLoader::kFbx)
            return MakeScope<FbxParser>();
        if (loader == EMeshLoader::kGltf)
            return MakeScope<GltfParser>();
        return nullptr;
    }
}
