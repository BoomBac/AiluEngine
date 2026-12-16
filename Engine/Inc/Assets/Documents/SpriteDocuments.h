#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"

#include "generated/SpriteDocuments.gen.h"

namespace Ailu
{
    ACLASS()
    class AILU_API SpriteAssetDocument : public Object
    {
        GENERATED_BODY()
    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Guid _texture = Guid::EmptyGuid();
        APROPERTY()
        Vector4f _uv_rect = {0.0f,0.0f,1.0f,1.0f};
        APROPERTY()
        Vector2f _pivot = {0.5f,0.5f};
        APROPERTY()
        Vector2f _size = Vector2f::kOne;
        //九宫格slice,RLBT，靠近边界的像素不会被拉伸
        APROPERTY()
        Vector4f _border = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API SpriteAtlasEntryDocument
    {
        GENERATED_BODY()

        APROPERTY()
        Guid _guid = Guid::EmptyGuid();

        APROPERTY()
        String _name;

        APROPERTY()
        Vector4f _uv_rect = {0.0f, 0.0f, 1.0f, 1.0f};

        APROPERTY()
        Vector2f _pivot = {0.5f, 0.5f};

        APROPERTY()
        f32 _size = 1.0f;

        APROPERTY()
        Vector4f _border = Vector4f::kZero;
    };

    ACLASS()
    class AILU_API SpriteAtlasAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;

        APROPERTY()
        Guid _texture = Guid::EmptyGuid();

        APROPERTY()
        Vector<SpriteAtlasEntryDocument> _sprites;
    };
}
