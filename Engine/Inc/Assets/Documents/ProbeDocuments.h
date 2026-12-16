#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/StaticDiffuseProbeData.h"

#include "generated/ProbeDocuments.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API StaticDiffuseProbeDataAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Render::ProbeGridDesc _grid;
        // Flattened as 9 * probe_count Vector4f values to keep the asset format compact and generic.
        APROPERTY()
        Vector<Vector4f> _coefficients;
        APROPERTY()
        u64 _revision = 0u;
    };
}
