#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Framework/Math/ALMath.hpp"
#include "generated/TerrainAssetDocument.gen.h"

namespace Ailu
{
    ASTRUCT()
    struct AILU_API TerrainLayerDocument
    {
        GENERATED_BODY()

        APROPERTY()
        String _guid;
        APROPERTY()
        String _name;
        APROPERTY()
        String _albedo;
        APROPERTY()
        String _normal;
        APROPERTY()
        String _mask;
        APROPERTY()
        f32 _tile_size = 4.0f;
        APROPERTY()
        f32 _roughness = 0.8f;
        APROPERTY()
        f32 _normal_strength = 1.0f;
    };

    ASTRUCT()
    struct AILU_API TerrainAssetDocument
    {
        GENERATED_BODY()

        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        u32 _schema_version = 1u;
        APROPERTY()
        Vector2f _size = Vector2f(1024.0f, 1024.0f);
        APROPERTY()
        Math::Vector2UInt _height_resolution = Math::Vector2UInt(1025u, 1025u);
        APROPERTY()
        Math::Vector2UInt _weight_resolution = Math::Vector2UInt(1024u, 1024u);
        APROPERTY()
        Vector<TerrainLayerDocument> _layers;
        APROPERTY()
        String _recipe_json;
        APROPERTY()
        String _recipe_file;
        APROPERTY()
        u64 _recipe_hash = 0u;
        APROPERTY()
        u64 _recipe_bytes = 0u;
        APROPERTY()
        String _import_source;
        APROPERTY()
        String _import_encoding;
        APROPERTY()
        f32 _import_min_height = 0.0f;
        APROPERTY()
        f32 _import_max_height = 1.0f;
        APROPERTY()
        String _file;
        APROPERTY()
        u64 _payload_hash = 0u;
        APROPERTY()
        u64 _payload_bytes = 0u;
    };
}
