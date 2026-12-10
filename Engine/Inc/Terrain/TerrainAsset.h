#pragma once

#include "Framework/Common/CpuPayload.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Vector.hpp"
#include "Objects/Object.h"
#include <span>
#include <memory>
#include "generated/TerrainAsset.gen.h"

namespace Ailu
{
    struct TerrainRecipe;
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
        String _import_source;
        String _import_encoding;
        f32 _import_min_height = 0.0f;
        f32 _import_max_height = 1.0f;
    };

    struct TerrainEditRect
    {
        Math::Vector2UInt _minimum = {0u, 0u};
        Math::Vector2UInt _maximum = {0u, 0u}; // Half-open; empty when either extent is zero.
        bool Empty() const { return _minimum.x >= _maximum.x || _minimum.y >= _maximum.y; }
    };

    struct TerrainMaskEditBlock
    {
        Guid _mask_guid = Guid::EmptyGuid();
        TerrainEditRect _rect;
    };

    enum class ETerrainPreviewSignal : u8 { kUpdate, kCancel, kPromote };

    struct TerrainPreviewPatch
    {
        TerrainEditRect _rect;
        u32 _row_pitch = 0u;
        Vector<u8> _bytes;
    };

    struct TerrainRenderUpdate
    {
        Guid _asset_guid = Guid::EmptyGuid();
        ObjectId _scene_identity = kInvalidObjectId;
        u64 _base_revision = 0u;
        u64 _session_generation = 0u;
        u64 _from_sequence = 0u;
        u64 _sequence = 0u;
        u64 _published_revision = 0u;
        u64 _target_content_hash = 0u;
        ETerrainPreviewSignal _signal = ETerrainPreviewSignal::kUpdate;
        Vector<TerrainPreviewPatch> _height_patches;
        Vector<TerrainPreviewPatch> _weight_patches;
    };

    struct TerrainPublishedChangeSet
    {
        u64 _from_snapshot_revision = 0u;
        u64 _to_snapshot_revision = 0u;
        u64 _source_content_hash = 0u;
        u64 _target_content_hash = 0u;
        Vector<TerrainEditRect> _dirty_height_blocks;
        Vector<TerrainEditRect> _dirty_weight_blocks;
        Vector<TerrainMaskEditBlock> _dirty_mask_blocks;
        bool _layout_changed = false;
        bool _terrain_metadata_changed = false;
        bool _mask_metadata_changed = false;
    };

    inline constexpr u32 kTerrainTileCells = 128u;
    inline constexpr u32 kTerrainPayloadVersion = 2u;
    inline constexpr u32 kTerrainPayloadHeaderBytes = 64u;
    inline constexpr u64 kTerrainMaxPayloadBytes = 128ull * 1024ull * 1024ull;

    // Layout validation is allocation-free and is also used before reading untrusted payload lengths.
    AILU_API bool IsCanonicalTerrainMaskGuid(const Guid &guid);
    AILU_API bool ValidateTerrainLayout(const TerrainData &data, u64 &height_count, u64 &weight_bytes, String *error = nullptr);
    AILU_API bool ValidateTerrainMetadata(const TerrainData &data, String *error = nullptr);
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
        const std::shared_ptr<const TerrainRecipe> &GetRecipe() const { return _recipe; }
        const std::shared_ptr<const TerrainPublishedChangeSet> &GetPublishedChangeSet() const { return _change_set; }
        // One successful initialization seals the snapshot; editing always constructs a new Object.
        bool SetData(TerrainData data, String *error = nullptr, std::shared_ptr<const TerrainRecipe> recipe = {},
                     std::shared_ptr<const TerrainPublishedChangeSet> change_set = {});
        CpuPayloadUsage GetCpuPayloadUsage() const final;
        u64 GetCpuPayloadBytes() const { return GetCpuPayloadUsage()._used_bytes; }

    private:
        TerrainData _data;
        std::shared_ptr<const TerrainRecipe> _recipe;
        std::shared_ptr<const TerrainPublishedChangeSet> _change_set;
        bool _initialized = false;
    };
}
