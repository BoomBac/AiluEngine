#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"

#include "generated/AssetHeaderProbeDocument.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API AssetHeaderProbeDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
    };
}
