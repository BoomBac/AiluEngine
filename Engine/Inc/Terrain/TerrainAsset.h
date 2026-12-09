#pragma once

#include "Framework/Common/CpuPayload.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Vector.hpp"
#include "Objects/Object.h"
#include <span>
#include "generated/TerrainAsset.gen.h"

namespace Ailu
{
    struct TerrainLayer
    {
        Guid _guid = Guid::EmptyGuid();
        String _name;
        Guid _albedo = Guid::EmptyGuid();
        Guid _normal = Guid::EmptyGuid();
        Guid _mask = Guid::EmptyGuid();
        f32 _tile_size = 4.0f;
        f32 _roughness = 0.8f;
        f32 _normal_strength = 1.0f;
    };

    struct TerrainMask
    {
        Guid _guid = Guid::EmptyGuid();
        String _name;
        bool _protected = false;
        Vector<u8> _values; // Cell-centered UNorm8; exactly weight_resolution.x * weight_resolution.y.
    };

    struct TerrainData
    {
        Math::Vector2f _size = {1024.0f, 1024.0f};
        Math::Vector2UInt _height_resolution = {1025u, 1025u};
        Math::Vector2UInt _weight_resolution = {1024u, 1024u};
        Vector<f32> _heights;
        Vector<TerrainLayer> _layers;
        Vector<u8> _weights;
        Vector<TerrainMask> _masks;
        String _recipe_json; // Optional bounded authoring metadata. Runtime consumes only baked arrays; excluded from baked content hash.
        String _import_source;
        String _import_encoding;
        f32 _import_min_height = 0.0f;
        f32 _import_max_height = 1.0f;
    };

    inline constexpr u32 kTerrainTileCells = 128u;
    inline constexpr u32 kTerrainPayloadVersion = 2u;
    inline constexpr u32 kTerrainPayloadHeaderBytes = 64u;
    inline constexpr u64 kTerrainMaxPayloadBytes = 128ull * 1024ull * 1024ull;

    // Layout validation is allocation-free and is also used before reading untrusted payload lengths.
    AILU_API bool IsCanonicalTerrainMaskGuid(const Guid &guid);
    AILU_API bool ValidateTerrainLayout(const TerrainData &data, u64 &height_count, u64 &weight_bytes, String *error = nullptr);
    AILU_API bool ValidateTerrainData(const TerrainData &data, String *error = nullptr);
    AILU_API bool CreateFlatTerrain(Math::Vector2UInt resolution, Math::Vector2f size, f32 height, TerrainData &data, String *error = nullptr);
    AILU_API u64 TerrainPayloadHash(std::span<const u8> bytes);
    AILU_API bool SerializeTerrainPayload(const TerrainData &data, Vector<u8> &bytes, String *error = nullptr);
    // Caller supplies manifest size/resolution/layers. A mismatch or failure preserves the caller's previous data.
    AILU_API bool DeserializeTerrainPayload(std::span<const u8> bytes, TerrainData &data, String *error = nullptr);

    enum class ETerrainHeightEncoding : u8
    {
        kR16Unorm,
        kFloat32
    };

    // Little endian, row zero is minimum local Z. No gamma transform or implicit row flip.
    AILU_API bool ImportTerrainHeights(std::span<const u8> bytes, ETerrainHeightEncoding encoding, f32 min_height, f32 max_height,
                                     TerrainData &data, String *error = nullptr);

    // Inclusive source coordinates; height samples affect cells on both sides, weights are already cell-centered.
    AILU_API Vector<Math::Vector2UInt> TerrainDirtyTiles(const TerrainData &data, Math::Vector2UInt minimum, Math::Vector2UInt maximum,
                                                       bool height_samples = true);

    ACLASS()
    class AILU_API TerrainAsset : public Object, public ICpuPayloadProvider
    {
        GENERATED_BODY()

    public:
        TerrainAsset();
        explicit TerrainAsset(const String &name);
        TerrainAsset(const TerrainAsset &) = default;
        TerrainAsset(TerrainAsset &&) = delete;
        TerrainAsset &operator=(const TerrainAsset &) = delete;
        TerrainAsset &operator=(TerrainAsset &&) = delete;
        const TerrainData &GetData() const { return _data; }
        // One successful initialization seals the snapshot; editing always constructs a new Object.
        bool SetData(TerrainData data, String *error = nullptr);
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        u64 GetCpuPayloadBytes() const { return GetCpuPayloadUsage()._used_bytes; }

    private:
        TerrainData _data;
        bool _initialized = false;
    };
}
