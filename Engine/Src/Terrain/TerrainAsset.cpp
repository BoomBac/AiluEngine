#include "Terrain/TerrainAsset.h"
#include "Terrain/TerrainAuthoring.h"
#include "Framework/Core/FnvHash.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace Ailu
{
    namespace
    {
        constexpr u64 kHeaderBytes = kTerrainPayloadHeaderBytes;
        constexpr u8 kMagic[] = {'A', 'I', 'L', 'U', 'T', 'R', 'N', '1'};

        bool Fail(String *error, String message)
        {
            if (error)
            {
                *error = std::move(message);
            }
            return false;
        }

        bool ValidResolution(u32 resolution)
        {
            return resolution >= 129u && resolution <= 2049u && ((resolution - 1u) & (resolution - 2u)) == 0u;
        }

        void Write32(Vector<u8> &bytes, u32 value)
        {
            for (u32 shift = 0u; shift < 32u; shift += 8u)
            {
                bytes.push_back(static_cast<u8>(value >> shift));
            }
        }

        void Write64(Vector<u8> &bytes, u64 value)
        {
            for (u32 shift = 0u; shift < 64u; shift += 8u)
            {
                bytes.push_back(static_cast<u8>(value >> shift));
            }
        }

        u32 Read32(std::span<const u8> bytes, size_t offset)
        {
            u32 value = 0u;
            for (u32 index = 0u; index < 4u; ++index)
            {
                value |= static_cast<u32>(bytes[offset + index]) << (index * 8u);
            }
            return value;
        }

        u64 Read64(std::span<const u8> bytes, size_t offset)
        {
            u64 value = 0u;
            for (u32 index = 0u; index < 8u; ++index)
            {
                value |= static_cast<u64>(bytes[offset + index]) << (index * 8u);
            }
            return value;
        }
    }

    bool IsCanonicalTerrainMaskGuid(const Guid &guid)
    {
        const auto &text = guid.ToString();
        if (text.size() != 36u)
            return false;
        for (size_t index = 0u; index < text.size(); ++index)
        {
            const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
            const char value = text[index];
            if (separator ? value != '-' : !((value >= '0' && value <= '9') || (value >= 'a' && value <= 'f')))
                return false;
        }
        return text != "00000000-0000-0000-0000-000000000000";
    }

    bool ValidateTerrainLayout(const TerrainData &data, u64 &height_count, u64 &weight_bytes, String *error)
    {
        if (!ValidResolution(data._height_resolution.x) || !ValidResolution(data._height_resolution.y))
        {
            return Fail(error, "height_resolution: each axis must be 129/257/513/1025/2049");
        }
        if (!std::isfinite(data._size.x) || !std::isfinite(data._size.y) || data._size.x < 1.0f || data._size.y < 1.0f ||
            data._size.x > 32768.0f || data._size.y > 32768.0f)
        {
            return Fail(error, "size: each axis must be finite and within [1,32768] meters");
        }
        if (data._weight_resolution.x != data._height_resolution.x - 1u || data._weight_resolution.y != data._height_resolution.y - 1u)
        {
            return Fail(error, "weight_resolution: must equal height_resolution minus one");
        }
        // Axis limits above make these products safe in u64, before any allocation or size_t conversion.
        height_count = static_cast<u64>(data._height_resolution.x) * data._height_resolution.y;
        weight_bytes = static_cast<u64>(data._weight_resolution.x) * data._weight_resolution.y * 4u;
        if (height_count * sizeof(f32) + weight_bytes + (weight_bytes / 4u) * data._masks.size() > kTerrainMaxPayloadBytes)
        {
            return Fail(error, "payload: authoritative arrays exceed 128 MiB");
        }
        if (data._masks.size() > 8u)
        {
            return Fail(error, "masks: maximum eight semantic masks");
        }
        return true;
    }

    bool ValidateTerrainMetadata(const TerrainData &data, String *error)
    {
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes, error))
        {
            return false;
        }
        if (data._layers.empty() || data._layers.size() > 4u)
        {
            return Fail(error, "layers: require one to four layers");
        }
        if (data._import_source.size() > 32768u || (data._import_encoding != "" && data._import_encoding != "r16_unorm_le" &&
            data._import_encoding != "float32_le") || !std::isfinite(data._import_min_height) || !std::isfinite(data._import_max_height) ||
            data._import_min_height > data._import_max_height || data._import_min_height < -10000.0f || data._import_max_height > 10000.0f)
        {
            return Fail(error, "import: invalid source length, encoding or range");
        }
        u64 source_bytes = height_count * sizeof(f32) + weight_bytes;
        source_bytes += data._import_source.size() + data._import_encoding.size();
        for (size_t index = 0u; index < data._layers.size(); ++index)
        {
            const auto &layer = data._layers[index];
            const String field = "layers[" + std::to_string(index) + "]";
            if (!layer._guid.IsValid())
            {
                return Fail(error, field + ".guid: invalid or empty");
            }
            for (size_t previous = 0u; previous < index; ++previous)
            {
                if (data._layers[previous]._guid == layer._guid)
                {
                    return Fail(error, field + ".guid: duplicate");
                }
            }
            for (const auto *texture : {&layer._albedo, &layer._normal, &layer._mask})
            {
                if (!texture->IsEmpty() && !texture->IsValid())
                {
                    return Fail(error, field + ".texture: malformed GUID");
                }
            }
            if (!std::isfinite(layer._tile_size) || layer._tile_size <= 0.0f || !std::isfinite(layer._roughness) || layer._roughness < 0.0f ||
                layer._roughness > 1.0f || !std::isfinite(layer._normal_strength) || layer._normal_strength < 0.0f)
            {
                return Fail(error, field + ": invalid tile_size, roughness or normal_strength");
            }
            if (layer._name.size() > 4096u)
            {
                return Fail(error, field + ".name: exceeds 4096 bytes");
            }
            source_bytes += sizeof(TerrainLayer) + layer._name.size() + layer._guid.ToString().size() + layer._albedo.ToString().size() +
                            layer._normal.ToString().size() + layer._mask.ToString().size();
        }
        for (size_t index = 0u; index < data._masks.size(); ++index)
        {
            const auto &mask = data._masks[index];
            if (!IsCanonicalTerrainMaskGuid(mask._guid) || mask._name.empty() || mask._name.size() > 128u ||
                mask._name.find('\0') != String::npos ||
                mask._values.size() != weight_bytes / 4u)
            {
                return Fail(error, "masks: invalid GUID/name or scalar array length");
            }
            for (size_t previous = 0u; previous < index; ++previous)
            {
                if (data._masks[previous]._guid == mask._guid || data._masks[previous]._name == mask._name)
                {
                    return Fail(error, "masks: duplicate stable GUID or name");
                }
            }
            source_bytes += mask._values.size() + sizeof(TerrainMask) + mask._name.size() + mask._guid.ToString().size();
        }
        if (source_bytes > kTerrainMaxPayloadBytes || data._heights.size() != height_count || data._weights.size() != weight_bytes)
        {
            return Fail(error, "payload: array lengths mismatch layout or total data exceeds 128 MiB");
        }
        return true;
    }

    bool ValidateTerrainData(const TerrainData &data, String *error)
    {
        if (!ValidateTerrainMetadata(data, error))
        {
            return false;
        }
        const f32 *heights = data._heights.data();
        const size_t height_sample_count = data._heights.size();
        for (size_t index = 0u; index < height_sample_count; ++index)
        {
            const f32 h = heights[index];
            if (!std::isfinite(h) || std::abs(h) > 10000.0f)
            {
                return Fail(error, "heights[" + std::to_string(index % data._height_resolution.x) + "," +
                                       std::to_string(index / data._height_resolution.x) + "]: must be finite and within [-10000,10000]");
            }
        }
        const u8 *weights = data._weights.data();
        const size_t weight_byte_count = data._weights.size();
        const size_t active_layers = data._layers.size();
        for (size_t index = 0u; index < weight_byte_count; index += 4u)
        {
            const u32 w0 = weights[index];
            const u32 w1 = weights[index + 1u];
            const u32 w2 = weights[index + 2u];
            const u32 w3 = weights[index + 3u];
            if (w0 + w1 + w2 + w3 != 255u)
            {
                return Fail(error, "weights[" + std::to_string(index / 4u) + "]: channels must sum to 255");
            }
            if ((active_layers < 4u && w3 != 0u) || (active_layers < 3u && w2 != 0u) || (active_layers < 2u && w1 != 0u))
            {
                return Fail(error, "weights[" + std::to_string(index / 4u) + "]: inactive channel is nonzero");
            }
        }
        return true;
    }

    bool CreateFlatTerrain(Math::Vector2UInt resolution, Math::Vector2f size, f32 height, TerrainData &data, String *error)
    {
        TerrainData candidate;
        candidate._size = size;
        candidate._height_resolution = resolution;
        candidate._weight_resolution = {resolution.x > 0u ? resolution.x - 1u : 0u, resolution.y > 0u ? resolution.y - 1u : 0u};
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(candidate, height_count, weight_bytes, error))
        {
            return false;
        }
        if (!std::isfinite(height) || std::abs(height) > 10000.0f)
        {
            return Fail(error, "height: must be finite and within [-10000,10000]");
        }
        candidate._heights.assign(static_cast<size_t>(height_count), height);
        candidate._weights.assign(static_cast<size_t>(weight_bytes), 0u);
        for (size_t index = 0u; index < candidate._weights.size(); index += 4u)
        {
            candidate._weights[index] = 255u;
        }
        TerrainLayer layer;
        layer._guid = Guid::Generate();
        layer._name = "Base";
        candidate._layers.push_back(std::move(layer));
        data = std::move(candidate);
        return true;
    }

    u64 TerrainPayloadHash(std::span<const u8> bytes) { return Hash::Fnv1a64(bytes.data(), bytes.size()); }

    bool SerializeTerrainPayload(const TerrainData &data, Vector<u8> &bytes, String *error)
    {
        if (!ValidateTerrainData(data, error))
        {
            return false;
        }
        Vector<u8> result;
        result.reserve(static_cast<size_t>(kHeaderBytes + data._heights.size() * sizeof(f32) + data._weights.size()));
        result.insert(result.end(), std::begin(kMagic), std::end(kMagic));
        Write32(result, data._masks.empty() ? 1u : kTerrainPayloadVersion);
        Write32(result, 0x01020304u);
        Write32(result, data._height_resolution.x);
        Write32(result, data._height_resolution.y);
        Write32(result, data._weight_resolution.x);
        Write32(result, data._weight_resolution.y);
        Write32(result, std::bit_cast<u32>(data._size.x));
        Write32(result, std::bit_cast<u32>(data._size.y));
        Write64(result, data._heights.size());
        Write64(result, data._weights.size());
        Write64(result, 0u);
        if constexpr (std::endian::native == std::endian::little)
        {
            const auto *height_bytes = reinterpret_cast<const u8 *>(data._heights.data());
            result.insert(result.end(), height_bytes, height_bytes + data._heights.size() * sizeof(f32));
        }
        else
        {
            for (const f32 height : data._heights)
            {
                Write32(result, std::bit_cast<u32>(height));
            }
        }
        result.insert(result.end(), data._weights.begin(), data._weights.end());
        if (!data._masks.empty())
        {
            Write32(result, static_cast<u32>(data._masks.size()));
            for (const auto &mask : data._masks)
            {
                const auto guid = mask._guid.ToString();
                Write32(result, static_cast<u32>(guid.size()));
                Write32(result, static_cast<u32>(mask._name.size()));
                Write32(result, mask._protected ? 1u : 0u);
                Write64(result, mask._values.size());
                result.insert(result.end(), guid.begin(), guid.end());
                result.insert(result.end(), mask._name.begin(), mask._name.end());
                result.insert(result.end(), mask._values.begin(), mask._values.end());
            }
        }
        const u64 checksum = TerrainPayloadHash(std::span<const u8>(result).subspan(kHeaderBytes));
        for (u32 index = 0u; index < 8u; ++index)
        {
            result[56u + index] = static_cast<u8>(checksum >> (8u * index));
        }
        bytes = std::move(result);
        return true;
    }

    bool DeserializeTerrainPayload(std::span<const u8> bytes, TerrainData &data, String *error)
    {
        if (bytes.size() < kHeaderBytes || bytes.size() > kTerrainMaxPayloadBytes + kHeaderBytes ||
            !std::equal(std::begin(kMagic), std::end(kMagic), bytes.begin()))
        {
            return Fail(error, "payload.header: invalid magic, truncated header or byte limit");
        }
        const u32 version = Read32(bytes, 8u);
        if ((version != 1u && version != kTerrainPayloadVersion) || Read32(bytes, 12u) != 0x01020304u)
        {
            return Fail(error, "payload.header: unsupported version or byte order");
        }
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes, error))
        {
            return false;
        }
        if (Read32(bytes, 16u) != data._height_resolution.x || Read32(bytes, 20u) != data._height_resolution.y ||
            Read32(bytes, 24u) != data._weight_resolution.x || Read32(bytes, 28u) != data._weight_resolution.y ||
            Read32(bytes, 32u) != std::bit_cast<u32>(data._size.x) || Read32(bytes, 36u) != std::bit_cast<u32>(data._size.y) ||
            Read64(bytes, 40u) != height_count || Read64(bytes, 48u) != weight_bytes || bytes.size() < kHeaderBytes + height_count * 4u + weight_bytes ||
            (version == 1u && bytes.size() != kHeaderBytes + height_count * 4u + weight_bytes))
        {
            return Fail(error, "payload.header: metadata or section/count/length mismatch");
        }
        if (Read64(bytes, 56u) != TerrainPayloadHash(bytes.subspan(kHeaderBytes)))
        {
            return Fail(error, "payload.checksum: mismatch");
        }
        if (data._layers.empty() || data._layers.size() > 4u || data._import_source.size() > 32768u)
        {
            return Fail(error, "payload.metadata: invalid layer count or source length");
        }
        for (const auto &layer : data._layers)
        {
            if (layer._name.size() > 4096u)
            {
                return Fail(error, "payload.metadata: layer name length exceeds limit");
            }
        }
        TerrainData candidate;
        candidate._size = data._size;
        candidate._height_resolution = data._height_resolution;
        candidate._weight_resolution = data._weight_resolution;
        candidate._layers = data._layers;
        candidate._import_source = data._import_source;
        candidate._import_encoding = data._import_encoding;
        candidate._import_min_height = data._import_min_height;
        candidate._import_max_height = data._import_max_height;
        candidate._heights.resize(static_cast<size_t>(height_count));
        for (size_t index = 0u; index < candidate._heights.size(); ++index)
        {
            candidate._heights[index] = std::bit_cast<f32>(Read32(bytes, static_cast<size_t>(kHeaderBytes) + index * 4u));
        }
        size_t offset = static_cast<size_t>(kHeaderBytes + height_count * 4u);
        candidate._weights.assign(bytes.begin() + offset, bytes.begin() + offset + static_cast<size_t>(weight_bytes));
        offset += static_cast<size_t>(weight_bytes);
        if (version == 2u)
        {
            if (bytes.size() - offset < 4u)
            {
                return Fail(error, "payload.masks: truncated count");
            }
            const u32 count = Read32(bytes, offset);
            offset += 4u;
            if (count == 0u || count > 8u || height_count * 4u + weight_bytes + (weight_bytes / 4u) * count > kTerrainMaxPayloadBytes)
            {
                return Fail(error, "payload.masks: count or allocation budget invalid");
            }
            for (u32 index = 0u; index < count; ++index)
            {
                if (bytes.size() - offset < 20u)
                {
                    return Fail(error, "payload.masks: truncated section");
                }
                const u32 guid_length = Read32(bytes, offset), name_length = Read32(bytes, offset + 4u), flags = Read32(bytes, offset + 8u);
                const u64 value_length = Read64(bytes, offset + 12u);
                offset += 20u;
                if (guid_length != 36u || name_length == 0u || name_length > 128u || flags > 1u ||
                    value_length != weight_bytes / 4u || u64(guid_length) + name_length + value_length > bytes.size() - offset)
                {
                    return Fail(error, "payload.masks: invalid identity, flags or exact scalar length");
                }
                TerrainMask mask;
                mask._guid = Guid(String(reinterpret_cast<const char *>(bytes.data() + offset), guid_length));
                offset += guid_length;
                if (!IsCanonicalTerrainMaskGuid(mask._guid))
                    return Fail(error, "payload.masks: GUID must be nonzero canonical lowercase hexadecimal");
                mask._name.assign(reinterpret_cast<const char *>(bytes.data() + offset), name_length);
                offset += name_length;
                mask._protected = flags != 0u;
                mask._values.assign(bytes.begin() + offset, bytes.begin() + offset + static_cast<size_t>(value_length));
                offset += static_cast<size_t>(value_length);
                candidate._masks.push_back(std::move(mask));
            }
            if (offset != bytes.size())
            {
                return Fail(error, "payload.masks: trailing bytes");
            }
        }
        if (!ValidateTerrainData(candidate, error))
        {
            return false;
        }
        data = std::move(candidate);
        return true;
    }

    bool ImportTerrainHeights(std::span<const u8> bytes, ETerrainHeightEncoding encoding, f32 min_height, f32 max_height, TerrainData &data, String *error)
    {
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes, error))
        {
            return false;
        }
        if (encoding != ETerrainHeightEncoding::kR16Unorm && encoding != ETerrainHeightEncoding::kFloat32)
        {
            return Fail(error, "import.encoding: unsupported");
        }
        if (!std::isfinite(min_height) || !std::isfinite(max_height) || min_height > max_height || min_height < -10000.0f || max_height > 10000.0f)
        {
            return Fail(error, "import.range: invalid height mapping");
        }
        const u64 stride = encoding == ETerrainHeightEncoding::kR16Unorm ? 2u : 4u;
        if (bytes.size() != height_count * stride)
        {
            return Fail(error, "import.bytes: expected exact unpadded row-major length");
        }
        TerrainData candidate = data;
        candidate._import_encoding = encoding == ETerrainHeightEncoding::kR16Unorm ? "r16_unorm_le" : "float32_le";
        candidate._import_min_height = min_height;
        candidate._import_max_height = max_height;
        candidate._heights.resize(static_cast<size_t>(height_count));
        for (size_t index = 0u; index < candidate._heights.size(); ++index)
        {
            if (encoding == ETerrainHeightEncoding::kR16Unorm)
            {
                const u32 value = static_cast<u32>(bytes[index * 2u]) | (static_cast<u32>(bytes[index * 2u + 1u]) << 8u);
                candidate._heights[index] = min_height + (static_cast<f32>(value) / 65535.0f) * (max_height - min_height);
            }
            else
            {
                candidate._heights[index] = std::bit_cast<f32>(Read32(bytes, index * 4u));
            }
        }
        if (!ValidateTerrainData(candidate, error))
        {
            return false;
        }
        data = std::move(candidate);
        return true;
    }

    Vector<Math::Vector2UInt> TerrainDirtyTiles(const TerrainData &data, Math::Vector2UInt minimum, Math::Vector2UInt maximum, bool height_samples)
    {
        Vector<Math::Vector2UInt> tiles;
        u64 height_count = 0u, weight_bytes = 0u;
        if (!ValidateTerrainLayout(data, height_count, weight_bytes) || minimum.x > maximum.x || minimum.y > maximum.y)
        {
            return tiles;
        }
        const u32 cells_x = data._height_resolution.x - 1u, cells_z = data._height_resolution.y - 1u;
        if (minimum.x >= cells_x + (height_samples ? 1u : 0u) || minimum.y >= cells_z + (height_samples ? 1u : 0u))
        {
            return tiles;
        }
        const u32 first_x = height_samples && minimum.x > 0u ? minimum.x - 1u : minimum.x;
        const u32 first_z = height_samples && minimum.y > 0u ? minimum.y - 1u : minimum.y;
        const u32 last_x = std::min(maximum.x, cells_x - 1u), last_z = std::min(maximum.y, cells_z - 1u);
        for (u32 z = first_z / kTerrainTileCells; z <= last_z / kTerrainTileCells; ++z)
        {
            for (u32 x = first_x / kTerrainTileCells; x <= last_x / kTerrainTileCells; ++x)
            {
                tiles.emplace_back(x, z);
            }
        }
        return tiles;
    }

    TerrainAsset::TerrainAsset() : Object("TerrainAsset") {}
    TerrainAsset::TerrainAsset(const String &name) : Object(name) {}

    bool TerrainAsset::SetData(TerrainData data, String *error, std::shared_ptr<const TerrainRecipe> recipe,
                               std::shared_ptr<const TerrainPublishedChangeSet> change_set)
    {
        if (_initialized)
        {
            return Fail(error, "snapshot: already initialized; edit by constructing a new TerrainAsset");
        }
        if (!ValidateTerrainData(data, error))
        {
            return false;
        }
        _data = std::move(data);
        _recipe = recipe ? std::make_shared<const TerrainRecipe>(*recipe) : nullptr;
        _change_set = std::move(change_set);
        _initialized = true;
        return true;
    }

    CpuPayloadUsage TerrainAsset::GetCpuPayloadUsage() const
    {
        auto usage = CpuPayloadUsage::Known("Owned canonical height/weight/layer/mask arrays and metadata characters; excludes GPU, physics and Object overhead");
        usage.AddVector(_data._heights);
        usage.AddVector(_data._weights);
        usage.AddVector(_data._layers);
        usage.AddVector(_data._masks);
        for (const auto &mask : _data._masks)
        {
            usage.AddVector(mask._values);
            usage.AddString(mask._name);
            usage.AddString(mask._guid.ToString());
        }
        usage.AddString(_data._import_source);
        usage.AddString(_data._import_encoding);
        if (_recipe && _recipe->_base)
        {
            const auto &base = _recipe->_base->_data;
            usage.AddVector(base._heights);
            usage.AddVector(base._weights);
            usage.AddVector(base._layers);
            usage.AddVector(base._masks);
            usage.AddString(base._import_source);
            usage.AddString(base._import_encoding);
            for (const auto &layer : base._layers)
            {
                usage.AddString(layer._name);
                usage.AddString(layer._guid.ToString());
                usage.AddString(layer._albedo.ToString());
                usage.AddString(layer._normal.ToString());
                usage.AddString(layer._mask.ToString());
            }
            for (const auto &mask : base._masks)
            {
                usage.AddVector(mask._values);
                usage.AddString(mask._name);
                usage.AddString(mask._guid.ToString());
            }
            for (const auto &record : _recipe->_records)
            {
                if (!record)
                    continue;
                usage.AddString(record->_id.ToString());
                usage.AddVector(record->_operations);
                for (const auto &operation : record->_operations)
                {
                    usage.AddString(operation._stamp._source_reference);
                    usage.AddVector(operation._stamp._heights);
                    usage.AddVector(operation._profile);
                    usage.AddVector(operation._region._vertices);
                    usage.AddVector(operation._rules);
                    usage.AddString(operation._mask_name);
                }
                usage.AddVector(record->_brush_stroke._samples);
            }
        }
        for (const auto &layer : _data._layers)
        {
            usage.AddString(layer._name);
            usage.AddString(layer._guid.ToString());
            usage.AddString(layer._albedo.ToString());
            usage.AddString(layer._normal.ToString());
            usage.AddString(layer._mask.ToString());
        }
        if (_change_set)
        {
            usage.AddBytes(sizeof(TerrainPublishedChangeSet), sizeof(TerrainPublishedChangeSet));
            usage.AddVector(_change_set->_dirty_height_blocks);
            usage.AddVector(_change_set->_dirty_weight_blocks);
            usage.AddVector(_change_set->_dirty_mask_blocks);
        }
        return usage;
    }
}
