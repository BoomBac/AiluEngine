#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Interface/ImportSettings.h"

#include "generated/TextureDocuments.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API Texture2DAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        TextureImportSetting _import_setting;
    };

    ACLASS()
    class AILU_API Texture3DAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
    };
}
