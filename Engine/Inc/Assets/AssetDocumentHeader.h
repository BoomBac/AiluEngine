#pragma once

#include "Assets/AssetDependency.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/String.h"
#include "Framework/Core/ReflectionMacros.h"
#include "Framework/Platform/Api.h"

#include "generated/AssetDocumentHeader.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API AssetDocumentHeader
    {
        GENERATED_BODY()

        APROPERTY()
        u32 _format_version = kSerializedAssetDocumentVersion;
        APROPERTY()
        String _guid;
        APROPERTY()
        String _asset_type;
        APROPERTY()
        String _asset_name;
        APROPERTY()
        Vector<AssetDependency> _dependencies;
    };

    AILU_API bool LoadAssetDocumentHeader(const WString &sys_path, AssetDocumentHeader &header);
}
