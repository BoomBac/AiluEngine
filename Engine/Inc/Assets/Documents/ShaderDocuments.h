#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"

#include "generated/ShaderDocuments.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API ShaderAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _vs_entry;
        APROPERTY()
        String _ps_entry;
    };

    ACLASS()
    class AILU_API ComputeShaderAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
        APROPERTY()
        String _kernel;
    };

    ACLASS()
    class AILU_API ScriptAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _file;
    };
}
