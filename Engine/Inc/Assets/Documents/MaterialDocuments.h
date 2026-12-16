#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/SamplerTypes.h"

#include "generated/MaterialDocuments.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API AssetNamedUIntProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        u32 _value = 0u;
    };

    ASTRUCT()
    struct AILU_API AssetNamedFloatProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        f32 _value = 0.0f;
    };

    ASTRUCT()
    struct AILU_API AssetNamedVectorProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        Vector4f _value = Vector4f::kZero;
    };

    ASTRUCT()
    struct AILU_API AssetNamedIntVectorProperty
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        Vector4Int _value = Vector4Int::kZero;
    };

    ASTRUCT()
    struct AILU_API AssetTextureBinding
    {
        GENERATED_BODY()

        APROPERTY()
        String _name;
        APROPERTY()
        String _texture_guid;
        APROPERTY()
        Render::TextureSamplingSettings _sampling;
    };

    ACLASS()
    class AILU_API MaterialAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _shader_guid;
        APROPERTY()
        Vector<String> _keywords;
        APROPERTY()
        Vector<AssetNamedUIntProperty> _uint_properties;
        APROPERTY()
        Vector<AssetNamedFloatProperty> _float_properties;
        APROPERTY()
        Vector<AssetNamedVectorProperty> _vector_properties;
        APROPERTY()
        Vector<AssetNamedIntVectorProperty> _int_vector_properties;
        APROPERTY()
        Vector<AssetTextureBinding> _texture_properties;
        APROPERTY()
        Vector<String> _color_properties;
    };
}
