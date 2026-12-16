#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Graph/GraphTypes.h"

#include "generated/GraphDocuments.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API GraphAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        u32 _version = 1u;
        APROPERTY()
        String _schema_type;
        APROPERTY()
        Vector<GraphNodeData> _nodes;
        APROPERTY()
        Vector<GraphLinkData> _links;
        APROPERTY()
        Vector<GraphCommentData> _comments;
    };
}
